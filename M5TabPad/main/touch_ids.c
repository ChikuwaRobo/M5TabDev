#include "touch_ids.h"

#include <string.h>

/* A jump larger than this in one frame starts a new contact. Coordinates are
   landscape pixels. Some BSP touch drivers do not expose hardware contact IDs,
   so spatial matching supplies stable HID IDs only when IDs are duplicated. */
#define MAX_MATCH_DISTANCE_PX 120

void touch_ids_reset(touch_ids_state_t *state)
{
    if (state) memset(state, 0, sizeof(*state));
}

void touch_ids_assign(touch_ids_state_t *state, gesture_sample_t *sample)
{
    if (!state || !sample || sample->count > GESTURE_MAX_POINTS) return;
    if (sample->count == 0) {
        state->previous = *sample;
        state->synthetic = false;
        return;
    }
    bool hardware_ids_unique = true;
    for (unsigned i = 0; i < sample->count; ++i) {
        if (sample->points[i].id > 15) hardware_ids_unique = false;
        for (unsigned j = 0; j < i; ++j) {
            if (sample->points[i].id == sample->points[j].id) hardware_ids_unique = false;
        }
    }
    if (hardware_ids_unique && !state->synthetic) {
        state->previous = *sample;
        return;
    }
    if (!hardware_ids_unique) state->synthetic = true;
    bool old_used[GESTURE_MAX_POINTS] = {0};
    bool new_used[GESTURE_MAX_POINTS] = {0};
    int new_ids[GESTURE_MAX_POINTS];
    for (unsigned i = 0; i < GESTURE_MAX_POINTS; ++i) new_ids[i] = -1;

    for (;;) {
        unsigned best_old = 0, best_new = 0;
        int best_distance = MAX_MATCH_DISTANCE_PX * MAX_MATCH_DISTANCE_PX + 1;
        for (unsigned old = 0; old < state->previous.count; ++old) {
            if (old_used[old]) continue;
            for (unsigned current = 0; current < sample->count; ++current) {
                if (new_used[current]) continue;
                int dx = sample->points[current].x - state->previous.points[old].x;
                int dy = sample->points[current].y - state->previous.points[old].y;
                int distance = dx * dx + dy * dy;
                if (distance < best_distance) {
                    best_distance = distance;
                    best_old = old;
                    best_new = current;
                }
            }
        }
        if (best_distance > MAX_MATCH_DISTANCE_PX * MAX_MATCH_DISTANCE_PX) break;
        old_used[best_old] = true;
        new_used[best_new] = true;
        new_ids[best_new] = state->previous.points[best_old].id;
    }

    for (unsigned i = 0; i < sample->count; ++i) {
        if (new_ids[i] >= 0) continue;
        for (unsigned attempt = 0; attempt < 16; ++attempt) {
            uint8_t candidate = state->next_id++ & 15U;
            bool occupied = false;
            for (unsigned j = 0; j < sample->count; ++j) {
                if (new_ids[j] == candidate) occupied = true;
            }
            for (unsigned j = 0; j < state->previous.count; ++j) {
                if (state->previous.points[j].id == candidate) occupied = true;
            }
            if (!occupied) {
                new_ids[i] = candidate;
                break;
            }
        }
    }
    for (unsigned i = 0; i < sample->count; ++i) sample->points[i].id = (uint8_t)new_ids[i];
    state->previous = *sample;
}
