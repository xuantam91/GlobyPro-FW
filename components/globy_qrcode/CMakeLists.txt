idf_component_register(
    SRCS "qrcode_display.cc"
    INCLUDE_DIRS "include"
    REQUIRES globy_host_if lvgl__lvgl espressif__esp_lvgl_port espressif__qrcode
)
