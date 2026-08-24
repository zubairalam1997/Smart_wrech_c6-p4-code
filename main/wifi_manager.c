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

#define AP_IP_ADDR   "192.168.1.1"
#define AP_NETMASK   "255.255.255.0"
#define AP_CHANNEL   6
#define AP_MAX_CONN  4

static QueueHandle_t s_event_queue = NULL;
static char s_ssid[33] = { 0 };
static char s_password[65] = { 0 };
static int s_station_count = 0;

static void post_event(wifi_mgr_event_t evt)
{
    if (s_event_queue) {
        xQueueSend(s_event_queue, &evt, 0);
    }
}

static void wifi_event_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base != WIFI_EVENT) {
        return;
    }
    switch (id) {
    case WIFI_EVENT_AP_STACONNECTED:
        s_station_count++;
        ESP_LOGI(TAG, "Station joined (count=%d)", s_station_count);
        post_event(WIFI_MGR_EVT_STA_JOINED);
        break;
    case WIFI_EVENT_AP_STADISCONNECTED:
        if (s_station_count > 0) {
            s_station_count--;
        }
        ESP_LOGW(TAG, "Station left (count=%d)", s_station_count);
        post_event(WIFI_MGR_EVT_STA_LEFT);
        break;
    default:
        break;
    }
}

/*
 * Static IP must be applied while the AP's DHCP server is stopped, before
 * esp_wifi_start() brings the interface up - matches ESP-IDF's own softAP
 * static-IP pattern.
 */
static esp_err_t apply_ap_ip(esp_netif_t *ap_netif)
{
    esp_err_t err = esp_netif_dhcps_stop(ap_netif);
    if (err != ESP_OK && err != ESP_ERR_ESP_NETIF_DHCP_ALREADY_STOPPED) {
        return err;
    }

    esp_netif_ip_info_t ip_info = { 0 };
    ip_info.ip.addr = ipaddr_addr(AP_IP_ADDR);
    ip_info.gw.addr = ipaddr_addr(AP_IP_ADDR);
    ip_info.netmask.addr = ipaddr_addr(AP_NETMASK);
    err = esp_netif_set_ip_info(ap_netif, &ip_info);
    if (err != ESP_OK) {
        return err;
    }

    return esp_netif_dhcps_start(ap_netif);
}

esp_err_t wifi_manager_init(const char *ap_ssid, const char *ap_password)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);

    s_event_queue = xQueueCreate(8, sizeof(wifi_mgr_event_t));
    snprintf(s_ssid, sizeof(s_ssid), "%s", ap_ssid);
    snprintf(s_password, sizeof(s_password), "%s", ap_password ? ap_password : "");

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_t *ap_netif = esp_netif_create_default_wifi_ap();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    /* Fixed AP credentials live in main.c, not flash - no reason to persist. */
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));

    ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL, NULL));

    ESP_ERROR_CHECK(apply_ap_ip(ap_netif));

    wifi_config_t wifi_config = { 0 };
    size_t ssid_len = strlen(ap_ssid);
    memcpy(wifi_config.ap.ssid, ap_ssid, ssid_len);
    wifi_config.ap.ssid_len = ssid_len;
    wifi_config.ap.channel = AP_CHANNEL;
    wifi_config.ap.max_connection = AP_MAX_CONN;
    size_t pass_len = ap_password ? strlen(ap_password) : 0;
    if (pass_len >= 8) {
        if (pass_len > sizeof(wifi_config.ap.password) - 1) {
            pass_len = sizeof(wifi_config.ap.password) - 1;
        }
        memcpy(wifi_config.ap.password, ap_password, pass_len);
        wifi_config.ap.authmode = WIFI_AUTH_WPA2_PSK;
    } else {
        wifi_config.ap.authmode = WIFI_AUTH_OPEN;
    }

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_AP));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &wifi_config));
    ESP_ERROR_CHECK(esp_wifi_start());

    ESP_LOGI(TAG, "AP '%s' up at %s", s_ssid, AP_IP_ADDR);
    return ESP_OK;
}

QueueHandle_t wifi_manager_get_event_queue(void)
{
    return s_event_queue;
}

bool wifi_manager_is_station_connected(void)
{
    return s_station_count > 0;
}

const char *wifi_manager_get_ssid(void)
{
    return s_ssid;
}

const char *wifi_manager_get_password(void)
{
    return s_password;
}

const char *wifi_manager_get_ip_str(void)
{
    return AP_IP_ADDR;
}

const char *wifi_manager_get_gateway_str(void)
{
    return AP_IP_ADDR;
}
