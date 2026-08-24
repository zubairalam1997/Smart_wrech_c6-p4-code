#include "wifi_manager.h"

#include <string.h>
#include <stdio.h>

#include "esp_log.h"
#include "esp_wifi.h"
#include "esp_netif.h"
#include "esp_event.h"
#include "nvs_flash.h"
#include "lwip/inet.h"

static const char *TAG = "wifi_manager";

static QueueHandle_t s_event_queue = NULL;
static esp_netif_t *s_sta_netif = NULL;

static wifi_ap_info_t s_scan_results[WIFI_MGR_MAX_APS];
static int s_scan_count = 0;

static bool s_connecting = false;
static bool s_connected = false;
static char s_connected_ssid[33] = { 0 };
static char s_last_password[65] = { 0 };
static char s_ip_str[16] = { 0 };
static char s_gateway_str[16] = { 0 };

static bool s_static_ip_enabled = false;
static esp_netif_ip_info_t s_static_ip_info;

/*
 * Runs on the default event-loop task ("sys_evt"), which has a small
 * stack. Never do LVGL work here - just post the tiny enum and let a
 * screen's lv_timer (running on the LVGL task's much larger stack) react.
 */
static void post_event(wifi_mgr_event_t evt)
{
    if (s_event_queue) {
        xQueueSend(s_event_queue, &evt, 0);
    }
}

/*
 * Called right as the WiFi link comes up, before esp_netif's DHCP client
 * would otherwise start - matches the pattern in ESP-IDF's own static_ip
 * example. esp_netif_set_ip_info() posts IP_EVENT_STA_GOT_IP itself, so
 * the rest of wifi_manager doesn't need to know whether DHCP or a static
 * IP was used.
 */
static void apply_static_ip_if_enabled(void)
{
    if (!s_static_ip_enabled || !s_sta_netif) {
        return;
    }
    esp_err_t err = esp_netif_dhcpc_stop(s_sta_netif);
    if (err != ESP_OK && err != ESP_ERR_ESP_NETIF_DHCP_ALREADY_STOPPED) {
        ESP_LOGW(TAG, "esp_netif_dhcpc_stop failed: %d", err);
    }
    err = esp_netif_set_ip_info(s_sta_netif, &s_static_ip_info);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_netif_set_ip_info failed: %d", err);
        return;
    }
    ESP_LOGI(TAG, "Applied static IP " IPSTR " gw " IPSTR,
             IP2STR(&s_static_ip_info.ip), IP2STR(&s_static_ip_info.gw));
}

static void wifi_event_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT) {
        switch (id) {
        case WIFI_EVENT_SCAN_DONE: {
            static wifi_ap_record_t ap_records[WIFI_MGR_MAX_APS];
            uint16_t ap_num = WIFI_MGR_MAX_APS;
            esp_wifi_scan_get_ap_records(&ap_num, ap_records);
            s_scan_count = ap_num;
            for (int i = 0; i < s_scan_count; i++) {
                snprintf(s_scan_results[i].ssid, sizeof(s_scan_results[i].ssid),
                         "%s", (const char *)ap_records[i].ssid);
                s_scan_results[i].rssi = ap_records[i].rssi;
                s_scan_results[i].authmode = ap_records[i].authmode;
            }
            ESP_LOGI(TAG, "Scan done, %d APs found", s_scan_count);
            post_event(WIFI_MGR_EVT_SCAN_DONE);
            break;
        }
        case WIFI_EVENT_STA_CONNECTED:
            s_connecting = false;
            ESP_LOGI(TAG, "WiFi link connected");
            apply_static_ip_if_enabled();
            post_event(WIFI_MGR_EVT_CONNECTED);
            break;
        case WIFI_EVENT_STA_DISCONNECTED: {
            bool was_connecting = s_connecting;
            s_connecting = false;
            s_connected = false;
            ESP_LOGW(TAG, "WiFi disconnected");
            post_event(was_connecting ? WIFI_MGR_EVT_CONNECT_FAILED : WIFI_MGR_EVT_DISCONNECTED);
            break;
        }
        default:
            break;
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *event = (ip_event_got_ip_t *)data;
        s_connected = true;
        snprintf(s_ip_str, sizeof(s_ip_str), IPSTR, IP2STR(&event->ip_info.ip));
        snprintf(s_gateway_str, sizeof(s_gateway_str), IPSTR, IP2STR(&event->ip_info.gw));
        ESP_LOGI(TAG, "Got IP: %s  gateway: %s", s_ip_str, s_gateway_str);
        post_event(WIFI_MGR_EVT_GOT_IP);
    }
}

