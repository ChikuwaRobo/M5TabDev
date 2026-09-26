#include <string.h>

#include "bsp/m5stack_tab5.h"
#include "class/hid/hid_device.h"
#include "esp_check.h"
#include "esp_lcd_touch.h"
#include "esp_lcd_touch_st7123.h"
#include "bsp/touch.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "gesture.h"
#include "hal/usb_wrap_ll.h"
#include "ptp_report.h"
#include "st712x_fast.h"
#include "tinyusb.h"
#include "tinyusb_default_config.h"
#include "touch_ids.h"
#include "touch_trace.h"
#include "usb_bulk.h"
#include "usb_composite.h"

#define TOUCH_PERIOD_MS 4
#define REPORT_QUEUE_SIZE 32
#define PTP_QUEUE_SIZE 8

static const char *TAG = "m5tabpad";
static lv_obj_t *status_label;
static gesture_state_t gesture;
static esp_lcd_touch_handle_t touch;
static bool st712x_present;
static touch_ids_state_t bsp_ids;
static bool pending_ota_boot;

static void boot_stage(uint8_t stage)
{
    if (pending_ota_boot) tabpad_bulk_ota_stage(stage);
}

static esp_err_t enable_touch_with_retry(void)
{
    esp_err_t err = ESP_FAIL;
    for (unsigned attempt = 0; attempt < 4; ++attempt) {
        err = bsp_feature_enable(BSP_FEATURE_TOUCH, true);
        if (err == ESP_OK) return ESP_OK;
        ESP_LOGW(TAG, "Touch power enable attempt %u failed: %s", attempt + 1,
                 esp_err_to_name(err));
        vTaskDelay(pdMS_TO_TICKS(150));
    }
    return err;
}

static uint32_t get_panel_bitrate(void)
{
    /* The BSP's board-version probe is private. Repeat its ST712x firmware check
       to select the documented ST7121 DSI bitrate before creating the panel. */
    ESP_ERROR_CHECK(bsp_i2c_init());
    boot_stage(21);
    ESP_ERROR_CHECK(enable_touch_with_retry());
    boot_stage(22);
    vTaskDelay(pdMS_TO_TICKS(500));
    boot_stage(23);
    bool found_st = false;
    for (unsigned attempt = 0; attempt < 4; ++attempt) {
        if (i2c_master_probe(bsp_i2c_get_handle(), ESP_LCD_TOUCH_IO_I2C_ST7123_ADDRESS, 100) == ESP_OK) {
            found_st = true;
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    if (found_st) {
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
    boot_stage(10);
    bsp_display_config_t board_cfg = {
        .dsi_bus = {.phy_clk_src = 0, .lane_bit_rate_mbps = get_panel_bitrate()}
    };
    boot_stage(11);
    bsp_lcd_handles_t handles = {0};
    lvgl_port_cfg_t port_cfg = ESP_LVGL_PORT_INIT_CONFIG();
    ESP_ERROR_CHECK(lvgl_port_init(&port_cfg));
    boot_stage(12);
    ESP_ERROR_CHECK(bsp_display_new_with_handles(&board_cfg, &handles));
    boot_stage(13);
    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(handles.panel, true));
    boot_stage(14);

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
    boot_stage(15);
    ESP_ERROR_CHECK(bsp_display_brightness_set(20));
    boot_stage(16);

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
    if (!st712x_present &&
        i2c_master_probe(bsp_i2c_get_handle(), ESP_LCD_TOUCH_IO_I2C_ST7123_ADDRESS, 100) == ESP_OK) {
        st712x_present = true;
    }
    if (st712x_present) {
        esp_err_t err = st712x_fast_init();
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "ST712x fast read unavailable (%s); using BSP", esp_err_to_name(err));
            st712x_present = false;
        }
    }
    if (!st712x_present) {
        ESP_ERROR_CHECK(bsp_touch_new(NULL, &touch));
    }
    tabpad_bulk_set_controller(st712x_present ? 2 : 1);
    boot_stage(17);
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
    if (touch_trace_raw_enabled()) {
        uint8_t raw[17];
        if (esp_lcd_panel_io_rx_param(touch->io, 0x814e, raw, sizeof(raw)) == ESP_OK &&
            (raw[0] & 0x80U) && (raw[0] & 0x0fU) >= 2) {
            touch_trace_set_raw_ids(raw[1], raw[9]);
        } else {
            touch_trace_set_raw_ids(0xff, 0xff);
        }
    }
    esp_lcd_touch_point_data_t points[GESTURE_MAX_POINTS] = {0};
    uint8_t count = 0;
    sample->time_ms = (uint32_t)(esp_timer_get_time() / 1000);
    sample->count = 0;
    if (esp_lcd_touch_read_data(touch) != ESP_OK ||
        esp_lcd_touch_get_data(touch, points, &count, GESTURE_MAX_POINTS) != ESP_OK) return false;
    sample->count = 0;
    for (unsigned i = 0; i < count; ++i) {
        if (points[i].x >= BSP_LCD_H_RES || points[i].y >= BSP_LCD_V_RES) continue;
        sample->points[sample->count++] = (gesture_point_t){
            .id = points[i].track_id,
            .x = BSP_LCD_V_RES - 1 - points[i].y,
            .y = points[i].x,
        };
    }
    touch_ids_assign(&bsp_ids, sample);
    return true;
}

