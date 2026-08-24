/*
 * Shared data-transfer structs/enums used across wifi_manager, open_protocol,
 * and the UI screen modules. Header-only to avoid circular includes.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_wifi_types.h"

#define WIFI_MGR_MAX_APS 30

typedef struct {
    char ssid[33];
    int8_t rssi;
    wifi_auth_mode_t authmode;
} wifi_ap_info_t;

typedef enum {
    WIFI_MGR_EVT_SCAN_DONE,
    WIFI_MGR_EVT_CONNECTED,
    WIFI_MGR_EVT_GOT_IP,
    WIFI_MGR_EVT_CONNECT_FAILED,
    WIFI_MGR_EVT_DISCONNECTED,
} wifi_mgr_event_t;

typedef struct {
    bool ok;               /* Tightening status: true = OK, false = NOT OK */
    float torque_value;    /* Nm */
    float angle_value;     /* degrees */
    char timestamp[20];    /* as transmitted by the tool, e.g. "YYYY-MM-DD:HH:MM:SS" */
} op_tightening_result_t;

typedef enum {
    OP_EVT_LINK_UP,       /* MID 0002 ack received after MID 0001 */
    OP_EVT_LINK_ERROR,    /* MID 0004 command error, or socket error */
    OP_EVT_SUBSCRIBED,    /* ack received after MID 0060 subscribe request */
    OP_EVT_RESULT,        /* new result available, see .result */
    OP_EVT_DISCONNECTED,
} op_event_t;

typedef struct {
    op_event_t type;
    op_tightening_result_t result; /* valid only when type == OP_EVT_RESULT */
} op_event_msg_t;
