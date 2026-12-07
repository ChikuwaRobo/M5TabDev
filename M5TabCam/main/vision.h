#pragma once

#include <stdbool.h>
#include <stdint.h>

enum { SAMPLE_STEP = 8, MAX_IMAGE_WIDTH = 1600, MAX_IMAGE_HEIGHT = 1200, LUMA_SCALE = 256 };

typedef struct {
    unsigned width;
    unsigned height;
    unsigned pitch;  // RGB565 pixels per row, including padding.
} image_layout_t;

typedef struct {
    unsigned x;
    unsigned y;
    unsigned width;
    unsigned height;
    unsigned area;   // Number of matching grid samples.
} ball_t;

ball_t find_orange_ball(const uint16_t *pixels, const image_layout_t *image);
unsigned center_luma_q8(const uint16_t *pixels, const image_layout_t *image);
