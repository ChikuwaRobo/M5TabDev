#pragma once

#include <stddef.h>
#include <stdint.h>

#include "gesture.h"

#define ST712X_MAX_SLOTS 10
#define ST712X_FRAME_HEADER_BYTES 4
#define ST712X_SLOT_BYTES 7
#define ST712X_FRAME_BYTES(slots) (ST712X_FRAME_HEADER_BYTES + ST712X_SLOT_BYTES * (slots))

typedef enum {
    ST712X_FRAME_INVALID,
    ST712X_FRAME_NO_CHANGE,
    ST712X_FRAME_UPDATED,
} st712x_frame_result_t;

/* Decode one full report starting at register 0x0010. The slot index is the
   contact ID; compacting valid points must not change their identities. */
st712x_frame_result_t st712x_frame_decode(const uint8_t *data, size_t size,
                                          uint8_t slots, gesture_sample_t *sample);
