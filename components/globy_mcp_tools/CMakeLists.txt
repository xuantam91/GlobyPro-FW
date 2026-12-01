idf_component_register(
    SRCS "globy_mcp_tools.cc"
    INCLUDE_DIRS "include"
    REQUIRES globy_host_if globy_bridge globy_media_player globy_alarm globy_qrcode espressif__cjson
)
