cmake_minimum_required(VERSION 3.16)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(m5tabpad)

# The PTP certification feature report is 256 bytes plus its Report ID.
# TinyUSB's default HID control buffer (64 bytes) would truncate GET_REPORT.
idf_component_get_property(tabpad_tinyusb_lib espressif__tinyusb COMPONENT_LIB)
target_compile_definitions(${tabpad_tinyusb_lib} PRIVATE CFG_TUD_HID_EP_BUFSIZE=320)
