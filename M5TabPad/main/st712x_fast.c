#include "st712x_fast.h"

#include <stdint.h>
#include <stdatomic.h>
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
#define ST712X_SENSING_COUNTER_REG 0x000a
#define ST712X_SCAN_SAMPLE_US 1000000
#define ST712X_DIFF_ENABLE_REG 0x0130
#define ST712X_DIFF_META_REG 0x0131
#define ST712X_DEVICE_CONTROL_REG 0x0002
#define ST712X_DEVICE_STATUS_REG 0x0001
#define ST712X_MISC_INFO_REG 0x00f0
#define ST712X_MISC_CONTROL_REG 0x00f1
#define ST712X_PROFILE_REG 0x005a
#define ST712X_PROXIMITY_ENABLE 0x20U
#define ST712X_WITH_PROX_RAW 0x04U
#define ST712X_MATRIX_INTERVAL_US 200000
#define ST712X_MATRIX_WAIT_US 150000
#define ST712X_MATRIX_LEASE_US 3000000

static const char *TAG = "st712x_fast";
static esp_lcd_panel_io_handle_t io;
static uint32_t io_speed_hz;
static uint8_t max_slots;
static int64_t last_read_us;
static int64_t last_scan_sample_us;
static uint16_t last_sensor_counter;
static unsigned consecutive_errors;
static gesture_sample_t cached;
static st712x_fast_stats_t stats;
static uint8_t firmware_version;
static uint16_t sensor_max_x, sensor_max_y;
static st712x_raw_frame_t raw_ring[ST712X_RAW_RING_SIZE];
static uint32_t raw_sequence;
static portMUX_TYPE raw_lock = portMUX_INITIALIZER_UNLOCKED;
static atomic_bool matrix_requested;
static atomic_int_fast64_t matrix_lease_us;
static bool matrix_armed;
static bool matrix_need_disarm;
static atomic_bool matrix_faulted;
static bool proximity_supported;
static bool profile_armed;
static bool profile_need_disarm;
static int64_t profile_armed_us;
static uint8_t profile_data[ST712X_PROFILE_BYTES];
static uint32_t profile_sequence;
static unsigned matrix_empty_count;
static int64_t matrix_armed_us;
static int64_t matrix_next_us;
static st712x_matrix_info_t matrix_info;
static uint8_t matrix_data[2][ST712X_MATRIX_MAX_PACKETS][ST712X_MATRIX_PACKET_BYTES];
static uint8_t matrix_active;
static portMUX_TYPE matrix_lock = portMUX_INITIALIZER_UNLOCKED;

static void matrix_state(uint8_t state)
{
    portENTER_CRITICAL(&matrix_lock);
    matrix_info.state = state;
    portEXIT_CRITICAL(&matrix_lock);
}

static void matrix_error(uint8_t state)
{
    portENTER_CRITICAL(&matrix_lock);
    matrix_info.state = state;
    ++matrix_info.errors;
    portEXIT_CRITICAL(&matrix_lock);
}

static void matrix_disarm(int64_t now_us)
{
    uint8_t disable = 0;
    if (esp_lcd_panel_io_tx_param(io, ST712X_DIFF_ENABLE_REG, &disable, 1) != ESP_OK) {
        matrix_error(3);
        return;
    }
    matrix_armed = false;
    matrix_need_disarm = false;
    matrix_next_us = now_us + ST712X_MATRIX_INTERVAL_US;
    if (!atomic_load(&matrix_requested)) matrix_state(0);
}

static void profile_disarm(int64_t now_us)
{
    uint8_t disable = 0;
    if (esp_lcd_panel_io_tx_param(io, ST712X_DEVICE_CONTROL_REG,
                                  &disable, 1) != ESP_OK) {
        matrix_error(3);
        return;
    }
    profile_armed = false;
    profile_need_disarm = false;
    matrix_next_us = now_us + ST712X_MATRIX_INTERVAL_US;
    if (!atomic_load(&matrix_requested)) matrix_state(0);
}

static void profile_capture(uint64_t timestamp_us)
{
    uint8_t raw[ST712X_PROFILE_BYTES];
    int64_t started_us = esp_timer_get_time();
    if (esp_lcd_panel_io_rx_param(io, ST712X_PROFILE_REG,
                                   raw, sizeof(raw)) != ESP_OK) {
        matrix_error(3);
        profile_need_disarm = true;
        return;
    }
    portENTER_CRITICAL(&matrix_lock);
    memcpy(profile_data, raw, sizeof(raw));
    ++matrix_info.sequence;
    profile_sequence = matrix_info.sequence;
    matrix_info.timestamp_us = timestamp_us;
    matrix_info.read_us = (uint32_t)(esp_timer_get_time() - started_us);
    matrix_info.packet_count = 0;
    matrix_info.base_address = ST712X_PROFILE_REG;
    matrix_info.state = 5;
    portEXIT_CRITICAL(&matrix_lock);
    profile_need_disarm = true;
}

