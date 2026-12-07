#include "uvc_probe.h"

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "driver/jpeg_decode.h"
#include "vision.h"

#include "bsp/m5stack_tab5.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "usb/usb_host.h"
#include "usb/uvc_host.h"

static const char *TAG = "uvc_probe";
static QueueHandle_t connections;
static usb_host_client_handle_t observer;
static atomic_uint frames, bytes, jpeg_starts, errors;
static atomic_bool disconnected;
static atomic_bool compare_busy, compare_requested, jpeg_pending;
static uvc_latency_sample_cb_t sample_callback;
static QueueHandle_t jpeg_samples;
static uint8_t *jpeg_input, *jpeg_output;
static size_t input_size, output_size;

typedef struct {
    int64_t received_us;
    unsigned sequence;
    unsigned size;
} jpeg_sample_t;

static bool open_decoder(jpeg_decoder_handle_t *decoder)
{
    const jpeg_decode_memory_alloc_cfg_t in_cfg = {.buffer_direction = JPEG_DEC_ALLOC_INPUT_BUFFER};
    const jpeg_decode_memory_alloc_cfg_t out_cfg = {.buffer_direction = JPEG_DEC_ALLOC_OUTPUT_BUFFER};
    jpeg_input = jpeg_alloc_decoder_mem(640 * 480 * 2, &in_cfg, &input_size);
    jpeg_output = jpeg_alloc_decoder_mem(640 * 480 * 2, &out_cfg, &output_size);
    jpeg_samples = xQueueCreate(1, sizeof(jpeg_sample_t));
    const jpeg_decode_engine_cfg_t cfg = {.timeout_ms = 60};
    return jpeg_input && jpeg_output && jpeg_samples &&
           jpeg_new_decoder_engine(&cfg, decoder) == ESP_OK;
}

static void close_decoder(jpeg_decoder_handle_t decoder)
{
    if (decoder) {
        jpeg_del_decoder_engine(decoder);
    }
    if (jpeg_samples) {
        vQueueDelete(jpeg_samples);
        jpeg_samples = NULL;
    }
    free(jpeg_input);
    free(jpeg_output);
    jpeg_input = NULL;
    jpeg_output = NULL;
    atomic_store(&jpeg_pending, false);
}

static const char *format_name(enum uvc_host_stream_format format)
{
    switch (format) {
    case UVC_VS_FORMAT_MJPEG: return "MJPEG";
    case UVC_VS_FORMAT_YUY2: return "YUY2";
    case UVC_VS_FORMAT_H264: return "H264";
    case UVC_VS_FORMAT_H265: return "H265";
    default: return "UNKNOWN";
    }
}

static void usb_event(const usb_host_client_event_msg_t *event, void *arg)
{
    if (event->event != USB_HOST_CLIENT_EVENT_NEW_DEV) {
        return;
    }
    usb_device_handle_t device;
    const uint8_t address = event->new_dev.address;
    esp_err_t err = usb_host_device_open(observer, address, &device);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "USB address %u disappeared: %s", address, esp_err_to_name(err));
        return;
    }
    const usb_device_desc_t *id;
    usb_device_info_t info;
    if (usb_host_get_device_descriptor(device, &id) == ESP_OK &&
        usb_host_device_info(device, &info) == ESP_OK) {
        const char *speed = info.speed == USB_SPEED_HIGH ? "480 Mbps" :
                            info.speed == USB_SPEED_FULL ? "12 Mbps" : "1.5 Mbps";
        ESP_LOGI(TAG, "USB enumerated: %04X:%04X at address %u, %s",
                 id->idVendor, id->idProduct, address, speed);
    }
    usb_host_device_close(observer, device);
}

static void uvc_event(const uvc_host_driver_event_data_t *event, void *arg)
{
    if (event->type == UVC_HOST_DRIVER_EVENT_DEVICE_CONNECTED) {
        xQueueOverwrite(connections, event);
    }
}

static void stream_event(const uvc_host_stream_event_data_t *event, void *arg)
{
    if (event->type == UVC_HOST_DEVICE_DISCONNECTED) {
        atomic_store(&disconnected, true);
    } else if (event->type == UVC_HOST_TRANSFER_ERROR ||
               event->type == UVC_HOST_FRAME_BUFFER_OVERFLOW ||
               event->type == UVC_HOST_FRAME_BUFFER_UNDERFLOW) {
        atomic_fetch_add(&errors, 1);
    }
}

