/*
 * Torque Tightening Station Firmware for ESP32-P4-Function-EV-Board + 7" LCD (touch)
 *
 * Boots into a WiFi network picker, then a torque-tool IP entry screen, then
 * connects to the tool over Open Protocol (TCP) and shows live tightening
 * results (OK/NOT OK, torque, angle, timestamp) alongside a manual counter.
 * Uses the official Espressif BSP for esp32_p4_function_ev_board, which
 * handles display + touch + LVGL init for you.
 */

#include "esp_log.h"
#include "bsp/esp-bsp.h"
#include "lvgl.h"

#include "wifi_manager.h"
#include "ui_wifi_screen.h"
#include "ui_tool_screen.h"

static const char *TAG = "app_main";

/* Testing defaults: auto-connect to this network instead of requiring the
 * scan/select/password flow on every boot. Falls back to the scan screen
 * automatically if this connection fails (see ui_tool_screen.c). Remove
 * once the target deployment network is finalized. */
#define DEFAULT_WIFI_SSID     "picksmart"
#define DEFAULT_WIFI_PASSWORD "123456789"

void app_main(void)
{
    ESP_LOGI(TAG, "Starting torque tightening station firmware for ESP32-P4-Function-EV-Board");

    /* Initialize display + touch + LVGL via BSP */
    bsp_display_cfg_t cfg = {
        .lvgl_port_cfg = ESP_LVGL_PORT_INIT_CONFIG(),
        .buffer_size   = BSP_LCD_DRAW_BUFF_SIZE,
        .double_buffer = BSP_LCD_DRAW_BUFF_DOUBLE,

        .hw_cfg = {
            .dsi_bus = {
                .phy_clk_src = MIPI_DSI_PHY_CLK_SRC_DEFAULT,
                .lane_bit_rate_mbps = BSP_LCD_MIPI_DSI_LANE_BITRATE_MBPS,
            },
        },

        .flags = {
            .buff_dma    = true,
            .buff_spiram = false,
            .sw_rotate   = false,
        }
    };
    bsp_display_start_with_config(&cfg);
    bsp_display_backlight_on();

    ESP_ERROR_CHECK(wifi_manager_init());
    wifi_manager_connect(DEFAULT_WIFI_SSID, DEFAULT_WIFI_PASSWORD);

    /* LVGL calls must be wrapped in lock/unlock when done outside the LVGL task */
    bsp_display_lock(0);
    ui_tool_screen_show_connecting("Connecting to WiFi...");
    bsp_display_unlock();
}
