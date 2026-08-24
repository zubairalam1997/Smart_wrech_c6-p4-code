#pragma once

#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "app_state.h"

/*
 * Initializes NVS, netif, the default event loop and the WiFi driver in
 * station mode. Sets WIFI_STORAGE_RAM so credentials passed to
 * wifi_manager_connect() are never written to flash.
 */
esp_err_t wifi_manager_init(void);

/*
 * Returns the queue WiFi events are posted to. WiFi events fire on the
 * default event-loop task, which has a small stack - this task only ever
 * posts the small wifi_mgr_event_t enum here, never touches LVGL directly.
 * Consumers should drain this queue from an lv_timer on the LVGL task,
 * the same pattern used for Open Protocol results (see ui_main_screen_get_op_queue).
 */
QueueHandle_t wifi_manager_get_event_queue(void);

/* Starts an asynchronous scan; results arrive via WIFI_MGR_EVT_SCAN_DONE. */
esp_err_t wifi_manager_start_scan(void);

/* Copies up to max_count scan results into out. Returns the number copied. */
int wifi_manager_get_scan_results(wifi_ap_info_t *out, int max_count);

/* Connects to the given SSID. Pass NULL/"" password for open networks. */
esp_err_t wifi_manager_connect(const char *ssid, const char *password);

/* Re-attempts the most recent wifi_manager_connect() call with the same
 * SSID/password, without the caller needing to remember them. */
esp_err_t wifi_manager_reconnect(void);

bool wifi_manager_is_connected(void);

/* SSID passed to the most recent wifi_manager_connect() call, or "" if none yet. */
const char *wifi_manager_get_connected_ssid(void);

/* Dotted-decimal IP/gateway currently in use (DHCP-leased or static), or "" if not connected. */
const char *wifi_manager_get_ip_str(void);
const char *wifi_manager_get_gateway_str(void);

/*
 * Forces a static IP instead of DHCP on the next connect (netmask fixed at
 * 255.255.255.0 by the UI that calls this - pass whatever netmask you need
 * directly if calling from elsewhere). Takes effect on the next
 * wifi_manager_connect()/wifi_manager_reconnect() call - call
 * wifi_manager_reconnect() right after this to apply it immediately.
 */
esp_err_t wifi_manager_set_static_ip(const char *ip, const char *netmask, const char *gateway);

/* Reverts to normal DHCP addressing. Call wifi_manager_reconnect() after
 * this to pick up a fresh DHCP-assigned address immediately. */
void wifi_manager_use_dhcp(void);

bool wifi_manager_is_static_ip_enabled(void);
