#include "touch_trace.h"

#include <string.h>
#include <stdatomic.h>

#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"

#define TRACE_CAPACITY 512U

typedef struct {
    uint32_t sequence;
    uint32_t time_ms;
    uint8_t count;
    gesture_point_t points[2];
    int16_t dx;
    int16_t dy;
    uint8_t event_count;
    uint8_t buttons;
    uint8_t backend;
    uint8_t raw_ids;
} trace_entry_t;

static portMUX_TYPE trace_lock = portMUX_INITIALIZER_UNLOCKED;
static trace_entry_t entries[TRACE_CAPACITY];
static uint32_t latest_sequence;
static atomic_bool raw_enabled;
static uint8_t current_raw_ids = 0xff;

void touch_trace_enable_raw(bool enabled) { atomic_store(&raw_enabled, enabled); }
bool touch_trace_raw_enabled(void) { return atomic_load(&raw_enabled); }
void touch_trace_set_raw_ids(uint8_t first, uint8_t second)
{
    current_raw_ids = first == 0xff || second == 0xff ? 0xff :
                      (uint8_t)((first & 15U) | ((second & 15U) << 4));
}

static void put16(uint8_t *p, uint16_t n)
{
    p[0] = (uint8_t)n;
    p[1] = (uint8_t)(n >> 8);
}

static void put32(uint8_t *p, uint32_t n)
{
    put16(p, (uint16_t)n);
    put16(p + 2, (uint16_t)(n >> 16));
}

void touch_trace_record(const gesture_sample_t *sample, const gesture_event_t *events,
                        unsigned event_count, bool fast_backend)
{
    if (!sample) return;
    trace_entry_t next = {
        .time_ms = sample->time_ms,
        .count = sample->count,
        .event_count = (uint8_t)event_count,
        .backend = fast_backend ? 1 : 0,
        .raw_ids = current_raw_ids,
    };
    for (unsigned i = 0; i < sample->count && i < 2; ++i) next.points[i] = sample->points[i];
    if (event_count && events) {
        next.dx = events[0].dx;
        next.dy = events[0].dy;
        next.buttons = events[0].buttons;
    }
    portENTER_CRITICAL(&trace_lock);
    next.sequence = ++latest_sequence;
    entries[(next.sequence - 1) % TRACE_CAPACITY] = next;
    portEXIT_CRITICAL(&trace_lock);
    current_raw_ids = 0xff;
}

bool touch_trace_read(uint32_t cursor, uint8_t reply[27])
{
    if (!reply) return false;
    trace_entry_t entry = {0};
    portENTER_CRITICAL(&trace_lock);
    uint32_t latest = latest_sequence;
    if (latest) {
        uint32_t oldest = latest > TRACE_CAPACITY ? latest - TRACE_CAPACITY + 1 : 1;
        uint32_t wanted = cursor == UINT32_MAX ? latest :
                          (cursor < oldest ? oldest : cursor);
        if (wanted <= latest) entry = entries[(wanted - 1) % TRACE_CAPACITY];
    }
    portEXIT_CRITICAL(&trace_lock);
    if (!entry.sequence) return false;
    memset(reply, 0, 27);
    put32(reply, entry.sequence);
    put32(reply + 4, entry.time_ms);
    reply[8] = entry.count;
    for (unsigned i = 0; i < 2; ++i) {
        uint8_t *point = reply + 9 + i * 5;
        point[0] = entry.points[i].id;
        put16(point + 1, (uint16_t)entry.points[i].x);
        put16(point + 3, (uint16_t)entry.points[i].y);
    }
    put16(reply + 19, (uint16_t)entry.dx);
    put16(reply + 21, (uint16_t)entry.dy);
    reply[23] = entry.event_count;
    reply[24] = entry.buttons;
    reply[25] = entry.backend;
    reply[26] = entry.raw_ids;
    return true;
}
