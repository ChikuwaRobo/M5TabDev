idf_component_register(
    SRCS "app_main.c" "board.c" "vision.c" "latency.c" "usb_video.c" "uvc_probe.c"
    INCLUDE_DIRS "."
    PRIV_REQUIRES app_update esp_driver_gpio esp_driver_usb_serial_jtag esp_hal_usb esp_driver_jpeg esp_lcd esp_timer
)
