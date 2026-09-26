#include "st712x_fast.h"

#include <stdint.h>
#include <string.h>

#include "bsp/m5stack_tab5.h"
#include "driver/gpio.h"
#include "esp_lcd_io_i2c.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_touch_st7123.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "st712x_frame.h"

#define TOUCH_I2C_FAST_HZ 400000U
#define TOUCH_I2C_FALLBACK_HZ 100000U
#define TOUCH_RESYNC_US 50000
#define ST712X_REPORT_REG 0x0010

static const char *TAG = "st712x_fast";
static esp_lcd_panel_io_handle_t io;
static uint32_t io_speed_hz;
static uint8_t max_slots;
static int64_t last_read_us;
static unsigned consecutive_errors;
static gesture_sample_t cached;
static st712x_fast_stats_t stats;
static uint8_t firmware_version;
static uint16_t sensor_max_x, sensor_max_y;
static st712x_raw_frame_t raw_ring[ST712X_RAW_RING_SIZE];
static uint32_t raw_sequence;
static portMUX_TYPE raw_lock = portMUX_INITIALIZER_UNLOCKED;

static esp_err_t open_io(uint32_t speed_hz)
{
    esp_lcd_panel_io_i2c_config_t cfg = ESP_LCD_TOUCH_IO_I2C_ST7123_CONFIG();
    cfg.scl_speed_hz = speed_hz;
    esp_err_t err = esp_lcd_new_panel_io_i2c(bsp_i2c_get_handle(), &cfg, &io);
    if (err == ESP_OK) {
        io_speed_hz = speed_hz;
        stats.i2c_hz = speed_hz;
    }
    return err;
}

static esp_err_t read_identity(uint8_t *firmware, uint16_t *max_x, uint16_t *max_y)
{
    uint8_t dims[4];
    esp_err_t err = esp_lcd_panel_io_rx_param(io, 0x0000, firmware, 1);
    if (err == ESP_OK) err = esp_lcd_panel_io_rx_param(io, 0x0005, dims, sizeof(dims));
    if (err == ESP_OK) err = esp_lcd_panel_io_rx_param(io, 0x0009, &max_slots, 1);
    if (err != ESP_OK) return err;
    if ((*firmware != 1 && *firmware != 3) || max_slots == 0 || max_slots > ST712X_MAX_SLOTS) {
        return ESP_ERR_INVALID_RESPONSE;
    }
    *max_x = (uint16_t)((dims[0] & 0x3fU) << 8) | dims[1];
    *max_y = (uint16_t)((dims[2] & 0x3fU) << 8) | dims[3];
    return ESP_OK;
}

esp_err_t st712x_fast_init(void)
{
    esp_err_t err = bsp_i2c_init();
    if (err != ESP_OK) return err;
    err = bsp_feature_enable(BSP_FEATURE_TOUCH, true);
    if (err != ESP_OK) return err;

    uint8_t firmware = 0;
    uint16_t max_x = 0, max_y = 0;
    err = open_io(TOUCH_I2C_FAST_HZ);
    if (err == ESP_OK) err = read_identity(&firmware, &max_x, &max_y);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "400 kHz initialization failed (%s); retrying at 100 kHz", esp_err_to_name(err));
        if (io) {
            esp_lcd_panel_io_del(io);
            io = NULL;
        }
        err = open_io(TOUCH_I2C_FALLBACK_HZ);
        if (err == ESP_OK) err = read_identity(&firmware, &max_x, &max_y);
        if (err != ESP_OK) return err;
    }
    ESP_LOGI(TAG, "FW %u, raw range %ux%u, slots %u, I2C %lu Hz",
             firmware, max_x, max_y, max_slots, (unsigned long)io_speed_hz);
    firmware_version = firmware;
    sensor_max_x = max_x;
    sensor_max_y = max_y;

    const gpio_config_t irq_cfg = {
        .pin_bit_mask = 1ULL << BSP_LCD_TOUCH_INT,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_NEGEDGE,
    };
    return gpio_config(&irq_cfg);
}

static void touch_irq(void *arg)
{
    BaseType_t wake = pdFALSE;
    vTaskNotifyGiveFromISR((TaskHandle_t)arg, &wake);
    if (wake) portYIELD_FROM_ISR();
}

