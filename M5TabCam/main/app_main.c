#include <inttypes.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>

#include "board.h"
#include "driver/usb_serial_jtag.h"
#include "esp_ota_ops.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "hal/usb_serial_jtag_ll.h"
#include "latency.h"
#include "usb_video.h"
#include "uvc_probe.h"
#include "vision.h"

typedef struct {
    uint32_t sequence;
    int64_t ready_us;
    unsigned detect_us;
    unsigned luma_q8;
    ball_t ball;
    light_edge_t edge;
    optical_result_t optical;
    bool valid;
} frame_report_t;

typedef struct {
    unsigned count;
    unsigned low_contrast;
    unsigned timeout;
    unsigned delay[LATENCY_TRIALS_PER_DIRECTION];
} trials_t;

static portMUX_TYPE edge_lock = portMUX_INITIALIZER_UNLOCKED;
static light_edge_t current_edge;
static TaskHandle_t light_task;
static QueueHandle_t reports;
static atomic_bool light_busy;
static atomic_bool camera_ready;

static void output(const char *format, ...)
{
    char line[224];
    va_list args;
    va_start(args, format);
    int length = vsnprintf(line, sizeof(line), format, args);
    va_end(args);
    if (length > 0 && (size_t)length < sizeof(line)) {
        usb_serial_jtag_write_bytes(line, length, 0);
    }
}

static void report_uvc_sample(unsigned seq, int64_t received_us, unsigned luma, unsigned decode_us)
{
    output("PAIR_UVC,%u,%" PRId64 ",%u,%u\r\n", seq, received_us, luma, decode_us);
}

static void publish_edge(unsigned run, unsigned index, bool on)
{
    portENTER_CRITICAL(&edge_lock);
    int64_t at = esp_timer_get_time();
    display_light(on);
    current_edge = (light_edge_t){run, index, at, on};
    portEXIT_CRITICAL(&edge_lock);
    if (uvc_compare_busy()) {
        output("PAIR_EDGE,%u,%u,%u,%" PRId64 "\r\n", run, index, on, at);
    }
}

static void run_light(void *arg)
{
    unsigned run = 0;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        ++run;
        // Start with an off plateau, then an on plateau to estimate contrast.
        for (unsigned i = 0; i <= LATENCY_LAST_EDGE; ++i) {
            publish_edge(run, i, (i % 2) != 0);
            vTaskDelay(pdMS_TO_TICKS(720 + esp_random() % 401));
        }
        publish_edge(run, LATENCY_LAST_EDGE + 1, false);
        atomic_store(&light_busy, false);
    }
}

static void capture(void *arg)
{
    const image_layout_t *image = arg;
    optical_state_t optical = {0};

    const esp_partition_t *running = esp_ota_get_running_partition();
    esp_ota_img_states_t ota_state;
    bool pending_ota = esp_ota_get_state_partition(running, &ota_state) == ESP_OK &&
                       ota_state == ESP_OTA_IMG_PENDING_VERIFY;
    uint32_t sequence = 0;
    for (;;) {
        const uint16_t *pixels;
        int64_t ready_us;
        if (!camera_next(&pixels, &ready_us)) {
            frame_report_t error = {.ready_us = esp_timer_get_time()};
            xQueueSend(reports, &error, 0);
            vTaskDelay(1);
            continue;
        }

        ++sequence;
        unsigned step = usb_video_step();
        if (step) {
            usb_video_offer(pixels, image, step, sequence, ready_us);
            camera_release();
            continue;
        }

        portENTER_CRITICAL(&edge_lock);
        light_edge_t edge = current_edge;
        portEXIT_CRITICAL(&edge_lock);
        unsigned luma_q8 = 0;
        optical_result_t measurement = {0};
        if (edge.run && edge.index <= LATENCY_LAST_EDGE) {
            luma_q8 = center_luma_q8(pixels, image);
        }

        int64_t detect_start = esp_timer_get_time();
        ball_t ball = find_orange_ball(pixels, image);
        int64_t result_us = esp_timer_get_time();
        unsigned detect_us = result_us - detect_start;
        camera_release();
        if (edge.run && edge.index <= LATENCY_LAST_EDGE) {
            measurement = optical_sample(&optical, edge, luma_q8, sequence, ready_us, result_us);
        }
        frame_report_t report = {
            .sequence = sequence, .ready_us = ready_us,
            .detect_us = detect_us,
            .luma_q8 = luma_q8, .ball = ball, .edge = edge, .optical = measurement, .valid = true,
        };
        xQueueSend(reports, &report, 0);
        if (sequence == 1) {
            if (pending_ota) {
                ESP_ERROR_CHECK(esp_ota_mark_app_valid_cancel_rollback());
            }
            atomic_store(&camera_ready, true);
        }
    }
}

