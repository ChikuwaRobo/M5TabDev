#include "latency.h"

#include "vision.h"

enum {
    RESPONSE_WINDOW_US = 350000,
    PLATEAU_START_US = 420000,
    STRONG_CONTRAST = 12 * LUMA_SCALE,
    MIN_DELTA = 3 * LUMA_SCALE,
    MIN_BAND_GAP = LUMA_SCALE / 8,
    WEAK_CONFIRM_FRAMES = 3
};

static void add_plateau_sample(plateau_t *plateau, unsigned luma_q8)
{
    if (!plateau->count++) {
        plateau->mean_q8 = luma_q8;
        plateau->min_q8 = luma_q8;
        plateau->max_q8 = luma_q8;
        return;
    }
    plateau->mean_q8 = (3 * plateau->mean_q8 + luma_q8 + 2) / 4;
    if (luma_q8 < plateau->min_q8) {
        plateau->min_q8 = luma_q8;
    }
    if (luma_q8 > plateau->max_q8) {
        plateau->max_q8 = luma_q8;
    }
}

optical_result_t optical_sample(optical_state_t *state, light_edge_t edge, unsigned luma_q8,
                                uint32_t sequence, int64_t ready_us, int64_t result_us)
{
    int64_t delay = ready_us - edge.switched_us;
    if (!edge.run || edge.index > LATENCY_LAST_EDGE || delay < 0) {
        return (optical_result_t){0};
    }

    if (state->run != edge.run) {
        *state = (optical_state_t){.run = edge.run};
    }
    if (state->edge_index != edge.index) {
        state->edge_index = edge.index;
        state->consecutive = 0;
        state->plateau_started = false;
        state->reported = false;
    }

    const plateau_t *off = &state->plateaus[0];
    const plateau_t *on = &state->plateaus[1];
    optical_result_t result = {
        .ready_delay_us = delay,
        .result_delay_us = result_us - edge.switched_us,
        .sequence = sequence,
        .luma_q8 = luma_q8,
    };

    if (edge.index >= 2 && !state->reported) {
        int contrast = (int)on->mean_q8 - (int)off->mean_q8;
        bool strong = contrast >= STRONG_CONTRAST;
        bool separated = on->min_q8 >= off->max_q8 + MIN_BAND_GAP;
        if (delay > RESPONSE_WINDOW_US) {
            result.status = OPTICAL_TIMEOUT;
        } else if (off->count < 3 || on->count < 3 || (!strong && !separated)) {
            result.status = OPTICAL_LOW_CONTRAST;
        } else {
            if (strong) {
                unsigned delta = (contrast * 15 + 99) / 100;
                if (delta < MIN_DELTA) {
                    delta = MIN_DELTA;
                }
                result.threshold_q8 = edge.on ? off->mean_q8 + delta : on->mean_q8 - delta;
            } else {
                result.threshold_q8 = (off->max_q8 + on->min_q8) / 2;
            }

            bool crossed = edge.on ? luma_q8 >= result.threshold_q8 : luma_q8 <= result.threshold_q8;
            if (!crossed) {
                state->consecutive = 0;
            } else if (strong) {
                result.status = OPTICAL_HIT;
            } else {
                if (state->consecutive &&
                    (sequence - state->first_crossing.sequence != state->consecutive)) {
                    state->consecutive = 0;
                }
                if (state->consecutive++ == 0) {
                    state->first_crossing = result;
                }
                if (state->consecutive == WEAK_CONFIRM_FRAMES) {
                    result = state->first_crossing;
                    result.status = OPTICAL_WEAK_HIT;
                }
            }
        }
        state->reported = result.status != OPTICAL_NONE;
    }

    if (delay >= PLATEAU_START_US) {
        plateau_t *plateau = &state->plateaus[edge.on];
        if (!state->plateau_started) {
            *plateau = (plateau_t){0};
            state->plateau_started = true;
        }
        add_plateau_sample(plateau, luma_q8);
    }
    return result;
}
