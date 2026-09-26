#pragma once

#include <stdint.h>

#include "gesture.h"

#define PTP_MAX_CONTACTS 5
#define PTP_REPORT_BYTES (PTP_MAX_CONTACTS * 5 + 4)

typedef struct {
    uint8_t bytes[PTP_REPORT_BYTES];
} ptp_report_t;

typedef struct {
    gesture_sample_t previous;
    bool have_previous;
} ptp_state_t;

void ptp_state_reset(ptp_state_t *state);
/* May return two reports when a released contact and a new contact would
   exceed five slots in one USB frame. */
unsigned ptp_make_reports(ptp_state_t *state, const gesture_sample_t *sample,
                          ptp_report_t reports[2]);
