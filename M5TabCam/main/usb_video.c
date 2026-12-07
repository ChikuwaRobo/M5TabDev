#include "usb_video.h"

#include <stdatomic.h>
#include <stddef.h>

#include "driver/usb_serial_jtag.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"

typedef struct __attribute__((packed)) {
    char magic[4];
    uint16_t version;
    uint16_t width;
    uint16_t height;
    uint16_t step;
    uint32_t sequence;
    uint64_t ready_us;
    uint32_t payload_bytes;
} video_header_t;

_Static_assert(sizeof(video_header_t) == 28, "USB video header size");

static atomic_uint active_step;
static atomic_bool pending;
static video_header_t header;
static uint16_t *payload;

void usb_video_init(const image_layout_t *image)
{
    size_t pixels = (image->width / STREAM_DETAIL_STEP) * (image->height / STREAM_DETAIL_STEP);
    payload = heap_caps_malloc(pixels * sizeof(*payload), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    ESP_ERROR_CHECK(payload ? ESP_OK : ESP_ERR_NO_MEM);
}

void usb_video_set_step(unsigned step)
{
    atomic_store(&active_step, step);
    // The serial task owns release of the last published frame.
    atomic_store(&pending, false);
}

unsigned usb_video_step(void)
{
    return atomic_load(&active_step);
}

void usb_video_offer(const uint16_t *pixels, const image_layout_t *image,
                     unsigned step, uint32_t sequence, int64_t ready_us)
{
    if (atomic_load(&pending)) {
        return;
    }

    unsigned width = image->width / step;
    unsigned height = image->height / step;
    for (unsigned y = 0; y < height; ++y) {
        const uint16_t *line = pixels + (y * step + step / 2) * image->pitch;
        uint16_t *row = payload + y * width;
        for (unsigned x = 0; x < width; ++x) {
            row[x] = line[x * step + step / 2];
        }
    }

    header = (video_header_t) {
        .magic = {'T', '5', 'F', '1'},
        .version = 1,
        .width = width,
        .height = height,
        .step = step,
        .sequence = sequence,
        .ready_us = ready_us,
        .payload_bytes = width * height * sizeof(*payload),
    };
    atomic_store(&pending, true);
}

static bool write_usb(const void *data, size_t length)
{
    return usb_serial_jtag_write_bytes(data, length, pdMS_TO_TICKS(100)) == length;
}

bool usb_video_send(void)
{
    if (!atomic_load(&pending)) {
        return true;
    }
    if (header.step != usb_video_step()) {
        atomic_store(&pending, false);
        return true;
    }

    bool sent = write_usb(&header, sizeof(header));
    const uint8_t *next = (const uint8_t *)payload;
    for (size_t remaining = header.payload_bytes; sent && remaining;) {
        // Keep each write within the driver's TX ring-buffer item size.
        size_t block = remaining > 2048 ? 2048 : remaining;
        sent = write_usb(next, block);
        next += block;
        remaining -= block;
    }
    if (sent) {
        sent = write_usb("T5EN", 4);
    }
    atomic_store(&pending, false);
    return sent;
}
