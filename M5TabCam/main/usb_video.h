#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "vision.h"

enum { STREAM_FAST_STEP = 8, STREAM_DETAIL_STEP = 4 };

void usb_video_init(const image_layout_t *image);
void usb_video_set_step(unsigned step);
unsigned usb_video_step(void);
void usb_video_offer(const uint16_t *pixels, const image_layout_t *image,
                     unsigned step, uint32_t sequence, int64_t ready_us);
bool usb_video_send(void);
