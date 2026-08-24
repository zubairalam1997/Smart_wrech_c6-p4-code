/*
 * Torque Tightening Station Firmware for ESP32-P4-Function-EV-Board + 7" LCD (touch)
 *
 * Boots the C6 as a permanent, offline WiFi access point (no phone hotspot,
 * no internet uplink), then straight into a torque-tool IP entry screen, then
 * connects to the tool over Open Protocol (TCP) and shows live tightening
 * results (OK/NOT OK, torque, angle, timestamp) alongside a manual counter.
 * Uses the official Espressif BSP for esp32_p4_function_ev_board, which
 * handles display + touch + LVGL init for you.
 */

#include "esp_log.h"
#include "esp_heap_caps.h"
#include "bsp/esp-bsp.h"
#include "lvgl.h"

#include "wifi_manager.h"
#include "ui_tool_screen.h"

static const char *TAG = "app_main";

/*
 * ESP32-P4 registers its ~8KB TCM as plain MALLOC_CAP_INTERNAL heap (see
 * esp-idf/components/heap/port/esp32p4/memory_layout.c), and FreeRTOS's own
 * Timer Service task can end up with its stack allocated there purely by
 * chance - but the sanity check ESP-IDF runs before any NVS/flash access
 * (esp_task_stack_is_sane_cache_disabled(), cache_utils.c) doesn't treat TCM
 * as safe, so the very first NVS access aborts (matches upstream esp-idf
 * issue #15996, "ESP32-P4 TimerTask stack allocated in TCM memory crashes").
 * Claiming the whole TCM pool here - before vTaskStartScheduler() creates
 * any task - forces every task stack onto ordinary DRAM instead. This
 * allocation is deliberately never freed.
 */
__attribute__((constructor))
static void reserve_tcm_so_no_task_stack_lands_there(void)
{
    size_t tcm_free = heap_caps_get_free_size(MALLOC_CAP_TCM);
    if (tcm_free > 32) {
        heap_caps_malloc(tcm_free - 32, MALLOC_CAP_TCM);
    }
}

/* Provision these exact SSID/password into the tool's own WiFi dashboard
 * once - it then auto-joins this AP whenever it's broadcasting. */
#define AP_SSID     "picksmart"
#define AP_PASSWORD "123456789"

void app_main(void)
{
    ESP_LOGI(TAG, "Starting torque tightening station firmware for ESP32-P4-Function-EV-Board");

    /* Bring up WiFi/NVS before the display+LVGL task exists. nvs_flash_init()
     * and esp_wifi_init() can trigger a flash erase/write (e.g. first boot
     * after a partition table or NVS format change), which briefly disables
     * the flash cache on both cores - doing this before any other task is
     * running removes the only other task (LVGL) that could otherwise be
     * caught mid-execution on the other core during that window. */
    ESP_ERROR_CHECK(wifi_manager_init(AP_SSID, AP_PASSWORD));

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

    /* LVGL calls must be wrapped in lock/unlock when done outside the LVGL task */
    bsp_display_lock(0);
    ui_tool_screen_show_ip_entry();
    bsp_display_unlock();
}
