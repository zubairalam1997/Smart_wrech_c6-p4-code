#include "open_protocol.h"

#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>

#include "freertos/task.h"
#include "esp_log.h"

#include "lwip/sockets.h"
#include "lwip/netdb.h"

static const char *TAG = "open_protocol";

#define OP_HEADER_LEN 20
#define OP_PAYLOAD_BUF_SIZE 512
#define OP_RECV_TIMEOUT_SEC 3
#define OP_HANDSHAKE_TIMEOUT_MS 10000
#define OP_RETRY_BACKOFF_MS 3000
#define OP_KEEPALIVE_INTERVAL_MS 10000

/* Open Protocol MIDs actually used by this client (see reference table). */
#define OP_MID_COMMUNICATION_START             1  /* PC -> Tool */
#define OP_MID_COMMUNICATION_START_ACK         2  /* Tool -> PC, specific ack for MID 0001 */
#define OP_MID_COMMUNICATION_STOP              3  /* PC -> Tool */
#define OP_MID_COMMAND_ERROR                   4  /* Tool -> PC, generic reject for any PC command */
#define OP_MID_COMMAND_ACCEPTED                5  /* Tool -> PC, generic accept for any PC command */
#define OP_MID_LAST_TIGHTENING_SUBSCRIBE      60  /* PC -> Tool */
#define OP_MID_LAST_TIGHTENING_RESULT         61  /* Tool -> PC, pushed after each tightening */
#define OP_MID_LAST_TIGHTENING_ACK            62  /* PC -> Tool, ack of MID 0061 */
#define OP_MID_LAST_TIGHTENING_UNSUBSCRIBE    63  /* PC -> Tool */
#define OP_MID_KEEP_ALIVE                   9999  /* PC -> Tool, periodic while subscribed */

typedef struct {
    int length;
    int mid;
    int revision;
    char no_ack_flag;
    int station_id;
    int spindle_id;
    char spindle_status;
} op_header_t;

/*
 * Offsets into the MID 0061 (Last Tightening Result Data) payload, for
 * Durofix RI20130 WiFi tightening tools. Reverse-engineered from a real
 * Wireshark capture of the Durofix desktop app talking to this exact tool
 * model, and cross-checked against the app's own displayed values (see the
 * companion FastAPI reference client at D:\React\OpenProtocolDashboard,
 * app/open_protocol_client.py). If a different tool model is used, verify
 * against its own Open Protocol Application Interface Description and
 * adjust ONLY the values below - nothing else in this file should change.
 *
 * Torque/angle scaling (e.g. whether "001250" means 12.50) is NOT yet
 * confirmed - every capture so far had a NOT OK result with zero values.
 * We therefore report the raw digit value unscaled; once a real OK result
 * with non-zero torque is seen, compare the raw digits against what the
 * Durofix app displays for that same result to confirm decimal scaling.
 */
typedef struct {
    int torque_status_offset;                     /* 1 char: '1' = OK, '0' = NOT OK */
    int torque_value_offset, torque_value_len;     /* ASCII digits, scaling unconfirmed - see above */
    int angle_value_offset, angle_value_len;       /* ASCII digits, scaling unconfirmed - see above */
    int timestamp_offset, timestamp_len;           /* ASCII text, format YYYY-MM-DD:HH:MM:SS */
} op_mid0061_offsets_t;

static const op_mid0061_offsets_t OP_MID0061_OFFSETS_REV1 = {
    .torque_status_offset = 87,
    .torque_value_offset  = 120, .torque_value_len = 6,
    .angle_value_offset   = 149, .angle_value_len  = 5,
    .timestamp_offset     = 156, .timestamp_len    = 19,
};

static TaskHandle_t s_op_task_handle = NULL;
static QueueHandle_t s_out_queue = NULL;
static char s_tool_ip[64];
static uint16_t s_tool_port;
static volatile bool s_stop_requested = false;

static void post_event(op_event_t type)
{
    if (s_out_queue) {
        op_event_msg_t msg = { .type = type };
        xQueueSend(s_out_queue, &msg, 0);
    }
}

static void post_result(const op_tightening_result_t *result)
{
    if (s_out_queue) {
        op_event_msg_t msg = { .type = OP_EVT_RESULT, .result = *result };
        xQueueSend(s_out_queue, &msg, 0);
    }
}

