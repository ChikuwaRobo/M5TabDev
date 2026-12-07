#include "usb_composite.h"

#include <stdatomic.h>
#include <string.h>

#include "class/hid/hid_device.h"

#define USB_HID_IN 0x81
#define USB_VENDOR_OUT 0x02
#define USB_VENDOR_IN 0x83
#define USB_FS_PACKET_SIZE 64
#define WINUSB_VENDOR_REQUEST 0x20
#define MS_OS_20_DESC_LEN 0xB2

/* Five parallel contacts, each: confidence/tip/4-bit ID, X, Y. X/Y physical
   extents approximate the 5-inch 16:9 active display (0.01 inch units).
   Actual touch area dimensions and input resolution still require measurement. */
#define PTP_FINGER_DESCRIPTOR \
    0x05, 0x0d, 0x09, 0x22, 0xa1, 0x02, \
    0x15, 0x00, 0x25, 0x01, \
    0x09, 0x47, 0x09, 0x42, 0x75, 0x01, 0x95, 0x02, 0x81, 0x02, \
    0x09, 0x51, 0x25, 0x0f, 0x75, 0x04, 0x95, 0x01, 0x81, 0x02, \
    0x75, 0x02, 0x95, 0x01, 0x81, 0x03, \
    0x05, 0x01, 0x55, 0x0e, 0x65, 0x13, \
    0x35, 0x00, 0x75, 0x10, 0x95, 0x01, \
    0x09, 0x30, 0x26, 0xff, 0x0f, 0x46, 0xb4, 0x01, 0x81, 0x02, \
    0x09, 0x31, 0x26, 0xff, 0x08, 0x46, 0xf5, 0x00, 0x81, 0x02, \
    0xc0

static const uint8_t report_descriptor[] = {
    0x05, 0x0d, 0x09, 0x05, 0xa1, 0x01, /* Digitizer / Touch Pad */
    0x85, USB_REPORT_ID_TOUCHPAD,
    PTP_FINGER_DESCRIPTOR, PTP_FINGER_DESCRIPTOR, PTP_FINGER_DESCRIPTOR,
    PTP_FINGER_DESCRIPTOR, PTP_FINGER_DESCRIPTOR,
    0x55, 0x0c, 0x66, 0x01, 0x10, /* Scan Time: seconds * 10^-4 */
    0x15, 0x00, 0x27, 0xff, 0xff, 0x00, 0x00,
    0x35, 0x00, 0x47, 0xff, 0xff, 0x00, 0x00,
    0x75, 0x10, 0x95, 0x01, 0x05, 0x0d, 0x09, 0x56, 0x81, 0x02,
    0x15, 0x00, 0x25, 0x7f, 0x75, 0x08, 0x95, 0x01,
    0x09, 0x54, 0x81, 0x02, /* Contact Count */
    0x05, 0x09, 0x09, 0x01, 0x09, 0x02, 0x09, 0x03,
    0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x03, 0x81, 0x02,
    0x75, 0x05, 0x95, 0x01, 0x81, 0x03, /* PTP buttons: always up */
    0x05, 0x0d,
    0x85, USB_REPORT_ID_CAPABILITIES,
    0x09, 0x55, 0x09, 0x59, 0x15, 0x00, 0x25, 0x0f,
    0x75, 0x04, 0x95, 0x02, 0xb1, 0x02, /* max 5, non-clickable pad */
    0x06, 0x00, 0xff, 0x85, USB_REPORT_ID_CERTIFICATION,
    0x09, 0xc5, 0x15, 0x00, 0x26, 0xff, 0x00,
    0x75, 0x08, 0x96, 0x00, 0x01, 0xb1, 0x02, /* 256-byte blob */
    0xc0,

    0x05, 0x0d, 0x09, 0x0e, 0xa1, 0x01, /* Configuration */
    0x85, USB_REPORT_ID_INPUT_MODE,
    0x09, 0x22, 0xa1, 0x02,
    0x09, 0x52, 0x15, 0x00, 0x25, 0x0a,
    0x75, 0x08, 0x95, 0x01, 0xb1, 0x02,
    0xc0,
    0x85, USB_REPORT_ID_SELECTIVE,
    0x09, 0x22, 0xa1, 0x00,
    0x09, 0x57, 0x09, 0x58, 0x15, 0x00, 0x25, 0x01,
    0x75, 0x01, 0x95, 0x02, 0xb1, 0x02,
    0x75, 0x06, 0x95, 0x01, 0xb1, 0x03,
    0xc0, 0xc0,

    0x05, 0x01, 0x09, 0x02, 0xa1, 0x01, /* Optional mouse TLC */
    0x85, USB_REPORT_ID_MOUSE,
    0x09, 0x01, 0xa1, 0x00,
    0x05, 0x09, 0x19, 0x01, 0x29, 0x02,
    0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x02, 0x81, 0x02,
    0x75, 0x06, 0x95, 0x01, 0x81, 0x03,
    0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x09, 0x38,
    0x15, 0x81, 0x25, 0x7f, 0x75, 0x08, 0x95, 0x03, 0x81, 0x06,
    0xc0, 0xc0,
};

