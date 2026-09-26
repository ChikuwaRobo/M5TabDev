#include "usb_bulk.h"

#include <stdatomic.h>
#include <stdint.h>
#include <string.h>

#include "class/vendor/vendor_device.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "psa/crypto.h"
#include "st712x_fast.h"
#include "touch_trace.h"
#include "usb_composite.h"

#define BULK_HEADER_BYTES 12U
#define BULK_MAX_PAYLOAD 1024U
#define BULK_VERSION 1U
#define BULK_MAGIC_0 'T'
#define BULK_MAGIC_1 'P'
#define BULK_MAGIC_2 'A'
#define BULK_MAGIC_3 'D'
#define BULK_CMD_INFO 0x01U
#define BULK_CMD_STATS 0x02U
#define BULK_CMD_SET_MODE 0x03U
#define BULK_CMD_TRACE 0x04U
#define BULK_CMD_TRACE_RAW 0x05U
#define BULK_CMD_TOUCH_RAW 0x06U
#define BULK_CMD_MATRIX_CONTROL 0x07U
#define BULK_CMD_MATRIX_INFO 0x08U
#define BULK_CMD_MATRIX_PACKET 0x09U
#define BULK_CMD_MATRIX_PROFILE 0x0aU
#define BULK_CMD_OTA_BEGIN 0x10U
#define BULK_CMD_OTA_DATA 0x11U
#define BULK_CMD_OTA_END 0x12U
#define BULK_CMD_REBOOT 0x13U
#define BULK_CMD_OTA_ABORT 0x14U
#define BULK_OK 0U
#define BULK_BAD_REQUEST 1U
#define BULK_BUSY 2U
#define BULK_IO_ERROR 3U
#define BULK_HASH_ERROR 4U
#define BULK_BAD_OFFSET 5U
#define BULK_NO_UPDATE 6U
#define BULK_UNSUPPORTED 7U
#define BULK_MAX_REPLY 160U

static atomic_bool update_active;
static bool update_ready;
static esp_ota_handle_t update_handle;
static const esp_partition_t *update_partition;
static psa_hash_operation_t update_hash = PSA_HASH_OPERATION_INIT;
static uint8_t expected_sha256[32];
static uint32_t expected_size;
static uint32_t received_size;
static uint8_t request[BULK_HEADER_BYTES + BULK_MAX_PAYLOAD];
static size_t request_used;
static bool diagnostics_ready;
static uint8_t ota_stage;
static atomic_uchar controller_kind;

void tabpad_bulk_set_controller(uint8_t kind) { atomic_store(&controller_kind, kind); }

esp_err_t tabpad_bulk_init_diagnostics(void)
{
    esp_err_t err = nvs_flash_init();
    if (err != ESP_OK) return err;
    diagnostics_ready = true;
    nvs_handle_t handle;
    err = nvs_open("tabpad_diag", NVS_READONLY, &handle);
    if (err == ESP_ERR_NVS_NOT_FOUND) return ESP_OK;
    if (err != ESP_OK) return err;
    err = nvs_get_u8(handle, "ota_stage", &ota_stage);
    nvs_close(handle);
    return err == ESP_ERR_NVS_NOT_FOUND ? ESP_OK : err;
}

void tabpad_bulk_ota_stage(uint8_t stage)
{
    if (!diagnostics_ready) return;
    nvs_handle_t handle;
    if (nvs_open("tabpad_diag", NVS_READWRITE, &handle) != ESP_OK) return;
    if (nvs_set_u8(handle, "ota_stage", stage) == ESP_OK && nvs_commit(handle) == ESP_OK) {
        ota_stage = stage;
    }
    nvs_close(handle);
}

static uint16_t get16(const uint8_t *p) { return (uint16_t)p[0] | ((uint16_t)p[1] << 8); }
static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static void put16(uint8_t *p, uint16_t value) { p[0] = (uint8_t)value; p[1] = (uint8_t)(value >> 8); }
static void put32(uint8_t *p, uint32_t value)
{
    for (unsigned i = 0; i < 4; ++i) p[i] = (uint8_t)(value >> (8U * i));
}
static void put64(uint8_t *p, uint64_t value)
{
    put32(p, (uint32_t)value);
    put32(p + 4, (uint32_t)(value >> 32));
}

bool tabpad_bulk_update_active(void) { return atomic_load(&update_active); }

