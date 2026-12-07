#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef void (*uvc_latency_sample_cb_t)(unsigned seq, int64_t ready_us,
                                       unsigned luma_q8, unsigned decode_us);

void uvc_probe_start(void);
bool uvc_compare_start(uvc_latency_sample_cb_t sample_cb);
bool uvc_compare_busy(void);
