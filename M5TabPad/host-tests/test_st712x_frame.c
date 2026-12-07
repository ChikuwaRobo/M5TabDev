#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "st712x_frame.h"

#define CHECK(expression) do { \
    if (!(expression)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expression); \
        exit(1); \
    } \
} while (0)

static void put_point(uint8_t *frame, unsigned slot, unsigned x, unsigned y)
{
    uint8_t *p = frame + ST712X_FRAME_HEADER_BYTES + ST712X_SLOT_BYTES * slot;
    p[0] = (uint8_t)(0x80U | ((x >> 8) & 0x3fU));
    p[1] = (uint8_t)x;
    p[2] = (uint8_t)(y >> 8);
    p[3] = (uint8_t)y;
}

int main(void)
{
    uint8_t frame[ST712X_FRAME_BYTES(ST712X_MAX_SLOTS)] = {0};
    gesture_sample_t sample = {.time_ms = 123};
    frame[0] = 0x08;
    put_point(frame, 0, 100, 200);
    put_point(frame, 4, 120, 220);
    CHECK(st712x_frame_decode(frame, sizeof(frame), 10, &sample) == ST712X_FRAME_UPDATED);
    CHECK(sample.count == 2 && sample.time_ms == 123);
    CHECK(sample.points[0].id == 0 && sample.points[0].x == 1079 && sample.points[0].y == 100);
    CHECK(sample.points[1].id == 4 && sample.points[1].x == 1059 && sample.points[1].y == 120);

    frame[0] = 0;
    CHECK(st712x_frame_decode(frame, sizeof(frame), 10, &sample) == ST712X_FRAME_NO_CHANGE);
    CHECK(sample.count == 2 && sample.points[1].id == 4);

    frame[0] = 0x08;
    memset(frame + ST712X_FRAME_HEADER_BYTES, 0, sizeof(frame) - ST712X_FRAME_HEADER_BYTES);
    CHECK(st712x_frame_decode(frame, sizeof(frame), 10, &sample) == ST712X_FRAME_UPDATED);
    CHECK(sample.count == 0);

    put_point(frame, 1, 720, 0);
    CHECK(st712x_frame_decode(frame, sizeof(frame), 10, &sample) == ST712X_FRAME_INVALID);
    CHECK(sample.count == 0);
    CHECK(st712x_frame_decode(frame, sizeof(frame) - 1, 10, &sample) == ST712X_FRAME_INVALID);
    CHECK(st712x_frame_decode(frame, sizeof(frame), 11, &sample) == ST712X_FRAME_INVALID);
    puts("st712x frame tests passed");
    return 0;
}
