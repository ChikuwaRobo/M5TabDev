#include <string.h>

#include "bsp/m5stack_tab5.h"
#include "class/hid/hid_device.h"
#include "esp_check.h"
#include "esp_lcd_touch.h"
#include "esp_lcd_touch_st7123.h"
#include "bsp/touch.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "gesture.h"
#include "hal/usb_wrap_ll.h"
#include "st712x_fast.h"
#include "tinyusb.h"
#include "tinyusb_default_config.h"

#define TOUCH_PERIOD_MS 4
#define REPORT_QUEUE_SIZE 32
#define HID_REPORT_ID_MOUSE 0
#define HID_EP_IN 0x81
#define HID_EP_SIZE 16

static const char *TAG = "m5tabpad";
static lv_obj_t *status_label;
static gesture_state_t gesture;
static esp_lcd_touch_handle_t touch;
static bool st712x_present;

/* Exactly two buttons, relative X/Y and vertical wheel (four report bytes). */
static const uint8_t hid_report_descriptor[] = {
    0x05, 0x01,       /* Generic Desktop */
    0x09, 0x02,       /* Mouse */
    0xa1, 0x01,       /* Application collection */
    0x09, 0x01,       /* Pointer */
    0xa1, 0x00,       /* Physical collection */
    0x05, 0x09,       /* Button page */
    0x19, 0x01,       /* Button 1 */
    0x29, 0x02,       /* Button 2 */
    0x15, 0x00,       /* Logical minimum 0 */
    0x25, 0x01,       /* Logical maximum 1 */
    0x95, 0x02,       /* Two buttons */
    0x75, 0x01,       /* One bit each */
    0x81, 0x02,       /* Data, variable, absolute */
    0x95, 0x01,       /* Padding field */
    0x75, 0x06,       /* Six padding bits */
    0x81, 0x03,       /* Constant */
    0x05, 0x01,       /* Generic Desktop */
    0x09, 0x30,       /* X */
    0x09, 0x31,       /* Y */
    0x09, 0x38,       /* Wheel */
    0x15, 0x81,       /* Logical minimum -127 */
    0x25, 0x7f,       /* Logical maximum 127 */
    0x75, 0x08,       /* Eight bits each */
    0x95, 0x03,       /* Three axes */
    0x81, 0x06,       /* Data, variable, relative */
    0xc0,             /* End physical collection */
    0xc0,             /* End application collection */
};
#define CONFIG_DESC_LEN (TUD_CONFIG_DESC_LEN + TUD_HID_DESC_LEN)
static const uint8_t hid_configuration_descriptor[] = {
    TUD_CONFIG_DESCRIPTOR(1, 1, 0, CONFIG_DESC_LEN, TUSB_DESC_CONFIG_ATT_REMOTE_WAKEUP, 250),
    TUD_HID_DESCRIPTOR(0, 4, true, sizeof(hid_report_descriptor), HID_EP_IN, HID_EP_SIZE, 1),
};
static const char *hid_strings[] = {
    (const char[]){0x09, 0x04}, "Espressif", "M5Stack Tab5 Touchpad", "Tab5", "HID Mouse"
};

uint8_t const *tud_hid_descriptor_report_cb(uint8_t instance)
{
    (void)instance;
    return hid_report_descriptor;
}

uint16_t tud_hid_get_report_cb(uint8_t instance, uint8_t report_id, hid_report_type_t report_type,
                               uint8_t *buffer, uint16_t reqlen)
{
    (void)instance; (void)report_id; (void)report_type; (void)buffer; (void)reqlen;
    return 0;
}

void tud_hid_set_report_cb(uint8_t instance, uint8_t report_id, hid_report_type_t report_type,
                           const uint8_t *buffer, uint16_t bufsize)
{
    (void)instance; (void)report_id; (void)report_type; (void)buffer; (void)bufsize;
}