static int compare_unsigned(const void *a, const void *b)
{
    unsigned first = *(const unsigned *)a;
    unsigned second = *(const unsigned *)b;
    return (first > second) - (first < second);
}

static void print_summary(unsigned run, bool on, trials_t *trials)
{
    unsigned n = trials->count;
    unsigned missing = LATENCY_TRIALS_PER_DIRECTION - n - trials->low_contrast - trials->timeout;
    qsort(trials->delay, n, sizeof(trials->delay[0]), compare_unsigned);
    output("SUMMARY,%u,%s,%u,%u,%u,%u,%u,%u,%u,%u\r\n", run, on ? "ON" : "OFF",
           n, trials->low_contrast, trials->timeout, missing,
           n ? trials->delay[0] : 0,
           n ? (trials->delay[(n - 1) / 2] + trials->delay[n / 2]) / 2 : 0,
           n ? trials->delay[(95 * n + 99) / 100 - 1] : 0,
           n ? trials->delay[n - 1] : 0);
}

static void print_report(const frame_report_t *frame)
{
    static unsigned run;
    static unsigned last_finished_run;
    static trials_t results[2];

    if (!frame->valid) {
        output("CAMERA_ERROR,%" PRId64 "\r\n", frame->ready_us);
        return;
    }

    light_edge_t edge = frame->edge;
    if (edge.run != run) {
        run = edge.run;
        results[0] = (trials_t){0};
        results[1] = (trials_t){0};
        output("RUN,%u\r\n", run);
    }

    optical_result_t optical = frame->optical;
    if (optical.status != OPTICAL_NONE) {
        trials_t *trials = &results[edge.on];
        const char *status = "ok";
        if (optical.status == OPTICAL_HIT || optical.status == OPTICAL_WEAK_HIT) {
            trials->delay[trials->count++] = optical.ready_delay_us;
            if (optical.status == OPTICAL_WEAK_HIT) status = "weak_ok";
        } else if (optical.status == OPTICAL_TIMEOUT) {
            ++trials->timeout;
            status = "timeout";
        } else {
            ++trials->low_contrast;
            status = "low_contrast";
        }

        output("EDGE,%u,%u,%s,%s,%" PRId64 ",%" PRId64 ",%u,%u,%u,%" PRId64 "\r\n", run, edge.index,
               edge.on ? "ON" : "OFF", status, edge.switched_us, optical.ready_delay_us,
               optical.threshold_q8, optical.luma_q8, optical.sequence, optical.result_delay_us);
    }

    if (edge.index > LATENCY_LAST_EDGE && last_finished_run != run) {
        last_finished_run = run;
        print_summary(run, false, &results[0]);
        print_summary(run, true, &results[1]);
        output("DONE,%u\r\n", run);
    }

    const ball_t *ball = &frame->ball;
    output("FRAME,%u,%" PRId64 ",%u,%u,%u,%u,%u,%u,%u\r\n",
           frame->sequence, frame->ready_us, frame->detect_us, ball->area, ball->x, ball->y,
           ball->width, ball->height, frame->luma_q8);
}