static void abort_update(void)
{
    if (atomic_load(&update_active)) {
        esp_ota_abort(update_handle);
        psa_hash_abort(&update_hash);
    }
    update_handle = 0;
    update_partition = NULL;
    update_ready = false;
    atomic_store(&update_active, false);
}

static uint8_t begin_update(const uint8_t *data, uint16_t size)
{
    if (size != 36) return BULK_BAD_REQUEST;
    if (atomic_load(&update_active)) return BULK_BUSY;
    update_partition = esp_ota_get_next_update_partition(NULL);
    expected_size = get32(data);
    if (!update_partition || expected_size == 0 || expected_size > update_partition->size) {
        return BULK_BAD_REQUEST;
    }
    memcpy(expected_sha256, data + 4, 32);
    if (psa_crypto_init() != PSA_SUCCESS ||
        psa_hash_setup(&update_hash, PSA_ALG_SHA_256) != PSA_SUCCESS) {
        return BULK_IO_ERROR;
    }
    received_size = 0;
    tabpad_bulk_ota_stage(0);
    update_ready = false;
    atomic_store(&update_active, true);
    /* Let the HID task report all buttons/contacts up before flash erase. */
    vTaskDelay(pdMS_TO_TICKS(10));
    esp_err_t err = esp_ota_begin(update_partition, expected_size, &update_handle);
    if (err != ESP_OK) {
        psa_hash_abort(&update_hash);
        update_handle = 0;
        atomic_store(&update_active, false);
        return BULK_IO_ERROR;
    }
    return BULK_OK;
}

static uint8_t write_update(const uint8_t *data, uint16_t size)
{
    if (!atomic_load(&update_active)) return BULK_NO_UPDATE;
    if (size < 5 || get32(data) != received_size) return BULK_BAD_OFFSET;
    uint32_t chunk_size = size - 4U;
    if (chunk_size > expected_size - received_size) return BULK_BAD_REQUEST;
    if (esp_ota_write(update_handle, data + 4, chunk_size) != ESP_OK ||
        psa_hash_update(&update_hash, data + 4, chunk_size) != PSA_SUCCESS) {
        abort_update();
        return BULK_IO_ERROR;
    }
    received_size += chunk_size;
    return BULK_OK;
}

static uint8_t finish_update(void)
{
    if (!atomic_load(&update_active)) return BULK_NO_UPDATE;
    if (received_size != expected_size) return BULK_BAD_OFFSET;
    uint8_t digest[32];
    size_t digest_size = 0;
    if (psa_hash_finish(&update_hash, digest, sizeof(digest), &digest_size) != PSA_SUCCESS ||
        digest_size != sizeof(digest) || memcmp(digest, expected_sha256, sizeof(digest)) != 0) {
        abort_update();
        return BULK_HASH_ERROR;
    }
    esp_err_t err = esp_ota_end(update_handle);
    update_handle = 0;
    atomic_store(&update_active, false);
    if (err != ESP_OK || esp_ota_set_boot_partition(update_partition) != ESP_OK) {
        return BULK_IO_ERROR;
    }
    update_ready = true;
    return BULK_OK;
}

static void send_reply(uint8_t command, uint32_t sequence, uint8_t status,
                       const uint8_t *data, uint16_t size)
{
    uint8_t reply[BULK_HEADER_BYTES + 1U + BULK_MAX_REPLY];
    if (size > BULK_MAX_REPLY) return;
    reply[0] = BULK_MAGIC_0; reply[1] = BULK_MAGIC_1;
    reply[2] = BULK_MAGIC_2; reply[3] = BULK_MAGIC_3;
    reply[4] = BULK_VERSION;
    reply[5] = command | 0x80U;
    put16(reply + 6, size + 1U);
    put32(reply + 8, sequence);
    reply[12] = status;
    if (size) memcpy(reply + 13, data, size);
    size_t total = BULK_HEADER_BYTES + 1U + size;
    size_t written = 0;
    while (tud_vendor_mounted() && written < total) {
        written += tud_vendor_write(reply + written, total - written);
        tud_vendor_write_flush();
        if (written < total) vTaskDelay(pdMS_TO_TICKS(2));
    }
}

