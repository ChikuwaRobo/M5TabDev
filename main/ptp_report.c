#include "ptp_report.h"

#include <string.h>

static bool contains_id(const gesture_sample_t *sample, uint8_t id)
{
    for (unsigned i = 0; i < sample->count; ++i) {
        if (sample->points[i].id == id) return true;
    }
    return false;
}

static void write_contact(ptp_report_t *report, unsigned index,
                          const gesture_point_t *point, bool tip)
{
    uint16_t x = (uint16_t)((uint32_t)point->x * 4095U / 1279U);
    uint16_t y = (uint16_t)((uint32_t)point->y * 2303U / 719U);
    uint8_t *dst = &report->bytes[index * 5];
    dst[0] = (uint8_t)(1U | (tip ? 2U : 0U) | ((point->id & 15U) << 2));
    dst[1] = (uint8_t)x;
    dst[2] = (uint8_t)(x >> 8);
    dst[3] = (uint8_t)y;
    dst[4] = (uint8_t)(y >> 8);
}

static void finish(ptp_report_t *report, unsigned count, uint32_t time_ms)
{
    uint16_t scan_time = (uint16_t)(time_ms * 10U); /* HID unit: 100 us */
    report->bytes[PTP_MAX_CONTACTS * 5] = (uint8_t)scan_time;
    report->bytes[PTP_MAX_CONTACTS * 5 + 1] = (uint8_t)(scan_time >> 8);
    report->bytes[PTP_MAX_CONTACTS * 5 + 2] = (uint8_t)count;
}

void ptp_state_reset(ptp_state_t *state)
{
    memset(state, 0, sizeof(*state));
}

unsigned ptp_make_reports(ptp_state_t *state, const gesture_sample_t *sample,
                          ptp_report_t reports[2])
{
    if (!state || !sample || !reports || sample->count > PTP_MAX_CONTACTS) return 0;
    unsigned lifted = 0;
    if (state->have_previous) {
        for (unsigned i = 0; i < state->previous.count; ++i) {
            if (!contains_id(sample, state->previous.points[i].id)) ++lifted;
        }
    }
    memset(reports, 0, sizeof(ptp_report_t) * 2);
    unsigned count = 0;
    unsigned report_count = 1;
    if (lifted + sample->count > PTP_MAX_CONTACTS) {
        /* First finish old contacts, then announce the new complete frame. */
        for (unsigned i = 0; i < state->previous.count; ++i) {
            const gesture_point_t *old = &state->previous.points[i];
            write_contact(&reports[0], count++, old, contains_id(sample, old->id));
        }
        finish(&reports[0], count, sample->time_ms);
        report_count = 2;
        count = 0;
    } else if (state->have_previous) {
        for (unsigned i = 0; i < state->previous.count; ++i) {
            const gesture_point_t *old = &state->previous.points[i];
            if (!contains_id(sample, old->id)) write_contact(&reports[0], count++, old, false);
        }
    }
    for (unsigned i = 0; i < sample->count; ++i) {
        write_contact(&reports[report_count - 1], count++, &sample->points[i], true);
    }
    finish(&reports[report_count - 1], count, sample->time_ms);
    state->previous = *sample;
    state->have_previous = true;
    return report_count;
}