const tusb_desc_device_t tabpad_device_descriptor = {
    .bLength = sizeof(tusb_desc_device_t), .bDescriptorType = TUSB_DESC_DEVICE,
    .bcdUSB = 0x0210, .bDeviceClass = 0, .bDeviceSubClass = 0,
    .bDeviceProtocol = 0, .bMaxPacketSize0 = 64,
    .idVendor = 0x303a, .idProduct = 0x4026, .bcdDevice = 0x0202,
    .iManufacturer = 1, .iProduct = 2, .iSerialNumber = 3,
    .bNumConfigurations = 1,
};

#define CONFIG_DESC_LEN (TUD_CONFIG_DESC_LEN + TUD_HID_DESC_LEN + TUD_VENDOR_DESC_LEN)
const uint8_t tabpad_configuration_descriptor[] = {
    TUD_CONFIG_DESCRIPTOR(1, 2, 0, CONFIG_DESC_LEN, TUSB_DESC_CONFIG_ATT_REMOTE_WAKEUP, 250),
    TUD_HID_DESCRIPTOR(0, 4, HID_ITF_PROTOCOL_NONE, sizeof(report_descriptor),
                       USB_HID_IN, USB_FS_PACKET_SIZE, 1),
    TUD_VENDOR_DESCRIPTOR(1, 5, USB_VENDOR_OUT, USB_VENDOR_IN, USB_FS_PACKET_SIZE),
};

const char *tabpad_strings[] = {
    (const char[]){0x09, 0x04}, "Espressif", "M5Stack Tab5 Precision Touchpad",
    "Tab5", "Touchpad", "Debug and firmware update",
};
const unsigned tabpad_string_count = sizeof(tabpad_strings) / sizeof(tabpad_strings[0]);

/* Microsoft OS 2.0: only interface 1 is bound to WinUSB. */
static const uint8_t bos_descriptor[] = {
    TUD_BOS_DESCRIPTOR(TUD_BOS_DESC_LEN + TUD_BOS_MICROSOFT_OS_DESC_LEN, 1),
    TUD_BOS_MS_OS_20_DESCRIPTOR(MS_OS_20_DESC_LEN, WINUSB_VENDOR_REQUEST),
};

/* DeviceInterfaceGUIDs = {C0318E6E-32E5-4DB7-BA72-56391EA65B7F} */
static const uint8_t ms_os_20_descriptor[] = {
    U16_TO_U8S_LE(0x000a), U16_TO_U8S_LE(MS_OS_20_SET_HEADER_DESCRIPTOR),
    U32_TO_U8S_LE(0x06030000), U16_TO_U8S_LE(MS_OS_20_DESC_LEN),
    U16_TO_U8S_LE(0x0008), U16_TO_U8S_LE(MS_OS_20_SUBSET_HEADER_CONFIGURATION),
    0, 0, U16_TO_U8S_LE(MS_OS_20_DESC_LEN - 0x0a),
    U16_TO_U8S_LE(0x0008), U16_TO_U8S_LE(MS_OS_20_SUBSET_HEADER_FUNCTION),
    1, 0, U16_TO_U8S_LE(MS_OS_20_DESC_LEN - 0x12),
    U16_TO_U8S_LE(0x0014), U16_TO_U8S_LE(MS_OS_20_FEATURE_COMPATBLE_ID),
    'W', 'I', 'N', 'U', 'S', 'B', 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    U16_TO_U8S_LE(MS_OS_20_DESC_LEN - 0x2e),
    U16_TO_U8S_LE(MS_OS_20_FEATURE_REG_PROPERTY),
    U16_TO_U8S_LE(0x0007), U16_TO_U8S_LE(0x002a),
    'D',0,'e',0,'v',0,'i',0,'c',0,'e',0,'I',0,'n',0,'t',0,'e',0,
    'r',0,'f',0,'a',0,'c',0,'e',0,'G',0,'U',0,'I',0,'D',0,'s',0,0,0,
    U16_TO_U8S_LE(0x0050),
    '{',0,'C',0,'0',0,'3',0,'1',0,'8',0,'E',0,'6',0,'E',0,'-',0,
    '3',0,'2',0,'E',0,'5',0,'-',0,'4',0,'D',0,'B',0,'7',0,'-',0,
    'B',0,'A',0,'7',0,'2',0,'-',0,'5',0,'6',0,'3',0,'9',0,
    '1',0,'E',0,'A',0,'6',0,'5',0,'B',0,'7',0,'F',0,'}',0,0,0,0,0,
};
_Static_assert(sizeof(ms_os_20_descriptor) == MS_OS_20_DESC_LEN, "MS OS descriptor length");

