#pragma once

#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "app_state.h"

/*
 * Brings up the C6 as a permanent, offline WiFi access point - no internet
 * uplink, no phone hotspot. The torque tool (which only ever joins a
 * network, never hosts one) is provisioned once via its own dashboard with
 * this SSID/password and then auto-joins it whenever this AP is broadcasting.
 *
 * The AP netif is given the static address 192.168.1.1/24, so the tool's
 * own statically-configured address (192.168.1.168) is reachable the moment
 * it associates - no DHCP round-trip needed on either side.
 *
 * Initializes NVS, netif, the default event loop and the WiFi driver. The
 * AP is up by the time this returns (or it aborts via ESP_ERROR_CHECK on
 * failure) - unlike station mode, there is no separate async "connecting"
 * step to wait for.
 */
esp_err_t wifi_manager_init(const char *ap_ssid, const char *ap_password);

/*
 * Returns the queue WIFI_MGR_EVT_STA_JOINED/LEFT events are posted to, e.g.
 * to show whether the tool is currently associated. Events fire on the
 * default event-loop task, which has a small stack - consumers should
 * drain this queue from an lv_timer on the LVGL task rather than touching
 * LVGL directly from a callback here.
 */
QueueHandle_t wifi_manager_get_event_queue(void);

/* True once at least one client (expected to be the tool) is associated. */
bool wifi_manager_is_station_connected(void);

/* SSID/password this AP is broadcasting - the values to hand the tool's
 * own provisioning dashboard. */
const char *wifi_manager_get_ssid(void);
const char *wifi_manager_get_password(void);

/* Dotted-decimal address of this AP - always "192.168.1.1". Also the
 * gateway address any joining station (the tool included) should use. */
const char *wifi_manager_get_ip_str(void);
const char *wifi_manager_get_gateway_str(void);
