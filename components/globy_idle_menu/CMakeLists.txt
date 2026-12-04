idf_component_register(
    SRCS "idle_screen.cc" "globy_menu_controller.cc" "lv_font_clock_68.c" "globy_vi_fonts.c"
    INCLUDE_DIRS "include"
    REQUIRES globy_host_if globy_bridge globy_alarm globy_qrcode globy_media_player globy_visualizer globy_focus globy_learn lvgl__lvgl 78__xiaozhi-fonts esp_timer
)