esp_err_t st712x_fast_start_irq(TaskHandle_t task)
{
    if (!task) return ESP_ERR_INVALID_ARG;
    esp_err_t err = gpio_install_isr_service(0);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) return err;
    err = gpio_isr_handler_add(BSP_LCD_TOUCH_INT, touch_irq, task);
    if (err == ESP_OK) xTaskNotifyGive(task); /* Read a frame already pending at startup. */
    return err;
}

esp_err_t st712x_fast_read(gesture_sample_t *sample)
{
    if (!sample) return ESP_ERR_INVALID_ARG;
    if (!io) {
        esp_err_t reopen = open_io(TOUCH_I2C_FALLBACK_HZ);
        if (reopen != ESP_OK) return reopen;
    }
    int64_t now_us = esp_timer_get_time();
    if (gpio_get_level(BSP_LCD_TOUCH_INT) == 0 ||
        now_us - last_read_us >= TOUCH_RESYNC_US) {
        uint8_t frame[ST712X_FRAME_BYTES(ST712X_MAX_SLOTS)];
        size_t bytes = ST712X_FRAME_BYTES(max_slots);
        int64_t started_us = esp_timer_get_time();
        esp_err_t err = esp_lcd_panel_io_rx_param(io, ST712X_REPORT_REG, frame, bytes);
        ++stats.reads;
        stats.last_read_us = (uint32_t)(esp_timer_get_time() - started_us);
        if (stats.last_read_us > stats.max_read_us) stats.max_read_us = stats.last_read_us;
        if (err != ESP_OK) {
            ++stats.errors;
            ++consecutive_errors;
            if (consecutive_errors == 1 || consecutive_errors % 100 == 0) {
                ESP_LOGW(TAG, "I2C read failed (%s), count %u", esp_err_to_name(err), consecutive_errors);
            }
            if (consecutive_errors >= 3 && io_speed_hz == TOUCH_I2C_FAST_HZ) {
                esp_lcd_panel_io_del(io);
                io = NULL;
                esp_err_t fallback = open_io(TOUCH_I2C_FALLBACK_HZ);
                ESP_LOGW(TAG, "Falling back to 100 kHz: %s", esp_err_to_name(fallback));
            }
            return err;
        }
        consecutive_errors = 0;
        last_read_us = now_us;
        st712x_frame_result_t decoded = st712x_frame_decode(frame, bytes, max_slots, &cached);
        /* Copy the bytes already used by HID. Debugging never issues another
           I2C transaction and therefore does not delay the touch controller. */
        st712x_raw_frame_t entry = {
            .timestamp_us = (uint64_t)started_us,
            .read_us = stats.last_read_us,
            .result = (uint8_t)decoded,
            .firmware = firmware_version,
            .slots = max_slots,
            .length = (uint8_t)bytes,
            .max_x = sensor_max_x,
            .max_y = sensor_max_y,
        };
        memcpy(entry.data, frame, bytes);
        portENTER_CRITICAL(&raw_lock);
        entry.sequence = ++raw_sequence;
        raw_ring[(entry.sequence - 1U) % ST712X_RAW_RING_SIZE] = entry;
        portEXIT_CRITICAL(&raw_lock);
        if (decoded == ST712X_FRAME_INVALID) {
            ++stats.errors;
            ESP_LOGW(TAG, "Invalid touch frame");
            return ESP_ERR_INVALID_RESPONSE;
        }
        if (decoded == ST712X_FRAME_UPDATED) ++stats.frames;
    }
    *sample = cached;
    sample->time_ms = (uint32_t)(esp_timer_get_time() / 1000);
    return ESP_OK;
}

void st712x_fast_get_stats(st712x_fast_stats_t *out)
{
    if (out) *out = stats;
}

bool st712x_fast_get_raw(uint32_t cursor, st712x_raw_frame_t *out)
{
    if (!out) return false;
    bool found = false;
    portENTER_CRITICAL(&raw_lock);
    if (raw_sequence != 0) {
        uint32_t oldest = raw_sequence > ST712X_RAW_RING_SIZE ?
                          raw_sequence - ST712X_RAW_RING_SIZE + 1U : 1U;
        uint32_t selected = cursor == UINT32_MAX ? raw_sequence : cursor;
        if (selected < oldest) selected = oldest;
        if (selected <= raw_sequence) {
            *out = raw_ring[(selected - 1U) % ST712X_RAW_RING_SIZE];
            found = true;
        }
    }
    portEXIT_CRITICAL(&raw_lock);
    return found;
}