static void matrix_capture(uint64_t timestamp_us)
{
    uint8_t meta[3];
    int64_t started_us = esp_timer_get_time();
    esp_err_t err = esp_lcd_panel_io_rx_param(io, ST712X_DIFF_META_REG,
                                                meta, sizeof(meta));
    uint8_t count = err == ESP_OK ? meta[0] : 0;
    uint16_t base = err == ESP_OK ? (uint16_t)((meta[1] << 8) | meta[2]) : 0;
    if (err == ESP_OK) {
        portENTER_CRITICAL(&matrix_lock);
        matrix_info.packet_count = count;
        matrix_info.base_address = base;
        portEXIT_CRITICAL(&matrix_lock);
    }
    if (err == ESP_OK && count == 0) {
        if (cached.count == 0) {
            matrix_empty_count = 0;
        } else if (++matrix_empty_count >= 3) {
            atomic_store(&matrix_faulted, true);
            matrix_error(4);
        }
        matrix_need_disarm = true;
        return;
    }
    if (err == ESP_OK && (count > ST712X_MATRIX_MAX_PACKETS ||
                          base < 0x0134 || (uint32_t)base + (uint32_t)count *
                          ST712X_MATRIX_PACKET_BYTES > 0x10000U)) {
        atomic_store(&matrix_faulted, true);
        matrix_error(4);
        matrix_need_disarm = true;
        return;
    }
    if (err != ESP_OK) {
        matrix_error(3);
        matrix_need_disarm = true;
        return;
    }
    matrix_empty_count = 0;
    uint8_t staging = matrix_active ^ 1U;
    for (uint8_t i = 0; i < count; ++i) {
        err = esp_lcd_panel_io_rx_param(io,
                base + i * ST712X_MATRIX_PACKET_BYTES,
                matrix_data[staging][i], ST712X_MATRIX_PACKET_BYTES);
        if (err != ESP_OK) break;
    }
    matrix_need_disarm = true;
    if (err != ESP_OK) {
        matrix_error(3);
        return;
    }
    portENTER_CRITICAL(&matrix_lock);
    matrix_active = staging;
    ++matrix_info.sequence;
    matrix_info.timestamp_us = timestamp_us;
    matrix_info.read_us = (uint32_t)(esp_timer_get_time() - started_us);
    matrix_info.packet_count = count;
    matrix_info.base_address = base;
    matrix_info.state = 2;
    portEXIT_CRITICAL(&matrix_lock);
}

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
    uint8_t misc_info = 0;
    if (esp_lcd_panel_io_rx_param(io, ST712X_MISC_INFO_REG,
                                   &misc_info, 1) == ESP_OK) {
        proximity_supported = (misc_info & 0x20U) != 0;
    }
    portENTER_CRITICAL(&matrix_lock);
    matrix_info.proximity_supported = proximity_supported;
    portEXIT_CRITICAL(&matrix_lock);
    ESP_LOGI(TAG, "Proximity raw support bit: %u", proximity_supported);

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

