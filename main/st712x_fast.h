#pragma once

#include <stdbool.h>
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "gesture.h"
#include "st712x_frame.h"

#define ST712X_RAW_RING_SIZE 64
#define ST712X_MATRIX_MAX_PACKETS 32
#define ST712X_MATRIX_PACKET_BYTES 101
#define ST712X_PROFILE_BYTES 145

typedef struct {
    uint8_t state; /* 0=off, 1=2D waiting, 2=2D ready, 3=I2C error,
                      4=unsupported, 5=1D ready, 6=1D waiting */
    uint8_t packet_count;
    uint16_t base_address;
    uint32_t sequence;
    uint64_t timestamp_us;
    uint32_t read_us;
    uint32_t errors;
    uint8_t proximity_supported;
} st712x_matrix_info_t;

typedef struct {
    uint32_t sequence;
    uint64_t timestamp_us;
    uint32_t read_us;
    uint8_t result;
    uint8_t firmware;
    uint8_t slots;
    uint8_t length;
    uint16_t max_x;
    uint16_t max_y;
    uint8_t data[ST712X_FRAME_BYTES(ST712X_MAX_SLOTS)];
} st712x_raw_frame_t;

typedef struct {
    uint32_t i2c_hz;
    uint32_t reads;
    uint32_t frames;
    uint32_t errors;
    uint32_t last_read_us;
    uint32_t max_read_us;
    uint32_t sensor_scan_hz;
    uint16_t sensor_counter;
    uint8_t device_status;
    uint8_t device_control;
    uint8_t misc_info;
    uint8_t misc_control;
    uint8_t diagnostic_valid; /* Bits 0..3 correspond to the four registers above. */
} st712x_fast_stats_t;

/* ST7121/ST7123 only. The GT911 continues to use the Tab5 BSP driver. */
esp_err_t st712x_fast_init(void);
esp_err_t st712x_fast_start_irq(TaskHandle_t task);
esp_err_t st712x_fast_read(gesture_sample_t *sample);
void st712x_fast_get_stats(st712x_fast_stats_t *stats);
/* cursor=UINT32_MAX returns the latest report; otherwise the oldest report
   whose sequence is at least cursor. Returns false when no report is ready. */
bool st712x_fast_get_raw(uint32_t cursor, st712x_raw_frame_t *out);
/* Opt-in difference matrix. Only the touch task touches the I2C device.
   The caller must refresh 'true' at least once every 3 seconds. */
void st712x_fast_set_matrix(bool enabled);
void st712x_fast_get_matrix_info(st712x_matrix_info_t *out);
bool st712x_fast_get_matrix_packet(uint32_t sequence, uint8_t index,
                                   uint8_t out[ST712X_MATRIX_PACKET_BYTES]);
bool st712x_fast_get_profile(uint32_t sequence,
                             uint8_t out[ST712X_PROFILE_BYTES]);
