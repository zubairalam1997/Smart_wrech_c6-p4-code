#pragma once

#include <stdint.h>
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "app_state.h"

/*
 * Spawns a FreeRTOS task that connects to the torque tool as a TCP client,
 * performs the Open Protocol MID 0001/0002 handshake, subscribes to
 * tightening results via MID 0060, and pushes op_event_msg_t onto
 * out_queue as they occur. The task never touches LVGL - the caller is
 * expected to drain out_queue from an lv_timer instead of a raw callback,
 * since this task's recv loop can block and must not be stalled by the
 * LVGL lock.
 */
esp_err_t open_protocol_start(const char *tool_ip, uint16_t port, QueueHandle_t out_queue);

/* Signals the task to disconnect and exit. Returns immediately (async). */
void open_protocol_stop(void);
