#include "ui_tool_screen.h"

#include <stdio.h>
#include <stdlib.h>

#include "esp_log.h"
#include "lvgl.h"

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#include "app_state.h"
#include "wifi_manager.h"
#include "open_protocol.h"
#include "net_ping.h"
#include "ui_wifi_screen.h"
#include "ui_main_screen.h"
#include "ui_nav_bar.h"

static const char *TAG = "ui_tool_screen";

#define OP_DEFAULT_PORT 60000
#define WIFI_CONNECT_TIMEOUT_MS 10000
#define TOOL_CONNECT_TIMEOUT_MS 12000

/* Testing defaults: pre-filled so the tool IP/port screen just needs a tap
 * instead of manual entry. Remove once the deployment tool address is fixed. */
#define DEFAULT_TOOL_IP   "192.168.1.168"
#define DEFAULT_TOOL_PORT "60000"

/* Pre-filled defaults for the static IP screen, so it's also just a tap
 * unless a different address is needed. */
#define DEFAULT_STATIC_IP      "192.168.1.211"
#define DEFAULT_STATIC_NETMASK "255.255.255.0"
#define DEFAULT_STATIC_GATEWAY "192.168.1.0"

static lv_obj_t *s_status_label = NULL;
static lv_timer_t *s_wifi_wait_timer = NULL;
static TickType_t s_wifi_wait_deadline;

static lv_obj_t *s_ta_ip = NULL;
static lv_obj_t *s_ta_port = NULL;
static lv_obj_t *s_ping_result_label = NULL;
static lv_timer_t *s_ping_poll_timer = NULL;
static QueueHandle_t s_ping_queue = NULL;

static lv_obj_t *s_tool_connect_status_label = NULL;
static lv_obj_t *s_tool_connect_spinner = NULL;
static lv_timer_t *s_tool_connect_timer = NULL;
static TickType_t s_tool_connect_deadline;
static char s_tool_ip_used[64];
static uint16_t s_tool_port_used;

static lv_obj_t *s_wifi_info_status_label = NULL;
static lv_obj_t *s_wifi_info_addr_label = NULL;
static lv_timer_t *s_wifi_info_timer = NULL;

static lv_obj_t *s_ta_static_ip = NULL;
static lv_obj_t *s_ta_static_gw = NULL;
/* Remembers the last IP/gateway actually applied (within this boot session),
 * so re-opening the static IP screen pre-fills what was last used instead
 * of always resetting to the hardcoded defaults. */
static char s_last_static_ip[32] = DEFAULT_STATIC_IP;
static char s_last_static_gw[32] = DEFAULT_STATIC_GATEWAY;

static void show_wifi_timeout_prompt(const char *message);
static void show_wifi_status_screen(void);
static void show_static_ip_entry_screen(void);
static void show_tool_connecting_screen(const char *ip, uint16_t port, bool fresh_attempt);

static void swap_screen(lv_obj_t *new_scr)
{
    lv_obj_t *old_scr = lv_scr_act();
    lv_scr_load(new_scr);
    if (old_scr) {
        lv_obj_del(old_scr);
    }
}

static lv_obj_t *build_connecting_screen(const char *message)
{
    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x1E1E2E), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);

    lv_obj_t *spinner = lv_spinner_create(scr);
    lv_obj_set_size(spinner, 60, 60);
    lv_obj_align(spinner, LV_ALIGN_CENTER, 0, -40);

    s_status_label = lv_label_create(scr);
    lv_label_set_text(s_status_label, message);
    lv_obj_set_style_text_color(s_status_label, lv_color_white(), 0);
    lv_obj_set_style_text_font(s_status_label, &lv_font_montserrat_20, 0);
    lv_obj_align(s_status_label, LV_ALIGN_CENTER, 0, 40);

    return scr;
}

/* --- Waiting for WiFi to connect --- */

static void wifi_retry_btn_cb(lv_event_t *e)
{
    wifi_manager_reconnect();
    ui_tool_screen_show_connecting("Connecting to WiFi...");
}

