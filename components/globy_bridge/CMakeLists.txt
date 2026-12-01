idf_component_register(
    SRCS "globy_bridge.cc"
    INCLUDE_DIRS "include"
    REQUIRES globy_host_if globy_visualizer globy_media_player globy_alarm globy_qrcode globy_idle_menu globy_mcp_tools globy_focus globy_learn
)
