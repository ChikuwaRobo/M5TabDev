idf_component_register(
    SRCS "app_main.c" "gesture.c" "st712x_fast.c" "st712x_frame.c"
    INCLUDE_DIRS "."
    REQUIRES esp_hal_usb espressif__m5stack_tab5 espressif__esp_tinyusb
             espressif__esp_lcd_touch espressif__esp_lcd_touch_st7123
)
