#pragma once

#include <stdbool.h>
#include <stdint.h>

#define GESTURE_MAX_POINTS 5
#define GESTURE_MAX_EVENTS 4

/* All coordinates are landscape pixels. Adjust these after hardware evaluation. */
#define GESTURE_TAP_MS 180U
#define GESTURE_TAP_MOVE_PX 12
#define GESTURE_DOUBLE_TAP_MS 300U
#define GESTURE_SCROLL_START_PX 8
#define GESTURE_SCROLL_STEP_PX 32
#define GESTURE_POINTER_GAIN_NUM 1
#define GESTURE_POINTER_GAIN_DEN 1
#define GESTURE_POINTER_JUMP_PX 96
#define GESTURE_POINTER_MAX_STEP 24

#define GESTURE_BUTTON_LEFT  0x01
#define GESTURE_BUTTON_RIGHT 0x02

typedef struct {
    uint8_t id;
    int16_t x;
    int16_t y;
} gesture_point_t;

typedef struct {
    uint32_t time_ms;
    uint8_t count;
    gesture_point_t points[GESTURE_MAX_POINTS];
} gesture_sample_t;

typedef struct {
    int16_t dx;
    int16_t dy;
    int16_t wheel;
    uint8_t buttons;
} gesture_event_t;

typedef struct {
    uint8_t count;
    uint8_t ids[2];
    int16_t start_x;
    int16_t start_y;
    int16_t last_x;
    int16_t last_y;
    int16_t scroll_remainder;
    uint32_t down_ms;
    uint32_t last_tap_ms;
    int16_t last_tap_x;
    int16_t last_tap_y;
    bool tap_possible;
    bool double_candidate;
    bool last_tap_valid;
    bool scrolling;
    bool left_down;
} gesture_state_t;

void gesture_reset(gesture_state_t *state);
unsigned gesture_process(gesture_state_t *state, const gesture_sample_t *sample,
                         gesture_event_t events[GESTURE_MAX_EVENTS]);
