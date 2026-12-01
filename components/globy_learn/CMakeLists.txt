idf_component_register(
    SRCS "src/globy_learn.cc"
    INCLUDE_DIRS "include"
    REQUIRES globy_host_if globy_qrcode lvgl__lvgl 78__xiaozhi-fonts espressif__cjson esp_http_client esp_timer mbedtls
    PRIV_REQUIRES espressif__qrcode
)
