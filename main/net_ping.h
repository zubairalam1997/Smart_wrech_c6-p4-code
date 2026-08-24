#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

typedef struct {
    uint32_t transmitted;
    uint32_t received;
    uint32_t avg_time_ms; /* only meaningful if received > 0 */
} net_ping_result_t;

/*
 * Sends a handful of ICMP echo requests to ip_str and posts one
 * net_ping_result_t to out_queue when done. Runs on lwIP's ping task, not
 * the caller's - never touches LVGL from the queue consumer's callback
 * directly, drain it from an lv_timer instead (same pattern as elsewhere).
 */
esp_err_t net_ping_start(const char *ip_str, QueueHandle_t out_queue);
