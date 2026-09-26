#pragma once

#include <stdbool.h>
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "gesture.h"
#include "st712x_frame.h"

#define ST712X_RAW_RING_SIZE 64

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
} st712x_fast_stats_t;

/* ST7121/ST7123 only. The GT911 continues to use the Tab5 BSP driver. */
esp_err_t st712x_fast_init(void);
esp_err_t st712x_fast_start_irq(TaskHandle_t task);
esp_err_t st712x_fast_read(gesture_sample_t *sample);
void st712x_fast_get_stats(st712x_fast_stats_t *stats);
/* cursor=UINT32_MAX returns the latest report; otherwise the oldest report
   whose sequence is at least cursor. Returns false when no report is ready. */
bool st712x_fast_get_raw(uint32_t cursor, st712x_raw_frame_t *out);
