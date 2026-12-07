#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gesture.h"

/* Release builds define NDEBUG; keep every input-sequence check active. */
#undef assert
#define assert(expression) do { \
    if (!(expression)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expression); \
        exit(1); \
    } \
} while (0)

static gesture_state_t state;
static gesture_event_t events[GESTURE_MAX_EVENTS];

static unsigned sample(uint32_t t, uint8_t count, uint8_t id0, int x0, int y0,
                       uint8_t id1, int x1, int y1)
{
    gesture_sample_t s = {.time_ms = t, .count = count};
    if (count > 0) s.points[0] = (gesture_point_t){id0, x0, y0};
    if (count > 1) s.points[1] = (gesture_point_t){id1, x1, y1};
    memset(events, 0, sizeof(events));
    return gesture_process(&state, &s, events);
}

static void reset(void) { gesture_reset(&state); }

static void extra_contacts_are_ignored(void)
{
    reset();
    gesture_sample_t s = {.time_ms = 10, .count = 5};
    for (unsigned i = 0; i < s.count; ++i) {
        s.points[i] = (gesture_point_t){.id = (uint8_t)i, .x = (int16_t)(20 * i), .y = 50};
    }
    assert(gesture_process(&state, &s, events) == 0);
    s.time_ms = 20;
    assert(gesture_process(&state, &s, events) == 0);
    s.count = 0;
    s.time_ms = 30;
    assert(gesture_process(&state, &s, events) == 0);
}

static void tap_and_double_click(void)
{
    reset();
    assert(sample(0, 1, 1, 100, 100, 0, 0, 0) == 0);
    assert(sample(70, 0, 0, 0, 0, 0, 0, 0) == 2);
    assert(events[0].buttons == GESTURE_BUTTON_LEFT && events[1].buttons == 0);
    assert(sample(180, 1, 1, 104, 102, 0, 0, 0) == 0);
    assert(sample(230, 0, 0, 0, 0, 0, 0, 0) == 2);
    assert(events[0].buttons == GESTURE_BUTTON_LEFT && events[1].buttons == 0);
}

static void drag(void)
{
    reset();
    sample(0, 1, 1, 100, 100, 0, 0, 0);
    sample(50, 0, 0, 0, 0, 0, 0, 0);
    sample(100, 1, 1, 100, 100, 0, 0, 0);
    assert(sample(281, 1, 1, 100, 100, 0, 0, 0) == 1);
    assert(events[0].buttons == GESTURE_BUTTON_LEFT);
    assert(sample(300, 1, 1, 120, 110, 0, 0, 0) == 1);
    assert(events[0].buttons == GESTURE_BUTTON_LEFT && events[0].dx == 20 && events[0].dy == 10);
    assert(sample(320, 0, 0, 0, 0, 0, 0, 0) == 1);
    assert(events[0].buttons == 0);
}

static void right_click_and_scroll(void)
{
    reset();
    sample(0, 2, 1, 100, 100, 2, 200, 100);
    assert(sample(90, 0, 0, 0, 0, 0, 0, 0) == 2);
    assert(events[0].buttons == GESTURE_BUTTON_RIGHT && events[1].buttons == 0);
    sample(300, 2, 1, 100, 100, 2, 200, 100);
    assert(sample(325, 2, 1, 100, 145, 2, 200, 145) == 1);
    assert(events[0].wheel == -1);
    assert(sample(350, 0, 0, 0, 0, 0, 0, 0) == 0);
}

static void id_changes_and_disconnect(void)
{
    reset();
    sample(0, 1, 1, 100, 100, 0, 0, 0);
    assert(sample(10, 1, 9, 600, 600, 0, 0, 0) == 0);
    assert(sample(20, 1, 9, 605, 602, 0, 0, 0) == 1);
    assert(events[0].dx == 5 && events[0].dy == 2);
    reset();
    sample(0, 2, 1, 100, 100, 2, 200, 100);
    assert(sample(20, 2, 2, 200, 100, 1, 100, 100) == 0);
    sample(30, 0, 0, 0, 0, 0, 0, 0);
    reset();
    sample(100, 1, 1, 100, 100, 0, 0, 0);
    sample(130, 0, 0, 0, 0, 0, 0, 0);
    sample(180, 1, 1, 100, 100, 0, 0, 0);
    sample(361, 1, 1, 100, 100, 0, 0, 0);
    assert(state.left_down);
    gesture_reset(&state); /* USB detach/reconnect path */
    assert(!state.left_down && !state.last_tap_valid);
    assert(sample(370, 0, 0, 0, 0, 0, 0, 0) == 0);
}

static void pointer_jump_is_contained(void)
{
    reset();
    sample(0, 1, 1, 100, 100, 0, 0, 0);
    assert(sample(4, 1, 1, 500, 500, 0, 0, 0) == 0);
    assert(sample(8, 1, 1, 550, 470, 0, 0, 0) == 1);
    assert(events[0].dx == 24 && events[0].dy == -24);
}

int main(void)
{
    tap_and_double_click();
    drag();
    right_click_and_scroll();
    id_changes_and_disconnect();
    extra_contacts_are_ignored();
    pointer_jump_is_contained();
    puts("gesture sequences passed");
    return 0;
}