static bool received_frame(const uvc_host_frame_t *frame, void *arg)
{
    const int64_t received_us = esp_timer_get_time();
    const unsigned seq = atomic_fetch_add(&frames, 1) + 1;
    atomic_fetch_add(&bytes, frame->data_len);
    if (frame->data_len >= 2 && frame->data[0] == 0xff && frame->data[1] == 0xd8) {
        atomic_fetch_add(&jpeg_starts, 1);
    }
    if (jpeg_samples && frame->data_len <= input_size && !atomic_exchange(&jpeg_pending, true)) {
        memcpy(jpeg_input, frame->data, frame->data_len);
        const jpeg_sample_t sample = {received_us, seq, frame->data_len};
        if (xQueueSend(jpeg_samples, &sample, 0) != pdTRUE) {
            atomic_store(&jpeg_pending, false);
        }
    }
    return true; // The driver can reuse the frame immediately.
}

static bool preferred_mode(const uvc_host_frame_info_t *frame)
{
    return frame->h_res == 640 && frame->v_res == 480 &&
           (frame->format == UVC_VS_FORMAT_MJPEG || frame->format == UVC_VS_FORMAT_YUY2);
}

static bool decode_sample(jpeg_decoder_handle_t decoder, jpeg_sample_t sample)
{
    const jpeg_decode_cfg_t cfg = {
        .output_format = JPEG_DECODE_OUT_FORMAT_RGB565,
        .rgb_order = JPEG_DEC_RGB_ELEMENT_ORDER_RGB,
    };
    uint32_t out = 0;
    const int64_t started = esp_timer_get_time();
    const esp_err_t err = jpeg_decoder_process(decoder, &cfg, jpeg_input, sample.size,
                                                jpeg_output, output_size, &out);
    const unsigned decode_us = esp_timer_get_time() - started;
    atomic_store(&jpeg_pending, false);
    if (err != ESP_OK || out < 640 * 480 * 2) {
        return false;
    }
    const image_layout_t layout = {640, 480, 640};
    const unsigned luma = center_luma_q8((const uint16_t *)jpeg_output, &layout);
    sample_callback(sample.sequence, sample.received_us, luma, decode_us);
    return true;
}

static void test_stream(const uvc_host_driver_event_data_t *event, bool compare)
{
    const uint8_t address = event->device_connected.dev_addr;
    const uint8_t index = event->device_connected.uvc_stream_index;
    size_t count = event->device_connected.frame_info_num;
    ESP_LOGI(TAG, "UVC device at address %u, stream %u, %u frame modes", address, index, (unsigned)count);
    if (!count || count > 256) {
        ESP_LOGW(TAG, "No usable UVC descriptor list");
        return;
    }
    uvc_host_frame_info_t *list = calloc(count, sizeof(*list));
    if (!list) {
        ESP_LOGW(TAG, "Unable to allocate UVC descriptor list");
        return;
    }
    esp_err_t err = uvc_host_get_frame_list(address, index, (uvc_host_frame_info_t (*)[])list, &count);
    uvc_host_stream_format_t selected = {0};
    if (err == ESP_OK) {
        for (size_t i = 0; i < count; ++i) {
            const uvc_host_frame_info_t *frame = &list[i];
            const float fps = frame->default_interval ? 10000000.0f / frame->default_interval : 0;
            ESP_LOGI(TAG, "UVC mode: %s %ux%u default %.2f fps",
                     format_name(frame->format), frame->h_res, frame->v_res, fps);
            if (preferred_mode(frame) && selected.format != UVC_VS_FORMAT_MJPEG) {
                selected = (uvc_host_stream_format_t){
                    .format = frame->format, .h_res = frame->h_res, .v_res = frame->v_res, .fps = fps,
                };
            }
        }
    }
    free(list);
    if (err != ESP_OK || !selected.h_res) {
        ESP_LOGW(TAG, "No 640x480 MJPEG/YUY2 probe mode: %s", esp_err_to_name(err));
        return;
    }

    jpeg_decoder_handle_t decoder = NULL;
    if (compare && (selected.format != UVC_VS_FORMAT_MJPEG || !open_decoder(&decoder))) {
        ESP_LOGW(TAG, "UVC comparison needs a usable MJPEG decoder");
        close_decoder(decoder);
        return;
    }

    const uvc_host_stream_config_t config = {
        .event_cb = stream_event,
        .frame_cb = received_frame,
        .usb = {.dev_addr = address, .uvc_stream_index = index},
        .vs_format = selected,
        .advanced = {
            .number_of_frame_buffers = 3,
            .frame_heap_caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT,
            .number_of_urbs = 3,
            .urb_size = 8192,
        },
    };
    uvc_host_stream_hdl_t stream;
    atomic_store(&disconnected, false);
    err = uvc_host_stream_open(&config, pdMS_TO_TICKS(3000), &stream);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "UVC open failed: %s", esp_err_to_name(err));
        close_decoder(decoder);
        return;
    }

    atomic_store(&frames, 0);
    atomic_store(&bytes, 0);
    atomic_store(&jpeg_starts, 0);
    atomic_store(&errors, 0);
    int64_t start = esp_timer_get_time();
    err = uvc_host_stream_start(stream);
    if (err == ESP_OK) {
        uvc_host_stream_format_t format = selected;
        uvc_host_stream_format_get(stream, &format);
        ESP_LOGI(TAG, "UVC stream: %s %ux%u @ %.2f fps",
                 format_name(format.format), format.h_res, format.v_res, format.fps);
        unsigned decoded = 0, decode_errors = 0;
        const int64_t duration_us = compare ? 50000000 : 3000000;
        while (!atomic_load(&disconnected) && esp_timer_get_time() - start < duration_us) {
            if (compare) {
                jpeg_sample_t sample;
                if (xQueueReceive(jpeg_samples, &sample, pdMS_TO_TICKS(50)) == pdTRUE) {
                    if (decode_sample(decoder, sample)) {
                        ++decoded;
                    } else {
                        ++decode_errors;
                    }
                }
                continue;
            }
            vTaskDelay(pdMS_TO_TICKS(50));
        }
        if (!atomic_load(&disconnected)) {
            uvc_host_stream_stop(stream);
        }
        if (compare) {
            ESP_LOGI(TAG, "UVC comparison complete: decoded=%u decode_errors=%u", decoded, decode_errors);
        }
        const double elapsed = (esp_timer_get_time() - start) / 1000000.0;
        unsigned received = atomic_load(&frames);
        ESP_LOGI(TAG, "UVC probe result: frames=%u fps=%.2f bytes=%u jpeg_soi=%u errors=%u disconnected=%u",
                 received, received / elapsed, atomic_load(&bytes), atomic_load(&jpeg_starts),
                 atomic_load(&errors), atomic_load(&disconnected));
    } else {
        ESP_LOGW(TAG, "UVC start failed: %s", esp_err_to_name(err));
    }
    err = uvc_host_stream_close(stream);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "UVC close failed: %s", esp_err_to_name(err));
    }
    close_decoder(decoder);
}