static bool send_release(uint8_t mode, ptp_state_t *ptp)
{
    if (!tud_hid_ready()) return false;
    if (mode == USB_INPUT_MODE_TOUCHPAD) {
        gesture_sample_t empty = {.time_ms = (uint32_t)(esp_timer_get_time() / 1000)};
        ptp_report_t reports[2];
        unsigned count = ptp_make_reports(ptp, &empty, reports);
        return count == 1 && tud_hid_report(USB_REPORT_ID_TOUCHPAD,
                                            reports[0].bytes, PTP_REPORT_BYTES);
    }
    const uint8_t zero_mouse[4] = {0};
    return tud_hid_report(USB_REPORT_ID_MOUSE, zero_mouse, sizeof(zero_mouse));
}

static void touch_hid_task(void *arg)
{
    (void)arg;
    gesture_event_t mouse_queue[REPORT_QUEUE_SIZE] = {0};
    ptp_report_t ptp_queue[PTP_QUEUE_SIZE];
    ptp_state_t ptp;
    unsigned mouse_head = 0, mouse_size = 0;
    unsigned ptp_head = 0, ptp_size = 0;
    bool mounted = false;
    bool update_paused = false;
    bool wait_for_lift = false;
    uint8_t active_mode = USB_INPUT_MODE_MOUSE;
    gesture_reset(&gesture);
    ptp_state_reset(&ptp);
    TickType_t wake = xTaskGetTickCount();
    for (;;) {
        bool now_mounted = tud_mounted();
        if (now_mounted != mounted) {
            mounted = now_mounted;
            gesture_reset(&gesture);
            ptp_state_reset(&ptp);
            touch_ids_reset(&bsp_ids);
            mouse_head = mouse_size = ptp_head = ptp_size = 0;
            active_mode = tabpad_input_mode();
            update_paused = tabpad_bulk_update_active();
            wait_for_lift = false;
            if (mounted && active_mode == USB_INPUT_MODE_MOUSE) {
                mouse_queue[mouse_size++] = (gesture_event_t){0};
            }
            set_status(mounted);
            ESP_LOGI(TAG, "USB %s", mounted ? "connected" : "disconnected");
        }
        gesture_sample_t sample;
        /* Drain ST712x reports even while USB is disconnected, so INT can
           announce the next frame when the host reconnects. */
        bool sample_ok = st712x_present && read_touch(&sample);
        if (mounted) {
            if (!st712x_present) sample_ok = read_touch(&sample);
            gesture_event_t trace_event = {0};
            unsigned trace_count = 0;
            uint8_t requested_mode = tabpad_input_mode();
            bool requested_pause = tabpad_bulk_update_active();
            if (requested_mode != active_mode || requested_pause != update_paused) {
                if (send_release(active_mode, &ptp)) {
                    gesture_reset(&gesture);
                    ptp_state_reset(&ptp);
                    mouse_head = mouse_size = ptp_head = ptp_size = 0;
                    active_mode = requested_mode;
                    update_paused = requested_pause;
                    wait_for_lift = true;
                }
            } else if (!update_paused) {
                if (wait_for_lift && sample_ok && sample.count == 0) wait_for_lift = false;
                if (!wait_for_lift && sample_ok && active_mode == USB_INPUT_MODE_TOUCHPAD) {
                    if (!tabpad_surface_enabled()) sample.count = 0;
                    ptp_report_t reports[2];
                    unsigned count = ptp_make_reports(&ptp, &sample, reports);
                    if (ptp_size + count > PTP_QUEUE_SIZE) {
                        ptp_head = ptp_size = 0;
                        ptp_state_reset(&ptp);
                        gesture_sample_t empty = {.time_ms = sample.time_ms};
                        ptp_make_reports(&ptp, &empty, reports);
                        count = 1;
                    }
                    for (unsigned i = 0; i < count; ++i) {
                        ptp_queue[(ptp_head + ptp_size++) % PTP_QUEUE_SIZE] = reports[i];
                    }
                } else if (!wait_for_lift && sample_ok) {
                    gesture_event_t events[GESTURE_MAX_EVENTS];
                    unsigned count = gesture_process(&gesture, &sample, events);
                    trace_count = count;
                    if (count) trace_event = events[0];
                    for (unsigned i = 0; i < count; ++i) {
                        if (mouse_size == REPORT_QUEUE_SIZE) {
                            gesture_reset(&gesture);
                            mouse_head = mouse_size = 0;
                            mouse_queue[mouse_size++] = (gesture_event_t){0};
                            break;
                        }
                        mouse_queue[(mouse_head + mouse_size++) % REPORT_QUEUE_SIZE] = events[i];
                    }
                }
            }
            if (sample_ok) touch_trace_record(&sample, &trace_event, trace_count, st712x_present);
            if (active_mode == USB_INPUT_MODE_TOUCHPAD && ptp_size && tud_hid_ready()) {
                ptp_report_t *r = &ptp_queue[ptp_head];
                if (tud_hid_report(USB_REPORT_ID_TOUCHPAD, r->bytes, PTP_REPORT_BYTES)) {
                    ptp_head = (ptp_head + 1) % PTP_QUEUE_SIZE;
                    --ptp_size;
                }
            } else if (active_mode == USB_INPUT_MODE_MOUSE && mouse_size && tud_hid_ready()) {
                gesture_event_t *e = &mouse_queue[mouse_head];
                int8_t dx = take_axis(&e->dx);
                int8_t dy = take_axis(&e->dy);
                int8_t wheel = take_axis(&e->wheel);
                const uint8_t report[4] = {e->buttons, (uint8_t)dx, (uint8_t)dy, (uint8_t)wheel};
                if (tud_hid_report(USB_REPORT_ID_MOUSE, report, sizeof(report))) {
                    if (e->dx == 0 && e->dy == 0 && e->wheel == 0) {
                        mouse_head = (mouse_head + 1) % REPORT_QUEUE_SIZE;
                        --mouse_size;
                    }
                } else {
                    e->dx += dx; e->dy += dy; e->wheel += wheel;
                }
            }
        }
        if (st712x_present) {
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(mouse_size || ptp_size ? 1 : TOUCH_PERIOD_MS));
        } else {
            xTaskDelayUntil(&wake, pdMS_TO_TICKS(TOUCH_PERIOD_MS));
        }
    }
}