static void stoppable_delay_ms(int ms)
{
    int waited = 0;
    while (waited < ms && !s_stop_requested) {
        int chunk = (ms - waited < 250) ? (ms - waited) : 250;
        vTaskDelay(pdMS_TO_TICKS(chunk));
        waited += chunk;
    }
}

/*
 * Reads exactly `len` bytes, looping over recv() to handle partial TCP
 * reads. If allow_initial_timeout is true and no bytes have arrived yet
 * when the socket's SO_RCVTIMEO expires, returns ESP_ERR_TIMEOUT (meaning
 * "no message pending, that's fine, try again"). Once any bytes have been
 * consumed for this call, a timeout is treated as a stalled/broken
 * connection (ESP_FAIL), since returning early here would desync framing
 * for every message that follows.
 */
static esp_err_t recv_all(int sock, void *buf, size_t len, bool allow_initial_timeout)
{
    uint8_t *p = buf;
    size_t got = 0;
    while (got < len) {
        int r = recv(sock, p + got, len - got, 0);
        if (r > 0) {
            got += r;
            continue;
        }
        if (r == 0) {
            return ESP_FAIL; /* peer closed */
        }
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            if (allow_initial_timeout && got == 0) {
                return ESP_ERR_TIMEOUT;
            }
            if (s_stop_requested) {
                return ESP_FAIL;
            }
            continue;
        }
        return ESP_FAIL;
    }
    return ESP_OK;
}

static esp_err_t op_send_mid(int sock, int mid, int revision, const uint8_t *data, int data_len)
{
    char header[OP_HEADER_LEN + 1];
    int total_len = OP_HEADER_LEN + data_len; /* Length field excludes the trailing NUL terminator */
    /* Station "01", no-ack flag ' ' (reliable mode) - matches the exact
     * header fields confirmed working against this tool model. */
    int n = snprintf(header, sizeof(header), "%04d%04d%03d%c%2s%2s%c%3s",
                      total_len, mid, revision, ' ', "01", "  ", ' ', "   ");
    if (n != OP_HEADER_LEN) {
        ESP_LOGE(TAG, "internal error building MID %d header (len %d)", mid, n);
        return ESP_FAIL;
    }

    if (send(sock, header, OP_HEADER_LEN, 0) != OP_HEADER_LEN) {
        return ESP_FAIL;
    }
    if (data_len > 0 && send(sock, data, data_len, 0) != data_len) {
        return ESP_FAIL;
    }
    uint8_t nul = 0;
    if (send(sock, &nul, 1, 0) != 1) {
        return ESP_FAIL;
    }
    return ESP_OK;
}

static esp_err_t op_recv_message(int sock, op_header_t *hdr_out, uint8_t *payload_buf,
                                  int payload_buf_size, int *payload_len_out)
{
    char header_buf[OP_HEADER_LEN];
    esp_err_t err = recv_all(sock, header_buf, sizeof(header_buf), true);
    if (err != ESP_OK) {
        return err;
    }

    char field[8];
    memcpy(field, header_buf, 4); field[4] = '\0';
    hdr_out->length = atoi(field);
    memcpy(field, header_buf + 4, 4); field[4] = '\0';
    hdr_out->mid = atoi(field);
    memcpy(field, header_buf + 8, 3); field[3] = '\0';
    hdr_out->revision = atoi(field);
    hdr_out->no_ack_flag = header_buf[11];
    memcpy(field, header_buf + 12, 2); field[2] = '\0';
    hdr_out->station_id = atoi(field);
    memcpy(field, header_buf + 14, 2); field[2] = '\0';
    hdr_out->spindle_id = atoi(field);
    hdr_out->spindle_status = header_buf[16];

    int data_len = hdr_out->length - OP_HEADER_LEN;
    if (data_len < 0) {
        data_len = 0;
    }
    if (data_len > payload_buf_size - 1) {
        ESP_LOGW(TAG, "MID %d payload (%d bytes) exceeds buffer, truncating", hdr_out->mid, data_len);
        data_len = payload_buf_size - 1;
    }

    if (data_len > 0) {
        err = recv_all(sock, payload_buf, data_len, false);
        if (err != ESP_OK) {
            return err;
        }
    }
    payload_buf[data_len] = '\0';

    uint8_t nul;
    err = recv_all(sock, &nul, 1, false); /* trailing message terminator */
    if (err != ESP_OK) {
        return err;
    }

    *payload_len_out = data_len;
    return ESP_OK;
}