static uint32_t get_panel_bitrate(void)
{
    /* The BSP's board-version probe is private. Repeat its ST712x firmware check
       to select the documented ST7121 DSI bitrate before creating the panel. */
    ESP_ERROR_CHECK(bsp_i2c_init());
    ESP_ERROR_CHECK(bsp_feature_enable(BSP_FEATURE_TOUCH, true));
    vTaskDelay(pdMS_TO_TICKS(500));
    if (i2c_master_probe(bsp_i2c_get_handle(), ESP_LCD_TOUCH_IO_I2C_ST7123_ADDRESS, 100) == ESP_OK) {
        esp_lcd_panel_io_i2c_config_t io_cfg = ESP_LCD_TOUCH_IO_I2C_ST7123_CONFIG();
        esp_lcd_panel_io_handle_t io = NULL;
        ESP_ERROR_CHECK(esp_lcd_new_panel_io_i2c(bsp_i2c_get_handle(), &io_cfg, &io));
        uint8_t fw = 0;
        esp_err_t err = esp_lcd_panel_io_rx_param(io, 0x0000, &fw, sizeof(fw));
        ESP_ERROR_CHECK(esp_lcd_panel_io_del(io));
        ESP_ERROR_CHECK(err);
        if (fw == 1 || fw == 3) st712x_present = true;
        if (fw == 1) return 965; /* ST7121 */
    }
    return BSP_LCD_MIPI_DSI_LANE_BITRATE_MBPS;
}

static void display_init(void)
{
    bsp_display_config_t board_cfg = {
        .dsi_bus = {.phy_clk_src = 0, .lane_bit_rate_mbps = get_panel_bitrate()}
    };
    bsp_lcd_handles_t handles = {0};
    lvgl_port_cfg_t port_cfg = ESP_LVGL_PORT_INIT_CONFIG();
    ESP_ERROR_CHECK(lvgl_port_init(&port_cfg));
    ESP_ERROR_CHECK(bsp_display_new_with_handles(&board_cfg, &handles));
    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(handles.panel, true));

    const lvgl_port_display_cfg_t display_cfg = {
        .io_handle = handles.io,
        .panel_handle = handles.panel,
        .buffer_size = BSP_LCD_H_RES * CONFIG_BSP_LCD_DRAW_BUF_HEIGHT,
        .double_buffer = CONFIG_BSP_LCD_DRAW_BUF_DOUBLE,
        .hres = BSP_LCD_H_RES,
        .vres = BSP_LCD_V_RES,
        .flags = {.buff_dma = true, .sw_rotate = true, .swap_bytes = BSP_LCD_BIGENDIAN},
    };
    const lvgl_port_display_dsi_cfg_t dsi_cfg = {0};
    lv_display_t *display = lvgl_port_add_disp_dsi(&display_cfg, &dsi_cfg);
    ESP_ERROR_CHECK(display ? ESP_OK : ESP_ERR_NO_MEM);
    ESP_ERROR_CHECK(bsp_display_brightness_set(20));

    if (lvgl_port_lock(1000)) {
        lv_display_set_rotation(display, LV_DISPLAY_ROTATION_90);
        lv_obj_t *screen = lv_display_get_screen_active(display);
        lv_obj_set_style_bg_color(screen, lv_color_hex(0x14212c), 0);
        lv_obj_t *title = lv_label_create(screen);
        lv_label_set_text(title, "Tab5 Touchpad");
        lv_obj_set_style_text_color(title, lv_color_hex(0xe8f2f5), 0);
        lv_obj_set_style_text_font(title, &lv_font_montserrat_14, 0);
        lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 32);
        status_label = lv_label_create(screen);
        lv_label_set_text(status_label, "USB disconnected");
        lv_obj_set_style_text_color(status_label, lv_color_hex(0x75d5cc), 0);
        lv_obj_align(status_label, LV_ALIGN_TOP_MID, 0, 88);
        lvgl_port_unlock();
    }
    /* No lvgl_port_add_touch(): this task is the sole raw-touch consumer. */
    if (st712x_present) {
        ESP_ERROR_CHECK(st712x_fast_init());
    } else {
        ESP_ERROR_CHECK(bsp_touch_new(NULL, &touch));
    }
}

static void set_status(bool connected)
{
    if (status_label && lvgl_port_lock(1000)) {
        lv_label_set_text(status_label, connected ? "USB connected" : "USB disconnected");
        lvgl_port_unlock();
    }
}

static int8_t take_axis(int16_t *value)
{
    int x = *value;
    if (x > 127) x = 127;
    if (x < -127) x = -127;
    *value -= x;
    return (int8_t)x;
}

static bool read_touch(gesture_sample_t *sample)
{
    if (st712x_present) return st712x_fast_read(sample) == ESP_OK;
    esp_lcd_touch_point_data_t points[GESTURE_MAX_POINTS] = {0};
    uint8_t count = 0;
    sample->time_ms = (uint32_t)(esp_timer_get_time() / 1000);
    sample->count = 0;
    if (esp_lcd_touch_read_data(touch) != ESP_OK ||
        esp_lcd_touch_get_data(touch, points, &count, GESTURE_MAX_POINTS) != ESP_OK) return false;
    sample->count = count;
    for (unsigned i = 0; i < count; ++i) {
        sample->points[i] = (gesture_point_t){
            .id = points[i].track_id,
            .x = BSP_LCD_V_RES - 1 - points[i].y,
            .y = points[i].x,
        };
    }
    return true;
}

