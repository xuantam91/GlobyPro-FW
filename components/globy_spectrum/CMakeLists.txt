idf_component_register(
    SRCS "spectrum_analyzer.cc" "spectrum_manager.cc" "spectrum_renderer.cc"
    INCLUDE_DIRS "include"
    REQUIRES lvgl__lvgl espressif__esp_lvgl_port espressif__dl_fft esp_timer
)