static op_tightening_result_t op_parse_mid0061(const uint8_t *payload, int payload_len)
{
    op_tightening_result_t r = { 0 };
    const op_mid0061_offsets_t *off = &OP_MID0061_OFFSETS_REV1;
    char field[24];

    if (off->torque_status_offset < payload_len) {
        r.ok = (payload[off->torque_status_offset] == '1');
    }

    if (off->torque_value_offset + off->torque_value_len <= payload_len) {
        memcpy(field, payload + off->torque_value_offset, off->torque_value_len);
        field[off->torque_value_len] = '\0';
        r.torque_value = atof(field); /* scaling unconfirmed - see offset table comment above */
    }

    if (off->angle_value_offset + off->angle_value_len <= payload_len) {
        memcpy(field, payload + off->angle_value_offset, off->angle_value_len);
        field[off->angle_value_len] = '\0';
        r.angle_value = atof(field);
    }

    if (off->timestamp_offset + off->timestamp_len <= payload_len) {
        int len = off->timestamp_len;
        if (len > (int)sizeof(r.timestamp) - 1) {
            len = sizeof(r.timestamp) - 1;
        }
        memcpy(r.timestamp, payload + off->timestamp_offset, len);
        r.timestamp[len] = '\0';
    }

    return r;
}

static void op_task(void *pv)
{
    uint8_t payload[OP_PAYLOAD_BUF_SIZE];

    while (!s_stop_requested) {
        int sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (sock < 0) {
            ESP_LOGE(TAG, "socket() failed: errno %d", errno);
            stoppable_delay_ms(OP_RETRY_BACKOFF_MS);
            continue;
        }

        struct timeval tv = { .tv_sec = OP_RECV_TIMEOUT_SEC, .tv_usec = 0 };
        setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

        struct sockaddr_in dest = { 0 };
        dest.sin_family = AF_INET;
        dest.sin_port = htons(s_tool_port);
        inet_pton(AF_INET, s_tool_ip, &dest.sin_addr);

        ESP_LOGI(TAG, "Connecting to tool %s:%d", s_tool_ip, s_tool_port);
        if (connect(sock, (struct sockaddr *)&dest, sizeof(dest)) != 0) {
            ESP_LOGW(TAG, "connect() failed: errno %d", errno);
            close(sock);
            post_event(OP_EVT_LINK_ERROR);
            stoppable_delay_ms(OP_RETRY_BACKOFF_MS);
            continue;
        }

        /* This tool requires revision "003" specifically on MID 0001 - the
         * spec-default "001" is silently ignored (no reply at all). */
        if (op_send_mid(sock, OP_MID_COMMUNICATION_START, 3, NULL, 0) != ESP_OK) {
            ESP_LOGW(TAG, "failed to send MID 0001");
            close(sock);
            post_event(OP_EVT_LINK_ERROR);
            stoppable_delay_ms(OP_RETRY_BACKOFF_MS);
            continue;
        }

        op_header_t hdr;
        int plen;
        bool handshake_ok = false;
        TickType_t deadline = xTaskGetTickCount() + pdMS_TO_TICKS(OP_HANDSHAKE_TIMEOUT_MS);
        while (!s_stop_requested && xTaskGetTickCount() < deadline) {
            esp_err_t err = op_recv_message(sock, &hdr, payload, sizeof(payload), &plen);
            if (err == ESP_ERR_TIMEOUT) {
                continue;
            }
            if (err != ESP_OK) {
                break;
            }
            if (hdr.mid == OP_MID_COMMUNICATION_START_ACK) {
                handshake_ok = true;
                break;
            }
            if (hdr.mid == OP_MID_COMMAND_ERROR) {
                ESP_LOGE(TAG, "Tool returned command error (MID 0004) on communication start");
                break;
            }
            /* unrelated MID received before the ack - ignore and keep waiting */
        }

        if (!handshake_ok) {
            /* A timeout here looks identical to a rejection: most tools only
             * accept one Open Protocol session at a time, so if another
             * client (e.g. a desktop app) already has this tool's session
             * open, the TCP connect succeeds but no reply ever comes. */
            ESP_LOGW(TAG, "No MID 0002 reply - check the port number and whether "
                          "another client already holds this tool's session open");
            close(sock);
            post_event(OP_EVT_LINK_ERROR);
            stoppable_delay_ms(OP_RETRY_BACKOFF_MS);
            continue;
        }

        ESP_LOGI(TAG, "Open Protocol link up (MID 0002 received)");
        post_event(OP_EVT_LINK_UP);

        if (op_send_mid(sock, OP_MID_LAST_TIGHTENING_SUBSCRIBE, 1, NULL, 0) != ESP_OK) {
            ESP_LOGW(TAG, "failed to send MID 0060 subscribe request");
            close(sock);
            post_event(OP_EVT_LINK_ERROR);
            stoppable_delay_ms(OP_RETRY_BACKOFF_MS);
            continue;
        }

        /* This tool does NOT send a separate "subscribe accepted" reply to
         * MID 0060 (unlike the generic MID 0005/0004 accept/reject most
         * commands get) - it just starts pushing MID 0061 results directly.
         * Waiting for an ack here would wait forever, so treat the send
         * itself as success and go straight into the listen loop. */
        ESP_LOGI(TAG, "Sent subscribe request (MID 0060). Listening for results "
                      "(this tool doesn't ack subscribe separately - that's normal).");
        post_event(OP_EVT_SUBSCRIBED);

        TickType_t last_keepalive = xTaskGetTickCount();
        while (!s_stop_requested) {
            esp_err_t err = op_recv_message(sock, &hdr, payload, sizeof(payload), &plen);
            if (err == ESP_ERR_TIMEOUT) {
                if ((xTaskGetTickCount() - last_keepalive) >= pdMS_TO_TICKS(OP_KEEPALIVE_INTERVAL_MS)) {
                    if (op_send_mid(sock, OP_MID_KEEP_ALIVE, 1, NULL, 0) != ESP_OK) {
                        ESP_LOGW(TAG, "keep-alive send failed");
                        break;
                    }
                    last_keepalive = xTaskGetTickCount();
                }
                continue;
            }
            if (err != ESP_OK) {
                ESP_LOGW(TAG, "connection to tool lost");
                break;
            }
            if (hdr.mid == OP_MID_LAST_TIGHTENING_RESULT) {
                op_tightening_result_t result = op_parse_mid0061(payload, plen);
                ESP_LOGI(TAG, "Tightening result: %s  torque=%.2f  angle=%.1f  ts=%s",
                         result.ok ? "OK" : "NOT OK", result.torque_value, result.angle_value, result.timestamp);
                post_result(&result);
                op_send_mid(sock, OP_MID_LAST_TIGHTENING_ACK, 1, NULL, 0);
            } else if (hdr.mid == OP_MID_COMMAND_ERROR) {
                ESP_LOGW(TAG, "Tool returned command error (MID 0004)");
            } else if (hdr.mid == OP_MID_KEEP_ALIVE) {
                ESP_LOGD(TAG, "Received keep-alive from tool, echoing back");
                op_send_mid(sock, OP_MID_KEEP_ALIVE, 1, NULL, 0);
                last_keepalive = xTaskGetTickCount();
            }
        }

        /* Graceful teardown: unsubscribe and stop communication before
         * closing the socket. Best-effort - we're tearing down regardless. */
        op_send_mid(sock, OP_MID_LAST_TIGHTENING_UNSUBSCRIBE, 1, NULL, 0);
        op_send_mid(sock, OP_MID_COMMUNICATION_STOP, 1, NULL, 0);
        close(sock);
        post_event(OP_EVT_DISCONNECTED);
        if (!s_stop_requested) {
            stoppable_delay_ms(OP_RETRY_BACKOFF_MS);
        }
    }

    s_op_task_handle = NULL;
    vTaskDelete(NULL);
}

esp_err_t open_protocol_start(const char *tool_ip, uint16_t port, QueueHandle_t out_queue)
{
    if (s_op_task_handle != NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    snprintf(s_tool_ip, sizeof(s_tool_ip), "%s", tool_ip);
    s_tool_port = port;
    s_out_queue = out_queue;
    s_stop_requested = false;

    BaseType_t ok = xTaskCreate(op_task, "open_protocol", 4096, NULL, 5, &s_op_task_handle);
    return ok == pdPASS ? ESP_OK : ESP_FAIL;
}

void open_protocol_stop(void)
{
    s_stop_requested = true;
}
