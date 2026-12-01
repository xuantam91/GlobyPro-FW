idf_component_register(
    SRCS "general_timer.cc"
    INCLUDE_DIRS "include"
    REQUIRES globy_host_if nvs_flash esp_timer
)