static void wifi_list_btn_cb(lv_event_t *e)
{
    ui_wifi_screen_show_scan();
}

static void show_wifi_timeout_prompt(const char *message)
{
    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x1E1E2E), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);

    lv_obj_t *label = lv_label_create(scr);
    lv_label_set_text(label, message);
    lv_obj_set_style_text_color(label, lv_color_hex(0xE74C3C), 0);
    lv_obj_set_style_text_font(label, &lv_font_montserrat_20, 0);
    lv_obj_align(label, LV_ALIGN_CENTER, 0, -40);

    lv_obj_t *retry_btn = lv_btn_create(scr);
    lv_obj_align(retry_btn, LV_ALIGN_CENTER, -90, 30);
    lv_obj_add_event_cb(retry_btn, wifi_retry_btn_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *retry_label = lv_label_create(retry_btn);
    lv_label_set_text(retry_label, "Retry");

    lv_obj_t *list_btn = lv_btn_create(scr);
    lv_obj_align(list_btn, LV_ALIGN_CENTER, 90, 30);
    lv_obj_add_event_cb(list_btn, wifi_list_btn_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *list_label = lv_label_create(list_btn);
    lv_label_set_text(list_label, "WiFi List");

    ui_nav_bar_add(scr, LV_ALIGN_TOP_RIGHT);
    swap_screen(scr);
}

static void wifi_wait_poll_cb(lv_timer_t *timer)
{
    wifi_mgr_event_t evt;
    QueueHandle_t q = wifi_manager_get_event_queue();
    while (xQueueReceive(q, &evt, 0) == pdTRUE) {
        if (evt == WIFI_MGR_EVT_GOT_IP) {
            lv_timer_del(s_wifi_wait_timer);
            s_wifi_wait_timer = NULL;
            /* Per current instruction: just show WiFi connection status/IP
             * info for now, don't proceed to the tool IP screen or attempt
             * a tool connection. */
            show_wifi_status_screen();
            return;
        } else if (evt == WIFI_MGR_EVT_CONNECT_FAILED) {
            lv_timer_del(s_wifi_wait_timer);
            s_wifi_wait_timer = NULL;
            show_wifi_timeout_prompt("WiFi connection failed");
            return;
        }
    }

    if (xTaskGetTickCount() >= s_wifi_wait_deadline) {
        lv_timer_del(s_wifi_wait_timer);
        s_wifi_wait_timer = NULL;
        show_wifi_timeout_prompt("WiFi connection timed out");
    }
}

/* Stops this screen's poll timer whenever its root object is deleted, no
 * matter which navigation path triggered the delete - the timer would
 * otherwise keep running and eventually touch now-dangling widgets. */
static void wifi_wait_screen_delete_cb(lv_event_t *e)
{
    if (s_wifi_wait_timer) {
        lv_timer_del(s_wifi_wait_timer);
        s_wifi_wait_timer = NULL;
    }
}

/* --- WiFi status/info screen (tool connection deliberately not attempted) --- */

static void wifi_info_poll_cb(lv_timer_t *timer)
{
    wifi_mgr_event_t evt;
    QueueHandle_t q = wifi_manager_get_event_queue();
    while (xQueueReceive(q, &evt, 0) == pdTRUE) {
        switch (evt) {
        case WIFI_MGR_EVT_GOT_IP:
            lv_label_set_text_fmt(s_wifi_info_status_label, "Status: Connected (%s)",
                                   wifi_manager_get_connected_ssid());
            lv_obj_set_style_text_color(s_wifi_info_status_label, lv_color_hex(0x2ECC71), 0);
            lv_label_set_text_fmt(s_wifi_info_addr_label, "IP: %s\nGateway: %s",
                                   wifi_manager_get_ip_str(), wifi_manager_get_gateway_str());
            break;
        case WIFI_MGR_EVT_DISCONNECTED:
        case WIFI_MGR_EVT_CONNECT_FAILED:
            lv_label_set_text(s_wifi_info_status_label, "Status: Disconnected");
            lv_obj_set_style_text_color(s_wifi_info_status_label, lv_color_hex(0xE74C3C), 0);
            break;
        default:
            break;
        }
    }
}

static void use_dhcp_btn_cb(lv_event_t *e)
{
    wifi_manager_use_dhcp();
    ui_tool_screen_show_connecting("Requesting DHCP address...");
}

static void wifi_status_screen_delete_cb(lv_event_t *e)
{
    if (s_wifi_info_timer) {
        lv_timer_del(s_wifi_info_timer);
        s_wifi_info_timer = NULL;
    }
}

static void static_ip_entry_btn_cb(lv_event_t *e)
{
    show_static_ip_entry_screen();
}

static void connect_to_tool_screen_btn_cb(lv_event_t *e)
{
    if (s_wifi_info_timer) {
        lv_timer_del(s_wifi_info_timer);
        s_wifi_info_timer = NULL;
    }
    ui_tool_screen_show_ip_entry();
}

static void view_results_btn_cb(lv_event_t *e)
{
    if (s_wifi_info_timer) {
        lv_timer_del(s_wifi_info_timer);
        s_wifi_info_timer = NULL;
    }
    ui_main_screen_show();
}

static void static_ip_field_focused_cb(lv_event_t *e)
{
    lv_obj_t *kb = (lv_obj_t *)lv_event_get_user_data(e);
    lv_obj_t *ta = lv_event_get_target_obj(e);
    lv_keyboard_set_textarea(kb, ta);
}

static void static_ip_apply_cb(lv_event_t *e)
{
    const char *ip = lv_textarea_get_text(s_ta_static_ip);
    const char *gw = lv_textarea_get_text(s_ta_static_gw);
    snprintf(s_last_static_ip, sizeof(s_last_static_ip), "%s", ip);
    snprintf(s_last_static_gw, sizeof(s_last_static_gw), "%s", gw);
    /* We're already connected - this only changes IP addressing on the
     * existing link, not a WiFi reconnect, so apply and go straight back
     * to the status screen (its own poll timer picks up the resulting
     * GOT_IP and refreshes the displayed IP/gateway within ~300ms). */
    wifi_manager_set_static_ip(ip, DEFAULT_STATIC_NETMASK, gw);
    show_wifi_status_screen();
}

static void static_ip_back_cb(lv_event_t *e)
{
    show_wifi_status_screen();
}

static void show_static_ip_entry_screen(void)
{
    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x1E1E2E), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);

    lv_obj_t *title = lv_label_create(scr);
    lv_label_set_text(title, "Set Static IP");
    lv_obj_set_style_text_color(title, lv_color_white(), 0);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_20, 0);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 12);

    s_ta_static_ip = lv_textarea_create(scr);
    lv_textarea_set_one_line(s_ta_static_ip, true);
    lv_textarea_set_placeholder_text(s_ta_static_ip, "IP address");
    lv_textarea_set_text(s_ta_static_ip, s_last_static_ip);
    lv_obj_set_width(s_ta_static_ip, lv_pct(40));
    lv_obj_align(s_ta_static_ip, LV_ALIGN_TOP_LEFT, 16, 56);

    s_ta_static_gw = lv_textarea_create(scr);
    lv_textarea_set_one_line(s_ta_static_gw, true);
    lv_textarea_set_placeholder_text(s_ta_static_gw, "Gateway");
    lv_textarea_set_text(s_ta_static_gw, s_last_static_gw);
    lv_obj_set_width(s_ta_static_gw, lv_pct(40));
    lv_obj_align_to(s_ta_static_gw, s_ta_static_ip, LV_ALIGN_OUT_RIGHT_MID, 12, 0);

    lv_obj_t *back_btn = lv_btn_create(scr);
    lv_obj_align(back_btn, LV_ALIGN_TOP_LEFT, 12, 12);
    lv_obj_add_event_cb(back_btn, static_ip_back_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *back_label = lv_label_create(back_btn);
    lv_label_set_text(back_label, LV_SYMBOL_LEFT);

    lv_obj_t *apply_btn = lv_btn_create(scr);
    lv_obj_align_to(apply_btn, s_ta_static_gw, LV_ALIGN_OUT_RIGHT_MID, 12, 0);
    lv_obj_add_event_cb(apply_btn, static_ip_apply_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *apply_label = lv_label_create(apply_btn);
    lv_label_set_text(apply_label, "Apply");

    lv_obj_t *kb = lv_keyboard_create(scr);
    lv_keyboard_set_textarea(kb, s_ta_static_ip);
    lv_obj_add_event_cb(s_ta_static_ip, static_ip_field_focused_cb, LV_EVENT_FOCUSED, kb);
    lv_obj_add_event_cb(s_ta_static_gw, static_ip_field_focused_cb, LV_EVENT_FOCUSED, kb);

    ui_nav_bar_add(scr, LV_ALIGN_TOP_RIGHT);
    swap_screen(scr);
}

static void show_wifi_status_screen(void)
{
    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x1E1E2E), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);

    lv_obj_t *title = lv_label_create(scr);
    lv_label_set_text(title, "WiFi Connection");
    lv_obj_set_style_text_color(title, lv_color_white(), 0);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_24, 0);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 40);

    s_wifi_info_status_label = lv_label_create(scr);
    lv_label_set_text_fmt(s_wifi_info_status_label, "Status: Connected (%s)", wifi_manager_get_connected_ssid());
    lv_obj_set_style_text_color(s_wifi_info_status_label, lv_color_hex(0x2ECC71), 0);
    lv_obj_set_style_text_font(s_wifi_info_status_label, &lv_font_montserrat_20, 0);
    lv_obj_align(s_wifi_info_status_label, LV_ALIGN_CENTER, 0, -30);

    s_wifi_info_addr_label = lv_label_create(scr);
    lv_label_set_text_fmt(s_wifi_info_addr_label, "IP: %s\nGateway: %s%s",
                           wifi_manager_get_ip_str(), wifi_manager_get_gateway_str(),
                           wifi_manager_is_static_ip_enabled() ? "\n(static)" : "\n(DHCP)");
    lv_obj_set_style_text_color(s_wifi_info_addr_label, lv_color_hex(0xAAAAAA), 0);
    lv_obj_set_style_text_font(s_wifi_info_addr_label, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_align(s_wifi_info_addr_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_wifi_info_addr_label, LV_ALIGN_CENTER, 0, 30);

    lv_obj_t *static_ip_btn = lv_btn_create(scr);
    lv_obj_align(static_ip_btn, LV_ALIGN_BOTTOM_MID, -110, -70);
    lv_obj_add_event_cb(static_ip_btn, static_ip_entry_btn_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *static_ip_label = lv_label_create(static_ip_btn);
    lv_label_set_text(static_ip_label, "Set Static IP");

    lv_obj_t *dhcp_btn = lv_btn_create(scr);
    lv_obj_align(dhcp_btn, LV_ALIGN_BOTTOM_MID, 110, -70);
    lv_obj_add_event_cb(dhcp_btn, use_dhcp_btn_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *dhcp_label = lv_label_create(dhcp_btn);
    lv_label_set_text(dhcp_label, "Use Default (DHCP)");

    lv_obj_t *connect_tool_btn = lv_btn_create(scr);
    lv_obj_align(connect_tool_btn, LV_ALIGN_BOTTOM_MID, -100, -20);
    lv_obj_set_style_bg_color(connect_tool_btn, lv_color_hex(0x2ECC71), 0);
    lv_obj_add_event_cb(connect_tool_btn, connect_to_tool_screen_btn_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *connect_tool_label = lv_label_create(connect_tool_btn);
    lv_label_set_text(connect_tool_label, "Connect to Tool");

    lv_obj_t *view_results_btn = lv_btn_create(scr);
    lv_obj_align(view_results_btn, LV_ALIGN_BOTTOM_MID, 100, -20);
    lv_obj_add_event_cb(view_results_btn, view_results_btn_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *view_results_label = lv_label_create(view_results_btn);
    lv_label_set_text(view_results_label, "View Results");

    ui_nav_bar_add(scr, LV_ALIGN_TOP_RIGHT);
    lv_obj_add_event_cb(scr, wifi_status_screen_delete_cb, LV_EVENT_DELETE, NULL);
    swap_screen(scr);

    if (s_wifi_info_timer) {
        lv_timer_del(s_wifi_info_timer);
    }
    s_wifi_info_timer = lv_timer_create(wifi_info_poll_cb, 300, NULL);
}

void ui_tool_screen_show_wifi_status(void)
{
    show_wifi_status_screen();
}

void ui_tool_screen_show_connecting(const char *message)
{
    lv_obj_t *scr = build_connecting_screen(message);
    ui_nav_bar_add(scr, LV_ALIGN_TOP_RIGHT);
    lv_obj_add_event_cb(scr, wifi_wait_screen_delete_cb, LV_EVENT_DELETE, NULL);
    swap_screen(scr);
    s_wifi_wait_deadline = xTaskGetTickCount() + pdMS_TO_TICKS(WIFI_CONNECT_TIMEOUT_MS);
    s_wifi_wait_timer = lv_timer_create(wifi_wait_poll_cb, 200, NULL);
}

/* --- Dedicated tool-connection screen: stays up for the whole lifetime of
 * the tool connection (connecting -> connected -> error/disconnected)
 * instead of handing off to the counter/results screen. Shows the current
 * WiFi network/IP/gateway plus the tool's own connection status, with a
 * Cancel (stop trying / disconnect) and a WiFi Status (navigate away)
 * button always available. --- */

static bool s_tool_connected = false;

static void set_tool_connect_status(const char *message, bool is_error)
{
    lv_label_set_text(s_tool_connect_status_label, message);
    lv_obj_set_style_text_color(s_tool_connect_status_label,
                                 is_error ? lv_color_hex(0xE74C3C) : lv_color_white(), 0);
}

static void show_tool_connect_error(const char *message)
{
    set_tool_connect_status(message, true);
    if (s_tool_connect_spinner) {
        lv_obj_add_flag(s_tool_connect_spinner, LV_OBJ_FLAG_HIDDEN);
    }
}

static void tool_handshake_poll_cb(lv_timer_t *timer)
{
    QueueHandle_t q = ui_main_screen_get_op_queue();
    op_event_msg_t msg;
    while (xQueueReceive(q, &msg, 0) == pdTRUE) {
        if (msg.type == OP_EVT_SUBSCRIBED) {
            s_tool_connected = true;
            if (s_tool_connect_spinner) {
                lv_obj_add_flag(s_tool_connect_spinner, LV_OBJ_FLAG_HIDDEN);
            }
            lv_label_set_text_fmt(s_tool_connect_status_label, "Tool: Connected (%s:%u)",
                                   s_tool_ip_used, (unsigned)s_tool_port_used);
            lv_obj_set_style_text_color(s_tool_connect_status_label, lv_color_hex(0x2ECC71), 0);
        } else if (msg.type == OP_EVT_LINK_ERROR || msg.type == OP_EVT_DISCONNECTED) {
            s_tool_connected = false;
            open_protocol_stop();
            show_tool_connect_error("Could not reach tightening tool");
        }
    }

    if (!s_tool_connected && xTaskGetTickCount() >= s_tool_connect_deadline) {
        open_protocol_stop();
        show_tool_connect_error("Tool connection timed out (12s)");
    }
}

static void tool_connect_screen_delete_cb(lv_event_t *e)
{
    if (s_tool_connect_timer) {
        lv_timer_del(s_tool_connect_timer);
        s_tool_connect_timer = NULL;
    }
}

static void tool_connect_cancel_cb(lv_event_t *e)
{
    open_protocol_stop();
    s_tool_connected = false;
    show_tool_connect_error("Connection cancelled");
}

static void tool_connect_wifi_status_cb(lv_event_t *e)
{
    if (s_tool_connect_timer) {
        lv_timer_del(s_tool_connect_timer);
        s_tool_connect_timer = NULL;
    }
    show_wifi_status_screen();
}

/*
 * fresh_attempt=true: actually starting a new connection - shows the
 * spinner/"Connecting..." state and (re)arms the 12s timeout.
 * fresh_attempt=false: just redisplaying this screen (e.g. via the nav
 * menu's "Tool Status" entry) to show the last-known state - if we're
 * already connected, show that directly with no spinner and no timeout,
 * since re-running the connect sequence would be wrong and misleading.
 */
static void show_tool_connecting_screen(const char *ip, uint16_t port, bool fresh_attempt)
{
    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x1E1E2E), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);

    s_tool_connect_spinner = lv_spinner_create(scr);
    lv_obj_set_size(s_tool_connect_spinner, 50, 50);
    lv_obj_align(s_tool_connect_spinner, LV_ALIGN_CENTER, 0, -80);

    lv_obj_t *esp_info = lv_label_create(scr);
    lv_label_set_text_fmt(esp_info, "WiFi: %s   IP: %s   Gateway: %s",
                           wifi_manager_get_connected_ssid(),
                           wifi_manager_get_ip_str(), wifi_manager_get_gateway_str());
    lv_obj_set_style_text_color(esp_info, lv_color_hex(0xAAAAAA), 0);
    lv_obj_set_style_text_font(esp_info, &lv_font_montserrat_16, 0);
    lv_obj_align(esp_info, LV_ALIGN_CENTER, 0, -20);

    s_tool_connect_status_label = lv_label_create(scr);
    lv_obj_set_style_text_font(s_tool_connect_status_label, &lv_font_montserrat_20, 0);
    lv_obj_align(s_tool_connect_status_label, LV_ALIGN_CENTER, 0, 30);

    if (!fresh_attempt && s_tool_connected) {
        lv_obj_add_flag(s_tool_connect_spinner, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text_fmt(s_tool_connect_status_label, "Tool: Connected (%s:%u)", ip, (unsigned)port);
        lv_obj_set_style_text_color(s_tool_connect_status_label, lv_color_hex(0x2ECC71), 0);
    } else {
        lv_label_set_text_fmt(s_tool_connect_status_label, "Connecting to tool %s:%u...", ip, (unsigned)port);
        lv_obj_set_style_text_color(s_tool_connect_status_label, lv_color_white(), 0);
    }

    lv_obj_t *cancel_btn = lv_btn_create(scr);
    lv_obj_align(cancel_btn, LV_ALIGN_CENTER, -90, 100);
    lv_obj_add_event_cb(cancel_btn, tool_connect_cancel_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *cancel_label = lv_label_create(cancel_btn);
    lv_label_set_text(cancel_label, "Cancel Connection");

    lv_obj_t *wifi_status_btn = lv_btn_create(scr);
    lv_obj_align(wifi_status_btn, LV_ALIGN_CENTER, 110, 100);
    lv_obj_add_event_cb(wifi_status_btn, tool_connect_wifi_status_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *wifi_status_label = lv_label_create(wifi_status_btn);
    lv_label_set_text(wifi_status_label, "WiFi Status");

    ui_nav_bar_add(scr, LV_ALIGN_TOP_RIGHT);
    lv_obj_add_event_cb(scr, tool_connect_screen_delete_cb, LV_EVENT_DELETE, NULL);
    swap_screen(scr);

    if (fresh_attempt) {
        s_tool_connected = false;
        s_tool_connect_deadline = xTaskGetTickCount() + pdMS_TO_TICKS(TOOL_CONNECT_TIMEOUT_MS);
    }
    if (s_tool_connect_timer) {
        lv_timer_del(s_tool_connect_timer);
    }
    s_tool_connect_timer = lv_timer_create(tool_handshake_poll_cb, 100, NULL);
}

static void no_tool_yet_connect_btn_cb(lv_event_t *e)
{
    ui_tool_screen_show_ip_entry();
}

static void show_no_tool_status_screen(void)
{
    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x1E1E2E), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);

    lv_obj_t *label = lv_label_create(scr);
    lv_label_set_text(label, "No tool connection attempted yet");
    lv_obj_set_style_text_color(label, lv_color_hex(0xAAAAAA), 0);
    lv_obj_set_style_text_font(label, &lv_font_montserrat_20, 0);
    lv_obj_align(label, LV_ALIGN_CENTER, 0, -20);

    lv_obj_t *btn = lv_btn_create(scr);
    lv_obj_align(btn, LV_ALIGN_CENTER, 0, 30);
    lv_obj_add_event_cb(btn, no_tool_yet_connect_btn_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *btn_label = lv_label_create(btn);
    lv_label_set_text(btn_label, "Connect to Tool");

    ui_nav_bar_add(scr, LV_ALIGN_TOP_RIGHT);
    swap_screen(scr);
}

void ui_tool_screen_show_tool_status(void)
{
    if (s_tool_ip_used[0] == '\0') {
        show_no_tool_status_screen();
        return;
    }
    show_tool_connecting_screen(s_tool_ip_used, s_tool_port_used, false);
}

/* --- Tool IP/port entry --- */

static void field_focused_cb(lv_event_t *e)
{
    lv_obj_t *kb = (lv_obj_t *)lv_event_get_user_data(e);
    lv_obj_t *ta = lv_event_get_target_obj(e);
    lv_keyboard_set_textarea(kb, ta);
}

static void stop_ping_poll_timer(void)
{
    if (s_ping_poll_timer) {
        lv_timer_del(s_ping_poll_timer);
        s_ping_poll_timer = NULL;
    }
}

static void tool_ip_entry_screen_delete_cb(lv_event_t *e)
{
    stop_ping_poll_timer();
}

static void ping_poll_cb(lv_timer_t *timer)
{
    net_ping_result_t result;
    if (xQueueReceive(s_ping_queue, &result, 0) == pdTRUE) {
        stop_ping_poll_timer();
        if (result.received > 0) {
            lv_label_set_text_fmt(s_ping_result_label, "Ping: %lu/%lu received, avg %lu ms",
                                   (unsigned long)result.received, (unsigned long)result.transmitted,
                                   (unsigned long)result.avg_time_ms);
            lv_obj_set_style_text_color(s_ping_result_label, lv_color_hex(0x2ECC71), 0);
        } else {
            lv_label_set_text_fmt(s_ping_result_label, "Ping: 0/%lu received - unreachable",
                                   (unsigned long)result.transmitted);
            lv_obj_set_style_text_color(s_ping_result_label, lv_color_hex(0xE74C3C), 0);
        }
    }
}

static void ping_tool_btn_cb(lv_event_t *e)
{
    const char *ip = lv_textarea_get_text(s_ta_ip);

    if (!s_ping_queue) {
        s_ping_queue = xQueueCreate(1, sizeof(net_ping_result_t));
    }
    xQueueReset(s_ping_queue);

    lv_label_set_text(s_ping_result_label, "Ping: sending...");
    lv_obj_set_style_text_color(s_ping_result_label, lv_color_hex(0xAAAAAA), 0);

    if (net_ping_start(ip, s_ping_queue) != ESP_OK) {
        lv_label_set_text(s_ping_result_label, "Ping: invalid IP address");
        lv_obj_set_style_text_color(s_ping_result_label, lv_color_hex(0xE74C3C), 0);
        return;
    }

    stop_ping_poll_timer();
    s_ping_poll_timer = lv_timer_create(ping_poll_cb, 300, NULL);
}

static void start_tool_connection(const char *ip, int port)
{
    QueueHandle_t q = ui_main_screen_get_op_queue();
    xQueueReset(q);
    esp_err_t err = open_protocol_start(ip, (uint16_t)port, q);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "open_protocol_start failed: %d", err);
        return;
    }

    snprintf(s_tool_ip_used, sizeof(s_tool_ip_used), "%s", ip);
    s_tool_port_used = (uint16_t)port;
    show_tool_connecting_screen(s_tool_ip_used, s_tool_port_used, true);
}

static void connect_to_tool_cb(lv_event_t *e)
{
    const char *ip = lv_textarea_get_text(s_ta_ip);
    const char *port_str = lv_textarea_get_text(s_ta_port);
    int port = atoi(port_str);
    if (port <= 0 || port > 65535) {
        port = OP_DEFAULT_PORT;
    }

    stop_ping_poll_timer();
    start_tool_connection(ip, port);
}

void ui_tool_screen_show_ip_entry(void)
{
    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x1E1E2E), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);

    lv_obj_t *title = lv_label_create(scr);
    lv_label_set_text(title, "Enter Torque Tool Address");
    lv_obj_set_style_text_color(title, lv_color_white(), 0);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_20, 0);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 12);

    s_ta_ip = lv_textarea_create(scr);
    lv_textarea_set_one_line(s_ta_ip, true);
    lv_textarea_set_placeholder_text(s_ta_ip, "Tool IP address");
    lv_textarea_set_text(s_ta_ip, DEFAULT_TOOL_IP);
    lv_obj_set_width(s_ta_ip, lv_pct(40));
    lv_obj_align(s_ta_ip, LV_ALIGN_TOP_LEFT, 16, 56);

    s_ta_port = lv_textarea_create(scr);
    lv_textarea_set_one_line(s_ta_port, true);
    lv_textarea_set_text(s_ta_port, DEFAULT_TOOL_PORT);
    lv_obj_set_width(s_ta_port, lv_pct(18));
    lv_obj_align_to(s_ta_port, s_ta_ip, LV_ALIGN_OUT_RIGHT_MID, 8, 0);

    lv_obj_t *ping_btn = lv_btn_create(scr);
    lv_obj_align_to(ping_btn, s_ta_port, LV_ALIGN_OUT_RIGHT_MID, 8, 0);
    lv_obj_add_event_cb(ping_btn, ping_tool_btn_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *ping_label = lv_label_create(ping_btn);
    lv_label_set_text(ping_label, "Ping");

    lv_obj_t *connect_btn = lv_btn_create(scr);
    lv_obj_align_to(connect_btn, ping_btn, LV_ALIGN_OUT_RIGHT_MID, 8, 0);
    lv_obj_add_event_cb(connect_btn, connect_to_tool_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *connect_label = lv_label_create(connect_btn);
    lv_label_set_text(connect_label, "Connect to Tool");

    s_ping_result_label = lv_label_create(scr);
    lv_label_set_text(s_ping_result_label, "Ping: not tested yet");
    lv_obj_set_style_text_color(s_ping_result_label, lv_color_hex(0xAAAAAA), 0);
    lv_obj_set_style_text_font(s_ping_result_label, &lv_font_montserrat_16, 0);
    lv_obj_align_to(s_ping_result_label, s_ta_ip, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 16);

    lv_obj_t *kb = lv_keyboard_create(scr);
    lv_keyboard_set_textarea(kb, s_ta_ip);
    lv_obj_add_event_cb(s_ta_ip, field_focused_cb, LV_EVENT_FOCUSED, kb);
    lv_obj_add_event_cb(s_ta_port, field_focused_cb, LV_EVENT_FOCUSED, kb);

    ui_nav_bar_add(scr, LV_ALIGN_TOP_RIGHT);
    lv_obj_add_event_cb(scr, tool_ip_entry_screen_delete_cb, LV_EVENT_DELETE, NULL);
    stop_ping_poll_timer();
    swap_screen(scr);
}