void app_main(void)
{
    // Reclaim the Tab5 USB-C PHY when the previous app used USB-OTG.
    usb_serial_jtag_ll_phy_select(0);
    usb_serial_jtag_driver_config_t serial = {.tx_buffer_size = 4096, .rx_buffer_size = 256};
    ESP_ERROR_CHECK(usb_serial_jtag_driver_install(&serial));
    display_start_white();

    // DSI and CSI share the DW-GDMA interrupt and must register it on the same core.
    static image_layout_t image;
    camera_start(&image);
    usb_video_init(&image);
    printf("CAMERA,%ux%u,RGB565,step=%d\n", image.width, image.height, SAMPLE_STEP);
    reports = xQueueCreate(16, sizeof(frame_report_t));
    ESP_ERROR_CHECK(reports ? ESP_OK : ESP_ERR_NO_MEM);
    ESP_ERROR_CHECK(xTaskCreatePinnedToCore(run_light, "backlight", 3072, NULL, 8, &light_task, 0)
                    == pdPASS ? ESP_OK : ESP_ERR_NO_MEM);
    ESP_ERROR_CHECK(xTaskCreatePinnedToCore(capture, "capture", 6144, &image, 10, NULL, 1)
                    == pdPASS ? ESP_OK : ESP_ERR_NO_MEM);

    unsigned gain_index = 64;  // 4x in the SC202CS gain table.
    for (;;) {
        char key;
        if (usb_video_step()) {
            bool stop = false;
            if (usb_serial_jtag_read_bytes(&key, 1, 0) == 1) {
                stop = key == 'x';
                if (key == 'l' && !atomic_exchange(&light_busy, true)) {
                    xTaskNotifyGive(light_task);
                }
            }
            if (stop || !usb_video_send()) {
                usb_video_set_step(0);
                camera_set_gain(0);
            }
            vTaskDelay(1);
            continue;
        }

        frame_report_t report;
        if (xQueueReceive(reports, &report, pdMS_TO_TICKS(10)) == pdTRUE) {
            print_report(&report);
        }
        if (usb_serial_jtag_read_bytes(&key, 1, 0) != 1) {
            continue;
        }
        if (key == 'l') {
            if (!atomic_load(&camera_ready)) {
                output("BUSY,camera\r\n");
            } else if (atomic_exchange(&light_busy, true)) {
                output("BUSY,latency\r\n");
            } else {
                xTaskNotifyGive(light_task);
            }
        } else if (key == 's' || key == 'S') {
            if (!atomic_load(&camera_ready) || atomic_load(&light_busy) || uvc_compare_busy()) {
                output("BUSY,video\r\n");
            } else {
                camera_set_gain(gain_index);
                usb_video_set_step(key == 's' ? STREAM_FAST_STEP : STREAM_DETAIL_STEP);
            }
        } else if (key == '1' || key == '2' || key == '4' || key == '8') {
            gain_index = key == '1' ? 0 : key == '2' ? 32 : key == '4' ? 64 : 96;
        } else if (key == 'u') {
            uvc_probe_start();
        } else if (key == 'v') {
            if (atomic_load(&light_busy) || !atomic_load(&camera_ready) ||
                !uvc_compare_start(report_uvc_sample)) {
                output("BUSY,comparison\r\n");
            }
        } else if (key == 'r') {
            if (atomic_load(&light_busy)) {
                output("BUSY,latency\r\n");
                continue;
            }
            output("ROLLBACK,rebooting if previous image is bootable\r\n");
            esp_err_t error = esp_ota_mark_app_invalid_rollback_and_reboot();
            output("ROLLBACK,%s\r\n", esp_err_to_name(error));
        } else if (key == '?') {
            output("COMMANDS,l=latency test,s=160x90,S=320x180,x=stop,1/2/4/8=video gain,u=UVC probe,v=UVC comparison,r=OTA rollback\r\n");
        }
    }
}
