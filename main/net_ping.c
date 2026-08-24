#include "net_ping.h"

#include "esp_log.h"
#include "ping/ping_sock.h"
#include "lwip/ip4_addr.h"

static const char *TAG = "net_ping";

static QueueHandle_t s_out_queue = NULL;
static uint32_t s_time_sum_ms = 0;
static uint32_t s_recv_count = 0;

static void on_ping_success(esp_ping_handle_t hdl, void *args)
{
    uint32_t elapsed_time_ms = 0;
    esp_ping_get_profile(hdl, ESP_PING_PROF_TIMEGAP, &elapsed_time_ms, sizeof(elapsed_time_ms));
    s_time_sum_ms += elapsed_time_ms;
    s_recv_count++;
}

static void on_ping_end(esp_ping_handle_t hdl, void *args)
{
    uint32_t transmitted = 0;
    uint32_t received = 0;
    esp_ping_get_profile(hdl, ESP_PING_PROF_REQUEST, &transmitted, sizeof(transmitted));
    esp_ping_get_profile(hdl, ESP_PING_PROF_REPLY, &received, sizeof(received));

    net_ping_result_t result = {
        .transmitted = transmitted,
        .received = received,
        .avg_time_ms = (s_recv_count > 0) ? (s_time_sum_ms / s_recv_count) : 0,
    };
    ESP_LOGI(TAG, "Ping done: %lu/%lu received, avg %lu ms",
             (unsigned long)received, (unsigned long)transmitted, (unsigned long)result.avg_time_ms);
    if (s_out_queue) {
        xQueueSend(s_out_queue, &result, 0);
    }
    esp_ping_delete_session(hdl);
}

esp_err_t net_ping_start(const char *ip_str, QueueHandle_t out_queue)
{
    ip4_addr_t target_ip4;
    if (!ip4addr_aton(ip_str, &target_ip4)) {
        return ESP_ERR_INVALID_ARG;
    }

    s_out_queue = out_queue;
    s_time_sum_ms = 0;
    s_recv_count = 0;

    esp_ping_config_t ping_config = ESP_PING_DEFAULT_CONFIG();
    ip_addr_copy_from_ip4(ping_config.target_addr, target_ip4);
    ping_config.count = 4;
    ping_config.timeout_ms = 1000;
    ping_config.interval_ms = 300;

    esp_ping_callbacks_t cbs = {
        .on_ping_success = on_ping_success,
        .on_ping_timeout = NULL,
        .on_ping_end = on_ping_end,
        .cb_args = NULL,
    };

    esp_ping_handle_t ping;
    esp_err_t err = esp_ping_new_session(&ping_config, &cbs, &ping);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_ping_new_session failed: %d", err);
        return err;
    }
    return esp_ping_start(ping);
}