static void handle_request(const uint8_t *frame, uint16_t length)
{
    uint8_t command = frame[5];
    uint32_t sequence = get32(frame + 8);
    const uint8_t *data = frame + BULK_HEADER_BYTES;
    uint8_t reply[BULK_MAX_REPLY] = {0};
    uint16_t reply_size = 0;
    uint8_t status = BULK_OK;
    bool reboot = false;
    switch (command) {
    case BULK_CMD_INFO: {
        if (length != 0) { status = BULK_BAD_REQUEST; break; }
        const esp_partition_t *running = esp_ota_get_running_partition();
        reply[0] = BULK_VERSION;
        reply[1] = tabpad_input_mode();
        reply[2] = atomic_load(&update_active) ? 1 : 0;
        reply[3] = update_ready ? 1 : 0;
        reply[4] = running ? running->subtype : 0xff;
        put32(reply + 5, running ? running->size : 0);
        const esp_partition_t *boot = esp_ota_get_boot_partition();
        const esp_partition_t *ota0 = esp_partition_find_first(
            ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0, NULL);
        const esp_partition_t *ota1 = esp_partition_find_first(
            ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_1, NULL);
        esp_ota_img_states_t state;
        reply[9] = boot ? boot->subtype : 0xff;
        reply[10] = ota0 && esp_ota_get_state_partition(ota0, &state) == ESP_OK ? state : 0xff;
        reply[11] = ota1 && esp_ota_get_state_partition(ota1, &state) == ESP_OK ? state : 0xff;
        reply[12] = esp_reset_reason();
        tabpad_hid_debug_t hid_debug;
        tabpad_get_hid_debug(&hid_debug);
        put32(reply + 13, hid_debug.set_count);
        put32(reply + 17, hid_debug.reset_count);
        reply[21] = hid_debug.last_report_id;
        reply[22] = hid_debug.last_report_type;
        reply[23] = hid_debug.last_value;
        put32(reply + 24, hid_debug.get_count);
        reply[28] = hid_debug.last_get_report_id;
        reply[29] = ota_stage;
        reply[30] = atomic_load(&controller_kind);
        reply_size = 31;
        break;
    }
    case BULK_CMD_STATS: {
        if (length != 0) { status = BULK_BAD_REQUEST; break; }
        st712x_fast_stats_t stats = {0};
        st712x_fast_get_stats(&stats);
        put32(reply, (uint32_t)(esp_timer_get_time() / 1000));
        put32(reply + 4, stats.i2c_hz);
        put32(reply + 8, stats.reads);
        put32(reply + 12, stats.frames);
        put32(reply + 16, stats.errors);
        put32(reply + 20, stats.last_read_us);
        put32(reply + 24, stats.max_read_us);
        put32(reply + 28, stats.sensor_scan_hz);
        put32(reply + 32, stats.sensor_counter);
        reply[36] = stats.device_status;
        reply[37] = stats.device_control;
        reply[38] = stats.misc_info;
        reply[39] = stats.misc_control;
        reply[40] = stats.diagnostic_valid;
        reply_size = 41;
        break;
    }
    case BULK_CMD_SET_MODE:
        if (length != 1 || (data[0] != USB_INPUT_MODE_MOUSE &&
                            data[0] != USB_INPUT_MODE_TOUCHPAD)) {
            status = BULK_BAD_REQUEST;
        } else {
            tabpad_debug_set_input_mode(data[0]);
        }
        break;
    case BULK_CMD_TRACE:
        if (length != 4) status = BULK_BAD_REQUEST;
        else if (touch_trace_read(get32(data), reply)) reply_size = 27;
        else status = BULK_NO_UPDATE;
        break;
    case BULK_CMD_TRACE_RAW:
        if (length != 1 || data[0] > 1) status = BULK_BAD_REQUEST;
        else touch_trace_enable_raw(data[0] != 0);
        break;
    case BULK_CMD_TOUCH_RAW: {
        if (length != 4) { status = BULK_BAD_REQUEST; break; }
        if (atomic_load(&controller_kind) != 2) { status = BULK_UNSUPPORTED; break; }
        st712x_raw_frame_t raw;
        if (!st712x_fast_get_raw(get32(data), &raw)) {
            status = BULK_NO_UPDATE;
            break;
        }
        put32(reply, raw.sequence);
        put64(reply + 4, raw.timestamp_us);
        put32(reply + 12, raw.read_us);
        reply[16] = raw.result;
        reply[17] = raw.firmware;
        reply[18] = raw.slots;
        reply[19] = raw.length;
        put16(reply + 20, raw.max_x);
        put16(reply + 22, raw.max_y);
        memcpy(reply + 24, raw.data, raw.length);
        reply_size = 24U + raw.length;
        break;
    }
    case BULK_CMD_MATRIX_CONTROL:
        if (length != 1 || data[0] > 1) status = BULK_BAD_REQUEST;
        else if (atomic_load(&controller_kind) != 2) status = BULK_UNSUPPORTED;
        else st712x_fast_set_matrix(data[0] != 0);
        break;
    case BULK_CMD_MATRIX_INFO: {
        if (length != 0) { status = BULK_BAD_REQUEST; break; }
        if (atomic_load(&controller_kind) != 2) { status = BULK_UNSUPPORTED; break; }
        st712x_matrix_info_t info;
        st712x_fast_get_matrix_info(&info);
        reply[0] = info.state;
        reply[1] = info.packet_count;
        put16(reply + 2, info.base_address);
        put32(reply + 4, info.sequence);
        put64(reply + 8, info.timestamp_us);
        put32(reply + 16, info.read_us);
        put32(reply + 20, info.errors);
        reply[24] = info.proximity_supported;
        reply_size = 25;
        break;
    }
    case BULK_CMD_MATRIX_PACKET:
        if (length != 5) status = BULK_BAD_REQUEST;
        else if (atomic_load(&controller_kind) != 2) status = BULK_UNSUPPORTED;
        else if (st712x_fast_get_matrix_packet(get32(data), data[4], reply))
            reply_size = ST712X_MATRIX_PACKET_BYTES;
        else status = BULK_NO_UPDATE;
        break;
    case BULK_CMD_MATRIX_PROFILE:
        if (length != 4) status = BULK_BAD_REQUEST;
        else if (atomic_load(&controller_kind) != 2) status = BULK_UNSUPPORTED;
        else if (st712x_fast_get_profile(get32(data), reply))
            reply_size = ST712X_PROFILE_BYTES;
        else status = BULK_NO_UPDATE;
        break;
    case BULK_CMD_OTA_BEGIN: status = begin_update(data, length); break;
    case BULK_CMD_OTA_DATA: status = write_update(data, length); break;
    case BULK_CMD_OTA_END:
        status = length == 0 ? finish_update() : BULK_BAD_REQUEST;
        break;
    case BULK_CMD_OTA_ABORT:
        if (length != 0) status = BULK_BAD_REQUEST;
        else abort_update();
        break;
    case BULK_CMD_REBOOT:
        if (length != 0 || atomic_load(&update_active)) status = BULK_BUSY;
        else reboot = true;
        break;
    default: status = BULK_BAD_REQUEST; break;
    }
    send_reply(command, sequence, status, reply, reply_size);
    if (reboot && status == BULK_OK) {
        vTaskDelay(pdMS_TO_TICKS(100));
        esp_restart();
    }
}

