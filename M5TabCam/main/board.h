#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "vision.h"

void display_start_white(void);
void display_light(bool on);
void camera_start(image_layout_t *image);
bool camera_next(const uint16_t **pixels, int64_t *ready_us);
void camera_release(void);
void camera_set_gain(unsigned gain_index);
