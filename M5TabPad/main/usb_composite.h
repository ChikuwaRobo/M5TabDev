#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "tusb.h"

#define USB_REPORT_ID_TOUCHPAD 1
#define USB_REPORT_ID_CAPABILITIES 2
#define USB_REPORT_ID_CERTIFICATION 3
#define USB_REPORT_ID_INPUT_MODE 4
#define USB_REPORT_ID_SELECTIVE 5
#define USB_REPORT_ID_MOUSE 6

#define USB_INPUT_MODE_MOUSE 0
#define USB_INPUT_MODE_TOUCHPAD 3

extern const tusb_desc_device_t tabpad_device_descriptor;
extern const uint8_t tabpad_configuration_descriptor[];
extern const char *tabpad_strings[];
extern const unsigned tabpad_string_count;

uint8_t tabpad_input_mode(void);
bool tabpad_surface_enabled(void);
void tabpad_reset_usb_state(void);
void tabpad_debug_set_input_mode(uint8_t mode);
typedef struct {
    uint32_t set_count;
    uint32_t get_count;
    uint32_t reset_count;
    uint8_t last_report_id;
    uint8_t last_report_type;
    uint8_t last_value;
    uint8_t last_get_report_id;
} tabpad_hid_debug_t;
void tabpad_get_hid_debug(tabpad_hid_debug_t *out);
