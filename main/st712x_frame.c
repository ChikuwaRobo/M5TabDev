#include "st712x_frame.h"

#include <stdbool.h>

#define TOUCH_RAW_X_MAX 720U
#define TOUCH_RAW_Y_MAX 1280U
#define ST712X_WITH_COORD 0x08U
#define ST712X_VALID_POINT 0x80U
#define ST712X_COORD_HIGH_MASK 0x3fU

st712x_frame_result_t st712x_frame_decode(const uint8_t *data, size_t size,
                                          uint8_t slots, gesture_sample_t *sample)
{
    if (!data || !sample || slots == 0 || slots > ST712X_MAX_SLOTS ||
        size < ST712X_FRAME_BYTES(slots)) {
        return ST712X_FRAME_INVALID;
    }
    if ((data[0] & ST712X_WITH_COORD) == 0) {
        return ST712X_FRAME_NO_CHANGE;
    }

    gesture_sample_t next = *sample;
    next.count = 0;
    for (uint8_t slot = 0; slot < slots; ++slot) {
        const uint8_t *point = data + ST712X_FRAME_HEADER_BYTES + ST712X_SLOT_BYTES * slot;
        if ((point[0] & ST712X_VALID_POINT) == 0) {
            continue;
        }
        uint16_t raw_x = (uint16_t)((point[0] & ST712X_COORD_HIGH_MASK) << 8) | point[1];
        uint16_t raw_y = (uint16_t)((point[2] & ST712X_COORD_HIGH_MASK) << 8) | point[3];
        if (raw_x >= TOUCH_RAW_X_MAX || raw_y >= TOUCH_RAW_Y_MAX) {
            return ST712X_FRAME_INVALID;
        }
        if (next.count < GESTURE_MAX_POINTS) {
            next.points[next.count++] = (gesture_point_t){
                .id = slot,
                .x = (int16_t)(TOUCH_RAW_Y_MAX - 1U - raw_y),
                .y = (int16_t)raw_x,
            };
        }
    }
    *sample = next;
    return ST712X_FRAME_UPDATED;
}
