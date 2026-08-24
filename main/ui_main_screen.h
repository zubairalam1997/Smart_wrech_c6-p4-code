#pragma once

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

/* Results screen: live + historical Open Protocol tightening results
 * (timestamp, OK/NOT OK, torque, angle) in a scrolling table. */
void ui_main_screen_show(void);

/*
 * Lazily creates (on first call) and returns the queue used to deliver
 * op_event_msg_t messages from the Open Protocol task to the UI. Shared by
 * ui_tool_screen.c (handshake wait) and ui_main_screen.c (result display).
 */
QueueHandle_t ui_main_screen_get_op_queue(void);
