set(LV_DEMO_DIR "")
set(LV_DEMOS_SOURCES "")
if(CONFIG_LV_USE_DEMO_BENCHMARK)
    list(APPEND LV_DEMO_DIR ../managed_components/lvgl__lvgl/demos)
    file(GLOB_RECURSE LV_DEMOS_SOURCES ${LV_DEMO_DIR}/*.c)
endif()

idf_component_register(
    SRCS "ui_nav_bar.c" "main.c" "wifi_manager.c" "open_protocol.c" "net_ping.c"
         "ui_wifi_screen.c" "ui_tool_screen.c" "ui_main_screen.c"
         ${LV_DEMOS_SOURCES}
    INCLUDE_DIRS "." ${LV_DEMO_DIR}
    PRIV_REQUIRES esp_wifi esp_netif esp_event nvs_flash lwip)

if(CONFIG_LV_USE_DEMO_BENCHMARK)
set_source_files_properties(
    ${LV_DEMOS_SOURCES}
    PROPERTIES COMPILE_OPTIONS
    -DLV_LVGL_H_INCLUDE_SIMPLE)
endif()