esp_err_t wifi_manager_init(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);

    s_event_queue = xQueueCreate(8, sizeof(wifi_mgr_event_t));

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    s_sta_netif = esp_netif_create_default_wifi_sta();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    /* Never persist scanned/entered credentials to flash - fresh scan/select/password flow every boot. */
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));

    ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, NULL, NULL));

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_start());

    return ESP_OK;
}

esp_err_t wifi_manager_start_scan(void)
{
    wifi_scan_config_t scan_cfg = {
        .show_hidden = false,
    };
    return esp_wifi_scan_start(&scan_cfg, false);
}

int wifi_manager_get_scan_results(wifi_ap_info_t *out, int max_count)
{
    int n = s_scan_count < max_count ? s_scan_count : max_count;
    memcpy(out, s_scan_results, n * sizeof(wifi_ap_info_t));
    return n;
}

esp_err_t wifi_manager_connect(const char *ssid, const char *password)
{
    /* Ignore result: we may not currently be connected/connecting. */
    esp_wifi_disconnect();

    snprintf(s_connected_ssid, sizeof(s_connected_ssid), "%s", ssid);
    snprintf(s_last_password, sizeof(s_last_password), "%s", password ? password : "");

    wifi_config_t wifi_config = { 0 };
    snprintf((char *)wifi_config.sta.ssid, sizeof(wifi_config.sta.ssid), "%s", ssid);
    if (password && strlen(password) > 0) {
        snprintf((char *)wifi_config.sta.password, sizeof(wifi_config.sta.password), "%s", password);
    }

    esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &wifi_config);
    if (err != ESP_OK) {
        return err;
    }

    s_connecting = true;
    return esp_wifi_connect();
}

esp_err_t wifi_manager_reconnect(void)
{
    return wifi_manager_connect(s_connected_ssid, s_last_password);
}

QueueHandle_t wifi_manager_get_event_queue(void)
{
    return s_event_queue;
}

bool wifi_manager_is_connected(void)
{
    return s_connected;
}

const char *wifi_manager_get_connected_ssid(void)
{
    return s_connected_ssid;
}

const char *wifi_manager_get_ip_str(void)
{
    return s_ip_str;
}

const char *wifi_manager_get_gateway_str(void)
{
    return s_gateway_str;
}

esp_err_t wifi_manager_set_static_ip(const char *ip, const char *netmask, const char *gateway)
{
    s_static_ip_info.ip.addr = ipaddr_addr(ip);
    s_static_ip_info.netmask.addr = ipaddr_addr(netmask);
    s_static_ip_info.gw.addr = ipaddr_addr(gateway);
    s_static_ip_enabled = true;
    /* Apply right away if already connected, rather than only on the next
     * WIFI_EVENT_STA_CONNECTED - a disconnect immediately followed by a
     * reconnect doesn't reliably produce a fresh CONNECTED event, so
     * waiting for one to reapply addressing is not reliable. */
    if (s_connected) {
        apply_static_ip_if_enabled();
    }
    return ESP_OK;
}

void wifi_manager_use_dhcp(void)
{
    s_static_ip_enabled = false;
    if (s_sta_netif) {
        esp_err_t err = esp_netif_dhcpc_start(s_sta_netif);
        if (err != ESP_OK && err != ESP_ERR_ESP_NETIF_DHCP_ALREADY_STARTED) {
            ESP_LOGW(TAG, "esp_netif_dhcpc_start failed: %d", err);
        }
    }
}

bool wifi_manager_is_static_ip_enabled(void)
{
    return s_static_ip_enabled;
}
