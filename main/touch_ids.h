#pragma once

#include "gesture.h"

typedef struct {
    gesture_sample_t previous;
    uint8_t next_id;
    bool synthetic;
} touch_ids_state_t;

void touch_ids_reset(touch_ids_state_t *state);
void touch_ids_assign(touch_ids_state_t *state, gesture_sample_t *sample);
