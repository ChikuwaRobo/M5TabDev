#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ptp_report.h"

#define CHECK(expression) do { \
    if (!(expression)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expression); \
        exit(1); \
    } \
} while (0)

int main(void)
{
    ptp_state_t state;
    ptp_report_t reports[2];
    ptp_state_reset(&state);
    gesture_sample_t sample = {.time_ms = 10};
    CHECK(ptp_make_reports(&state, &sample, reports) == 1);
    CHECK(reports[0].bytes[27] == 0);

    sample.count = 1;
    sample.points[0] = (gesture_point_t){.id = 4, .x = 1279, .y = 719};
    CHECK(ptp_make_reports(&state, &sample, reports) == 1);
    CHECK(reports[0].bytes[0] == (uint8_t)(3 | (4 << 2)));
    CHECK(reports[0].bytes[1] == 0xff && reports[0].bytes[2] == 0x0f);
    CHECK(reports[0].bytes[3] == 0xff && reports[0].bytes[4] == 0x08);
    CHECK(reports[0].bytes[25] == 100 && reports[0].bytes[27] == 1);

    sample.count = 2;
    sample.points[1] = (gesture_point_t){.id = 7, .x = 300, .y = 400};
    CHECK(ptp_make_reports(&state, &sample, reports) == 1);
    sample.points[0] = sample.points[1];
    sample.count = 1;
    CHECK(ptp_make_reports(&state, &sample, reports) == 1);
    CHECK(reports[0].bytes[27] == 2);
    CHECK(reports[0].bytes[0] == (uint8_t)(1 | (4 << 2))); /* Lift. */
    CHECK(reports[0].bytes[5] == (uint8_t)(3 | (7 << 2)));

    ptp_state_reset(&state);
    sample.count = 5;
    for (unsigned i = 0; i < 5; ++i) {
        sample.points[i] = (gesture_point_t){.id = (uint8_t)i, .x = 100, .y = 100};
    }
    CHECK(ptp_make_reports(&state, &sample, reports) == 1);
    for (unsigned i = 0; i < 5; ++i) sample.points[i].id = (uint8_t)(i + 1);
    CHECK(ptp_make_reports(&state, &sample, reports) == 2);
    CHECK(reports[0].bytes[27] == 5 && reports[1].bytes[27] == 5);
    CHECK((reports[0].bytes[0] & 2U) == 0); /* Old slot 0 lifted first. */
    CHECK((reports[1].bytes[20] >> 2) == 5); /* New slot 5 in second frame. */
    puts("PTP report tests passed");
    return 0;
}
