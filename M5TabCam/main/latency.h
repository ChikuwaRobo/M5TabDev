#pragma once

#include <stdbool.h>
#include <stdint.h>

enum { LATENCY_TRIALS_PER_DIRECTION = 20, LATENCY_LAST_EDGE = 2 * LATENCY_TRIALS_PER_DIRECTION + 1 };

typedef struct {
    unsigned run;
    unsigned index;
    int64_t switched_us;
    bool on;
} light_edge_t;

typedef enum {
    OPTICAL_NONE,
    OPTICAL_HIT,
    OPTICAL_WEAK_HIT,
    OPTICAL_TIMEOUT,
    OPTICAL_LOW_CONTRAST
} optical_status_t;

typedef struct {
    optical_status_t status;
    int64_t ready_delay_us;
    int64_t result_delay_us;
    uint32_t sequence;
    unsigned threshold_q8;
    unsigned luma_q8;
} optical_result_t;

typedef struct {
    unsigned count;
    unsigned mean_q8;
    unsigned min_q8;
    unsigned max_q8;
} plateau_t;

typedef struct {
    unsigned run;
    unsigned edge_index;
    plateau_t plateaus[2];
    optical_result_t first_crossing;
    unsigned consecutive;
    bool plateau_started;
    bool reported;
} optical_state_t;

optical_result_t optical_sample(optical_state_t *state, light_edge_t edge, unsigned luma_q8,
                                uint32_t sequence, int64_t ready_us, int64_t result_us);
