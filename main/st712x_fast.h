#pragma once

#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "gesture.h"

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