static void touch_hid_task(void *arg)
{
    (void)arg;
    gesture_event_t queue[REPORT_QUEUE_SIZE] = {0};
    unsigned head = 0, size = 0;
    bool mounted = false;
    gesture_reset(&gesture);
    TickType_t wake = xTaskGetTickCount();
    for (;;) {
        bool now_mounted = tud_mounted();
        if (now_mounted != mounted) {
            mounted = now_mounted;
            gesture_reset(&gesture);
            head = size = 0;
            if (mounted) queue[size++] = (gesture_event_t){0};
            set_status(mounted);
            ESP_LOGI(TAG, "USB %s", mounted ? "connected" : "disconnected");
        }
        gesture_sample_t sample;
        /* Drain ST712x reports even while USB is disconnected, so INT can
           announce the next frame when the host reconnects. */
        bool sample_ok = st712x_present && read_touch(&sample);
        if (mounted) {
            if (!st712x_present) sample_ok = read_touch(&sample);
            gesture_event_t events[GESTURE_MAX_EVENTS];
            unsigned count = sample_ok ? gesture_process(&gesture, &sample, events) : 0;
            for (unsigned i = 0; i < count; ++i) {
                if (size == REPORT_QUEUE_SIZE) {
                    /* Never leave a button logically pressed after congestion. */
                    gesture_reset(&gesture);
                    head = size = 0;
                    queue[size++] = (gesture_event_t){0};
                    break;
                }
                queue[(head + size++) % REPORT_QUEUE_SIZE] = events[i];
            }
            if (size && tud_hid_ready()) {
                gesture_event_t *e = &queue[head];
                int8_t dx = take_axis(&e->dx);
                int8_t dy = take_axis(&e->dy);
                int8_t wheel = take_axis(&e->wheel);
                const uint8_t report[4] = {e->buttons, (uint8_t)dx, (uint8_t)dy, (uint8_t)wheel};
                if (tud_hid_report(HID_REPORT_ID_MOUSE, report, sizeof(report))) {
                    if (e->dx == 0 && e->dy == 0 && e->wheel == 0) {
                        head = (head + 1) % REPORT_QUEUE_SIZE;
                        --size;
                    }
                } else {
                    e->dx += dx; e->dy += dy; e->wheel += wheel;
                }
            }
        }
        if (st712x_present) {
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(size ? 1 : TOUCH_PERIOD_MS));
        } else {
            xTaskDelayUntil(&wake, pdMS_TO_TICKS(TOUCH_PERIOD_MS));
        }
    }
}

void app_main(void)
{
    display_init();
    /* Tab5 USB-C is wired to FS PHY 0 (GPIO24/25). The P4 default maps OTG
       to PHY 1 (GPIO26/27), which Tab5 uses for audio. Switch before the OTG
       driver initializes its PHY, so the host sees a fresh HID attachment. */
    ESP_LOGI(TAG, "Switching USB-C from Serial/JTAG to Full Speed HID");
    ESP_ERROR_CHECK(gpio_set_drive_capability(GPIO_NUM_24, GPIO_DRIVE_CAP_3));
    ESP_ERROR_CHECK(gpio_set_drive_capability(GPIO_NUM_25, GPIO_DRIVE_CAP_3));
    usb_wrap_ll_phy_select(&USB_WRAP, 0);

    tinyusb_config_t usb_cfg = TINYUSB_CONFIG_FULL_SPEED(NULL, NULL);
    usb_cfg.port = TINYUSB_PORT_FULL_SPEED_0;
    usb_cfg.descriptor.full_speed_config = hid_configuration_descriptor;
    usb_cfg.descriptor.string = hid_strings;
    usb_cfg.descriptor.string_count = sizeof(hid_strings) / sizeof(hid_strings[0]);
    ESP_ERROR_CHECK(tinyusb_driver_install(&usb_cfg));
    TaskHandle_t touch_task = NULL;
    BaseType_t created = xTaskCreate(touch_hid_task, "touch_hid", 4096, NULL, 5, &touch_task);
    ESP_ERROR_CHECK(created == pdPASS ? ESP_OK : ESP_ERR_NO_MEM);
    if (st712x_present) ESP_ERROR_CHECK(st712x_fast_start_irq(touch_task));
}
