#pragma once

#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "gesture.h"

/* ST7121/ST7123 only. The GT911 continues to use the Tab5 BSP driver. */
esp_err_t st712x_fast_init(void);
esp_err_t st712x_fast_start_irq(TaskHandle_t task);
esp_err_t st712x_fast_read(gesture_sample_t *sample);
