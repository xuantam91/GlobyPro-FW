idf_component_register(
    SRCS "music_visualizer.cc"
    INCLUDE_DIRS "include"
    REQUIRES globy_host_if globy_spectrum lvgl__lvgl espressif__esp_lvgl_port espressif__esp_new_jpeg esp_http_client
)
