idf_component_register(
    SRCS "src/globy_focus.cc"
    INCLUDE_DIRS "include"
    REQUIRES globy_host_if globy_alarm lvgl__lvgl 78__xiaozhi-fonts esp_timer
    PRIV_REQUIRES espressif__cjson
)