static void sample_scan_rate(int64_t now_us)
{
    if (now_us - last_scan_sample_us < ST712X_SCAN_SAMPLE_US) return;
    uint8_t raw[2];
    if (esp_lcd_panel_io_rx_param(io, ST712X_SENSING_COUNTER_REG,
                                  raw, sizeof(raw)) != ESP_OK) return;
    uint16_t counter = ((uint16_t)raw[0] << 8) | raw[1];
    if (last_scan_sample_us != 0) {
        uint32_t elapsed = (uint32_t)(now_us - last_scan_sample_us);
        uint16_t delta = (uint16_t)(counter - last_sensor_counter);
        stats.sensor_scan_hz = (uint32_t)(((uint64_t)delta * 1000000U + elapsed / 2U) / elapsed);
    }
    stats.sensor_counter = counter;
    last_sensor_counter = counter;
    last_scan_sample_us = now_us;
    /* Read only published mode registers. Never guess at undocumented
       rate-control addresses or write the display/touch firmware table. */
    struct {
        uint16_t reg;
        uint8_t *value;
    } const diagnostic[] = {
        { ST712X_DEVICE_STATUS_REG, &stats.device_status },
        { ST712X_DEVICE_CONTROL_REG, &stats.device_control },
        { ST712X_MISC_INFO_REG, &stats.misc_info },
        { ST712X_MISC_CONTROL_REG, &stats.misc_control },
    };
    stats.diagnostic_valid = 0;
    for (unsigned i = 0; i < sizeof(diagnostic) / sizeof(diagnostic[0]); ++i) {
        if (esp_lcd_panel_io_rx_param(io, diagnostic[i].reg,
                                      diagnostic[i].value, 1) == ESP_OK) {
            stats.diagnostic_valid |= 1U << i;
        }
    }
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
    bool matrix_wanted = atomic_load(&matrix_requested) &&
        now_us - atomic_load(&matrix_lease_us) < ST712X_MATRIX_LEASE_US;
    if (!matrix_wanted) atomic_store(&matrix_requested, false);
    if (matrix_armed && (matrix_need_disarm || !matrix_wanted ||
                         now_us - matrix_armed_us >= ST712X_MATRIX_WAIT_US)) {
        matrix_disarm(now_us);
    }
    if (profile_armed && (profile_need_disarm || !matrix_wanted ||
                          now_us - profile_armed_us >= ST712X_MATRIX_WAIT_US)) {
        profile_disarm(now_us);
    }
    if (!matrix_wanted && !matrix_armed && !profile_armed) {
        matrix_empty_count = 0;
        matrix_state(0);
    }
    if (matrix_wanted && !matrix_armed && !profile_armed && now_us >= matrix_next_us) {
        uint8_t enable = 1;
        if (!atomic_load(&matrix_faulted)) {
            if (esp_lcd_panel_io_tx_param(io, ST712X_DIFF_ENABLE_REG,
                                           &enable, 1) == ESP_OK) {
                matrix_armed = true;
                matrix_armed_us = now_us;
                matrix_state(1);
            } else {
                matrix_error(3);
                matrix_next_us = now_us + ST712X_MATRIX_INTERVAL_US;
            }
        } else if (proximity_supported) {
            enable = ST712X_PROXIMITY_ENABLE;
            if (esp_lcd_panel_io_tx_param(io, ST712X_DEVICE_CONTROL_REG,
                                           &enable, 1) == ESP_OK) {
                profile_armed = true;
                profile_armed_us = now_us;
                matrix_state(6);
            } else {
                matrix_error(3);
                matrix_next_us = now_us + ST712X_MATRIX_INTERVAL_US;
            }
        } else {
            matrix_state(4);
        }
    }
    /* INT signals fresh data. Poll occasionally to recover a missed edge. */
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
        if (matrix_armed && decoded == ST712X_FRAME_UPDATED) {
            matrix_capture((uint64_t)started_us);
            if (matrix_need_disarm) matrix_disarm(esp_timer_get_time());
        }
        if (profile_armed && (frame[0] & ST712X_WITH_PROX_RAW)) {
            profile_capture((uint64_t)started_us);
            if (profile_need_disarm) profile_disarm(esp_timer_get_time());
        }
        if (decoded == ST712X_FRAME_INVALID) {
            ++stats.errors;
            ESP_LOGW(TAG, "Invalid touch frame");
            return ESP_ERR_INVALID_RESPONSE;
        }
        if (decoded == ST712X_FRAME_UPDATED) ++stats.frames;
    }
    sample_scan_rate(esp_timer_get_time());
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

void st712x_fast_set_matrix(bool enabled)
{
    bool previous = atomic_exchange(&matrix_requested, enabled);
    if (enabled) {
        atomic_store(&matrix_lease_us, esp_timer_get_time());
        if (!previous) {
            atomic_store(&matrix_faulted, false);
        }
    }
}

void st712x_fast_get_matrix_info(st712x_matrix_info_t *out)
{
    if (!out) return;
    portENTER_CRITICAL(&matrix_lock);
    *out = matrix_info;
    portEXIT_CRITICAL(&matrix_lock);
}

bool st712x_fast_get_matrix_packet(uint32_t sequence, uint8_t index,
                                   uint8_t out[ST712X_MATRIX_PACKET_BYTES])
{
    if (!out) return false;
    bool found = false;
    portENTER_CRITICAL(&matrix_lock);
    if (sequence != 0 && sequence == matrix_info.sequence &&
        index < matrix_info.packet_count) {
        memcpy(out, matrix_data[matrix_active][index], ST712X_MATRIX_PACKET_BYTES);
        found = true;
    }
    portEXIT_CRITICAL(&matrix_lock);
    return found;
}

bool st712x_fast_get_profile(uint32_t sequence,
                             uint8_t out[ST712X_PROFILE_BYTES])
{
    if (!out) return false;
    bool found = false;
    portENTER_CRITICAL(&matrix_lock);
    if (sequence != 0 && sequence == profile_sequence) {
        memcpy(out, profile_data, ST712X_PROFILE_BYTES);
        found = true;
    }
    portEXIT_CRITICAL(&matrix_lock);
    return found;
}
