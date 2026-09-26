#include "gesture.h"

#include <string.h>

static int abs_int(int x) { return x < 0 ? -x : x; }
static int limit_int(int x, int limit)
{
    if (x > limit) return limit;
    if (x < -limit) return -limit;
    return x;
}

static void emit(gesture_event_t *events, unsigned *n, int dx, int dy, int wheel, uint8_t buttons)
{
    if (*n < GESTURE_MAX_EVENTS) {
        events[*n] = (gesture_event_t){.dx = dx, .dy = dy, .wheel = wheel, .buttons = buttons};
        ++*n;
    }
}

void gesture_reset(gesture_state_t *state)
{
    memset(state, 0, sizeof(*state));
}

static bool positions(const gesture_state_t *state, const gesture_sample_t *sample, int *x, int *y)
{
    int found = 0;
    *x = 0;
    *y = 0;
    for (unsigned k = 0; k < state->count; ++k) {
        bool matched = false;
        for (unsigned i = 0; i < sample->count; ++i) {
            if (sample->points[i].id == state->ids[k]) {
                *x += sample->points[i].x;
                *y += sample->points[i].y;
                matched = true;
                ++found;
                break;
            }
        }
        if (!matched) return false;
    }
    *x /= found;
    *y /= found;
    return true;
}

static void begin(gesture_state_t *state, const gesture_sample_t *sample)
{
    state->count = sample->count;
    state->down_ms = sample->time_ms;
    state->tap_possible = sample->count <= 2;
    state->scrolling = false;
    state->scroll_remainder = 0;
    state->double_candidate = false;
    if (sample->count > 0) {
        state->ids[0] = sample->points[0].id;
        state->ids[1] = sample->count > 1 ? sample->points[1].id : 0;
        /* Gestures use at most two contacts. Do not look past ids[2] when
           the controller reports three or more simultaneous contacts. */
        int x = sample->points[0].x, y = sample->points[0].y;
        if (sample->count <= 2) positions(state, sample, &x, &y);
        state->start_x = state->last_x = x;
        state->start_y = state->last_y = y;
        if (sample->count == 1 && state->last_tap_valid &&
            sample->time_ms - state->last_tap_ms <= GESTURE_DOUBLE_TAP_MS &&
            abs_int(x - state->last_tap_x) <= GESTURE_TAP_MOVE_PX &&
            abs_int(y - state->last_tap_y) <= GESTURE_TAP_MOVE_PX) {
            state->double_candidate = true;
        }
    }
}

unsigned gesture_process(gesture_state_t *state, const gesture_sample_t *sample,
                         gesture_event_t events[GESTURE_MAX_EVENTS])
{
    unsigned n = 0;
    if (sample->count > GESTURE_MAX_POINTS) return 0;

    if (sample->count != state->count) {
        if (state->left_down) {
            state->left_down = false;
            emit(events, &n, 0, 0, 0, 0);
        } else if (sample->count == 0 && state->tap_possible &&
                   sample->time_ms - state->down_ms <= GESTURE_TAP_MS) {
            if (state->count == 1) {
                emit(events, &n, 0, 0, 0, GESTURE_BUTTON_LEFT);
                emit(events, &n, 0, 0, 0, 0);
                state->last_tap_valid = true;
                state->last_tap_ms = sample->time_ms;
                state->last_tap_x = state->last_x;
                state->last_tap_y = state->last_y;
            } else if (state->count == 2) {
                emit(events, &n, 0, 0, 0, GESTURE_BUTTON_RIGHT);
                emit(events, &n, 0, 0, 0, 0);
                state->last_tap_valid = false;
            }
        } else if (state->count != 0) {
            state->last_tap_valid = false;
        }
        if (sample->count != 0) {
            /* A finger-count transition cancels a tap and starts a new motion baseline. */
            if (state->count != 0) state->last_tap_valid = false;
            begin(state, sample);
            if (state->count > 2) state->tap_possible = false;
        } else {
            state->count = 0;
            state->tap_possible = false;
            state->double_candidate = false;
        }
        return n;
    }
    if (sample->count == 0 || sample->count > 2) return n;

    int x = 0, y = 0;
    if (!positions(state, sample, &x, &y)) {
        /* Reused or reordered controller IDs must never create a pointer jump. */
        state->tap_possible = false;
        state->double_candidate = false;
        if (state->left_down) {
            state->left_down = false;
            emit(events, &n, 0, 0, 0, 0);
        }
        begin(state, sample);
        state->tap_possible = false;
        state->double_candidate = false;
        return n;
    }
    const int dx = x - state->last_x;
    const int dy = y - state->last_y;
    if (state->count == 1 &&
        (abs_int(dx) > GESTURE_POINTER_JUMP_PX ||
         abs_int(dy) > GESTURE_POINTER_JUMP_PX)) {
        state->last_x = x;
        state->last_y = y;
        state->tap_possible = false;
        return n;
    }
    const int from_x = x - state->start_x;
    const int from_y = y - state->start_y;
    if (abs_int(from_x) > GESTURE_TAP_MOVE_PX || abs_int(from_y) > GESTURE_TAP_MOVE_PX ||
        sample->time_ms - state->down_ms > GESTURE_TAP_MS) state->tap_possible = false;

    if (state->count == 1) {
        if (state->double_candidate && !state->left_down &&
            (sample->time_ms - state->down_ms >= GESTURE_TAP_MS ||
             abs_int(from_x) > GESTURE_TAP_MOVE_PX || abs_int(from_y) > GESTURE_TAP_MOVE_PX)) {
            state->left_down = true;
            state->tap_possible = false;
            state->last_tap_valid = false;
            emit(events, &n, 0, 0, 0, GESTURE_BUTTON_LEFT);
        }
        if (dx || dy) {
            emit(events, &n,
                 limit_int(dx * GESTURE_POINTER_GAIN_NUM / GESTURE_POINTER_GAIN_DEN,
                           GESTURE_POINTER_MAX_STEP),
                 limit_int(dy * GESTURE_POINTER_GAIN_NUM / GESTURE_POINTER_GAIN_DEN,
                           GESTURE_POINTER_MAX_STEP), 0,
                 state->left_down ? GESTURE_BUTTON_LEFT : 0);
        }
    } else {
        if (!state->scrolling && abs_int(from_y) >= GESTURE_SCROLL_START_PX) {
            state->scrolling = true;
            state->tap_possible = false;
            state->scroll_remainder = from_y;
        } else if (state->scrolling) {
            state->scroll_remainder += dy;
        }
        if (state->scrolling) {
            int steps = state->scroll_remainder / GESTURE_SCROLL_STEP_PX;
            if (steps) {
                /* Finger moving down scrolls content down: negative HID wheel. */
                emit(events, &n, 0, 0, -steps, 0);
                state->scroll_remainder -= steps * GESTURE_SCROLL_STEP_PX;
            }
        }
    }
    state->last_x = x;
    state->last_y = y;
    return n;
}