static atomic_uchar input_mode;
static atomic_uchar selective_reporting = 3;
static atomic_uint set_count;
static atomic_uint get_count;
static atomic_uint reset_count;
static atomic_uchar last_report_id;
static atomic_uchar last_report_type;
static atomic_uchar last_value;
static atomic_uchar last_get_report_id;

uint8_t tabpad_input_mode(void) { return atomic_load(&input_mode); }
bool tabpad_surface_enabled(void) { return (atomic_load(&selective_reporting) & 1U) != 0; }
void tabpad_reset_usb_state(void)
{
    atomic_fetch_add(&reset_count, 1);
    atomic_store(&input_mode, USB_INPUT_MODE_MOUSE);
    atomic_store(&selective_reporting, 3);
}

void tabpad_debug_set_input_mode(uint8_t mode)
{
    if (mode == USB_INPUT_MODE_MOUSE || mode == USB_INPUT_MODE_TOUCHPAD) {
        atomic_store(&input_mode, mode);
    }
}

void tabpad_get_hid_debug(tabpad_hid_debug_t *out)
{
    if (!out) return;
    out->set_count = atomic_load(&set_count);
    out->get_count = atomic_load(&get_count);
    out->reset_count = atomic_load(&reset_count);
    out->last_report_id = atomic_load(&last_report_id);
    out->last_report_type = atomic_load(&last_report_type);
    out->last_value = atomic_load(&last_value);
    out->last_get_report_id = atomic_load(&last_get_report_id);
}

uint8_t const *tud_hid_descriptor_report_cb(uint8_t instance)
{
    (void)instance;
    return report_descriptor;
}

uint16_t tud_hid_get_report_cb(uint8_t instance, uint8_t report_id, hid_report_type_t report_type,
                               uint8_t *buffer, uint16_t reqlen)
{
    (void)instance;
    atomic_fetch_add(&get_count, 1);
    atomic_store(&last_get_report_id, report_id);
    if (report_type != HID_REPORT_TYPE_FEATURE || !reqlen) return 0;
    switch (report_id) {
    case USB_REPORT_ID_CAPABILITIES: buffer[0] = 0x25; return 1;
    case USB_REPORT_ID_CERTIFICATION:
        memset(buffer, 0, reqlen < 256 ? reqlen : 256);
        return reqlen < 256 ? reqlen : 256;
    case USB_REPORT_ID_INPUT_MODE: buffer[0] = tabpad_input_mode(); return 1;
    case USB_REPORT_ID_SELECTIVE: buffer[0] = atomic_load(&selective_reporting); return 1;
    default: return 0;
    }
}

void tud_hid_set_report_cb(uint8_t instance, uint8_t report_id, hid_report_type_t report_type,
                           const uint8_t *buffer, uint16_t bufsize)
{
    (void)instance;
    atomic_fetch_add(&set_count, 1);
    atomic_store(&last_report_id, report_id);
    atomic_store(&last_report_type, report_type);
    atomic_store(&last_value, bufsize ? buffer[0] : 0xff);
    if (report_type != HID_REPORT_TYPE_FEATURE || !bufsize) return;
    if (report_id == USB_REPORT_ID_INPUT_MODE &&
        (buffer[0] == USB_INPUT_MODE_MOUSE || buffer[0] == USB_INPUT_MODE_TOUCHPAD)) {
        atomic_store(&input_mode, buffer[0]);
    } else if (report_id == USB_REPORT_ID_SELECTIVE) {
        atomic_store(&selective_reporting, buffer[0] & 3U);
    }
}

uint8_t const *tud_descriptor_bos_cb(void) { return bos_descriptor; }

bool tud_vendor_control_xfer_cb(uint8_t rhport, uint8_t stage,
                                tusb_control_request_t const *request)
{
    if (stage != CONTROL_STAGE_SETUP) return true;
    if (request->bmRequestType_bit.type == TUSB_REQ_TYPE_VENDOR &&
        request->bRequest == WINUSB_VENDOR_REQUEST && request->wIndex == 7) {
        return tud_control_xfer(rhport, request, (void *)(uintptr_t)ms_os_20_descriptor,
                                sizeof(ms_os_20_descriptor));
    }
    return false;
}