static void usb_event(tinyusb_event_t *event, void *arg)
{
    (void)arg;
    if (event->id == TINYUSB_EVENT_DETACHED) tabpad_reset_usb_state();
}

void app_main(void)
{
    esp_err_t diag_err = tabpad_bulk_init_diagnostics();
    if (diag_err != ESP_OK) ESP_LOGW(TAG, "Diagnostic NVS unavailable: %s", esp_err_to_name(diag_err));
    const esp_partition_t *running = esp_ota_get_running_partition();
    esp_ota_img_states_t ota_state;
    pending_ota_boot = esp_ota_get_state_partition(running, &ota_state) == ESP_OK &&
                       ota_state == ESP_OTA_IMG_PENDING_VERIFY;
    boot_stage(1);
    display_init();
    boot_stage(2);
    /* Tab5 USB-C is wired to FS PHY 0 (GPIO24/25). The P4 default maps OTG
       to PHY 1 (GPIO26/27), which Tab5 uses for audio. Switch before the OTG
       driver initializes its PHY, so the host sees a fresh HID attachment. */
    ESP_LOGI(TAG, "Switching USB-C from Serial/JTAG to Full Speed composite USB");
    ESP_ERROR_CHECK(gpio_set_drive_capability(GPIO_NUM_24, GPIO_DRIVE_CAP_3));
    ESP_ERROR_CHECK(gpio_set_drive_capability(GPIO_NUM_25, GPIO_DRIVE_CAP_3));
    usb_wrap_ll_phy_select(&USB_WRAP, 0);

    tinyusb_config_t usb_cfg = TINYUSB_CONFIG_FULL_SPEED(usb_event, NULL);
    usb_cfg.port = TINYUSB_PORT_FULL_SPEED_0;
    usb_cfg.descriptor.device = &tabpad_device_descriptor;
    usb_cfg.descriptor.full_speed_config = tabpad_configuration_descriptor;
    usb_cfg.descriptor.string = tabpad_strings;
    usb_cfg.descriptor.string_count = tabpad_string_count;
    ESP_ERROR_CHECK(tinyusb_driver_install(&usb_cfg));
    ESP_ERROR_CHECK(tabpad_bulk_start());
    boot_stage(3);
    TaskHandle_t touch_task = NULL;
    BaseType_t created = xTaskCreate(touch_hid_task, "touch_hid", 4096, NULL, 5, &touch_task);
    ESP_ERROR_CHECK(created == pdPASS ? ESP_OK : ESP_ERR_NO_MEM);
    if (st712x_present) ESP_ERROR_CHECK(st712x_fast_start_irq(touch_task));
    if (pending_ota_boot) {
        esp_err_t err = esp_ota_mark_app_valid_cancel_rollback();
        if (err == ESP_OK) {
            tabpad_bulk_ota_stage(4);
            ESP_LOGI(TAG, "OTA image confirmed after display, touch and USB init");
        } else {
            ESP_LOGE(TAG, "OTA image confirmation failed: %s", esp_err_to_name(err));
        }
    }
}