static void bulk_task(void *arg)
{
    (void)arg;
    uint8_t incoming[64];
    for (;;) {
        if (!tud_vendor_mounted()) {
            if (atomic_load(&update_active)) abort_update();
            request_used = 0;
        }
        uint32_t count = tud_vendor_available();
        if (count > sizeof(incoming)) count = sizeof(incoming);
        count = count ? tud_vendor_read(incoming, count) : 0;
        for (uint32_t i = 0; i < count; ++i) {
            if (request_used == sizeof(request)) request_used = 0;
            request[request_used++] = incoming[i];
            if (request_used == BULK_HEADER_BYTES) {
                if (request[0] != BULK_MAGIC_0 || request[1] != BULK_MAGIC_1 ||
                    request[2] != BULK_MAGIC_2 || request[3] != BULK_MAGIC_3 ||
                    request[4] != BULK_VERSION || get16(request + 6) > BULK_MAX_PAYLOAD) {
                    request_used = 0;
                    continue;
                }
            }
            if (request_used >= BULK_HEADER_BYTES) {
                uint16_t length = get16(request + 6);
                if (request_used == BULK_HEADER_BYTES + length) {
                    handle_request(request, length);
                    request_used = 0;
                }
            }
        }
        vTaskDelay(pdMS_TO_TICKS(2));
    }
}

esp_err_t tabpad_bulk_start(void)
{
    return xTaskCreate(bulk_task, "usb_bulk", 8192, NULL, 4, NULL) == pdPASS ?
           ESP_OK : ESP_ERR_NO_MEM;
}
