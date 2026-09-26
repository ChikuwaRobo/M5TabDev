#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "gesture.h"

void touch_trace_record(const gesture_sample_t *sample, const gesture_event_t *events,
                        unsigned event_count, bool fast_backend);
bool touch_trace_read(uint32_t cursor, uint8_t reply[27]);
void touch_trace_enable_raw(bool enabled);
bool touch_trace_raw_enabled(void);
void touch_trace_set_raw_ids(uint8_t first, uint8_t second);