static void probe_task(void *arg)
{
    uvc_host_driver_event_data_t latest = {0};
    bool known = false;
    for (;;) {
        usb_host_client_handle_events(observer, pdMS_TO_TICKS(100));
        bool arrived = xQueueReceive(connections, &latest, 0) == pdTRUE;
        known |= arrived;
        if (!known) {
            continue;
        }
        const bool compare = atomic_exchange(&compare_requested, false);
        if (arrived || compare) {
            test_stream(&latest, compare);
            if (compare) {
                atomic_store(&compare_busy, false);
            }
        }
    }
}

bool uvc_compare_busy(void)
{
    return atomic_load(&compare_busy);
}

bool uvc_compare_start(uvc_latency_sample_cb_t cb)
{
    if (atomic_exchange(&compare_busy, true)) {
        return false;
    }
    sample_callback = cb;
    atomic_store(&compare_requested, true);
    if (!connections) {
        uvc_probe_start();
    }
    if (!connections) {
        atomic_store(&compare_requested, false);
        atomic_store(&compare_busy, false);
        return false;
    }
    return true;
}
void uvc_probe_start(void)
{
    if (connections) {
        usb_host_lib_info_t info;
        if (usb_host_lib_info(&info) == ESP_OK) {
            ESP_LOGI(TAG, "USB host active, %d devices", info.num_devices);
        }
        return;
    }

    // The Tab5 BSP uses OTG high speed for Type-A and enables its VBUS.
    esp_err_t err = bsp_usb_host_start(BSP_USB_HOST_POWER_MODE_USB_DEV, true);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "USB host start failed: %s", esp_err_to_name(err));
        return;
    }
    connections = xQueueCreate(1, sizeof(uvc_host_driver_event_data_t));
    ESP_ERROR_CHECK(connections ? ESP_OK : ESP_ERR_NO_MEM);
    const usb_host_client_config_t client = {
        .max_num_event_msg = 4,
        .async.client_event_callback = usb_event,
    };
    ESP_ERROR_CHECK(usb_host_client_register(&client, &observer));
    const uvc_host_driver_config_t driver = {
        .create_background_task = true,
        .driver_task_priority = 12,
        .driver_task_stack_size = 4096,
        .xCoreID = tskNO_AFFINITY,
        .event_cb = uvc_event,
    };
    ESP_ERROR_CHECK(uvc_host_install(&driver));
    ESP_ERROR_CHECK(xTaskCreatePinnedToCore(probe_task, "uvc_probe", 4096, NULL, 8, NULL, 0) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM);
    ESP_LOGI(TAG, "USB/UVC probe ready");
}
