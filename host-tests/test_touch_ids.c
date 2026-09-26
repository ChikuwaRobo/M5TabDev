#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

#include "touch_ids.h"

#undef assert
#define assert(expression) do { \
    if (!(expression)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expression); \
        exit(1); \
    } \
} while (0)

static gesture_sample_t make_two(int x0, int x1)
{
    gesture_sample_t sample = {.count = 2};
    sample.points[0] = (gesture_point_t){.id = 0, .x = x0, .y = 100};
    sample.points[1] = (gesture_point_t){.id = 0, .x = x1, .y = 100};
    return sample;
}

int main(void)
{
    touch_ids_state_t state;
    touch_ids_reset(&state);
    gesture_sample_t hardware = make_two(100, 400);
    hardware.points[0].id = 3;
    hardware.points[1].id = 4;
    touch_ids_assign(&state, &hardware);
    assert(hardware.points[0].id == 3 && hardware.points[1].id == 4);
    touch_ids_reset(&state);
    gesture_sample_t first = make_two(100, 400);
    touch_ids_assign(&state, &first);
    assert(first.points[0].id != first.points[1].id);

    gesture_sample_t swapped = make_two(405, 105);
    touch_ids_assign(&state, &swapped);
    assert(swapped.points[0].id == first.points[1].id);
    assert(swapped.points[1].id == first.points[0].id);

    gesture_sample_t one = {.count = 1};
    one.points[0] = (gesture_point_t){.id = 0, .x = 410, .y = 100};
    touch_ids_assign(&state, &one);
    assert(one.points[0].id == first.points[1].id);

    gesture_sample_t jump = {.count = 1};
    jump.points[0] = (gesture_point_t){.id = 0, .x = 800, .y = 100};
    touch_ids_assign(&state, &jump);
    assert(jump.points[0].id != one.points[0].id);

    gesture_sample_t none = {0};
    touch_ids_assign(&state, &none);
    gesture_sample_t five = {.count = 5};
    for (unsigned i = 0; i < 5; ++i) {
        five.points[i] = (gesture_point_t){.id = 0, .x = (int16_t)(i * 200), .y = 200};
    }
    touch_ids_assign(&state, &five);
    for (unsigned i = 0; i < 5; ++i) {
        for (unsigned j = i + 1; j < 5; ++j) assert(five.points[i].id != five.points[j].id);
    }
    puts("stable contact IDs passed");
    return 0;
}
