idf_component_register(
    SRCS "qrcode_display.cc"
    INCLUDE_DIRS "include"
    REQUIRES lvgl__lvgl espressif__esp_lvgl_port espressif__qrcode
)
