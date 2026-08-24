#include "ui_main_screen.h"

#include <stdio.h>

#include "lvgl.h"

#include "app_state.h"
#include "wifi_manager.h"
#include "ui_nav_bar.h"

#define RESULTS_HISTORY_MAX 10

/* Newest entry at index 0. Kept in RAM only for this boot session - no
 * on-device storage, matching the rest of the firmware. */
static op_tightening_result_t s_history[RESULTS_HISTORY_MAX];
static int s_history_count = 0;
static int s_ok_count = 0;
static int s_nok_count = 0;

static lv_obj_t *s_table = NULL;
static lv_obj_t *s_tally_label = NULL;
static lv_obj_t *s_wifi_status_label = NULL;
static lv_obj_t *s_tool_status_label = NULL;

static QueueHandle_t s_op_queue = NULL;
static lv_timer_t *s_result_timer = NULL;

QueueHandle_t ui_main_screen_get_op_queue(void)
{
    if (s_op_queue == NULL) {
        s_op_queue = xQueueCreate(8, sizeof(op_event_msg_t));
    }
    return s_op_queue;
}

static void refresh_table(void)
{
    if (!s_table) {
        return;
    }
    char buf[16];
    for (int i = 0; i < s_history_count; i++) {
        const op_tightening_result_t *r = &s_history[i];
        lv_table_set_cell_value(s_table, i + 1, 0, r->timestamp);
        lv_table_set_cell_value(s_table, i + 1, 1, r->ok ? "OK" : "NOT OK");
        snprintf(buf, sizeof(buf), "%.2f", r->torque_value);
        lv_table_set_cell_value(s_table, i + 1, 2, buf);
        snprintf(buf, sizeof(buf), "%.1f", r->angle_value);
        lv_table_set_cell_value(s_table, i + 1, 3, buf);
    }
}

static void apply_result(const op_tightening_result_t *r)
{
    /* Shift older entries down one slot, dropping the oldest once the
     * history is full, so the newest result is always at index 0. */
    int shift_from = (s_history_count < RESULTS_HISTORY_MAX) ? s_history_count : RESULTS_HISTORY_MAX - 1;
    for (int i = shift_from; i > 0; i--) {
        s_history[i] = s_history[i - 1];
    }
    s_history[0] = *r;
    if (s_history_count < RESULTS_HISTORY_MAX) {
        s_history_count++;
    }

    if (r->ok) {
        s_ok_count++;
    } else {
        s_nok_count++;
    }
    if (s_tally_label) {
        lv_label_set_text_fmt(s_tally_label, "OK: %d   NOT OK: %d", s_ok_count, s_nok_count);
    }

    refresh_table();
}

static void result_poll_cb(lv_timer_t *timer)
{
    op_event_msg_t msg;
    while (xQueueReceive(s_op_queue, &msg, 0) == pdTRUE) {
        switch (msg.type) {
        case OP_EVT_RESULT:
            apply_result(&msg.result);
            break;
        case OP_EVT_LINK_UP:
        case OP_EVT_SUBSCRIBED:
            lv_label_set_text(s_tool_status_label, "Tool: Linked");
            break;
        case OP_EVT_LINK_ERROR:
        case OP_EVT_DISCONNECTED:
            lv_label_set_text(s_tool_status_label, "Tool: Disconnected");
            break;
        }
    }

    wifi_mgr_event_t wevt;
    QueueHandle_t wq = wifi_manager_get_event_queue();
    while (xQueueReceive(wq, &wevt, 0) == pdTRUE) {
        switch (wevt) {
        case WIFI_MGR_EVT_GOT_IP:
            lv_label_set_text_fmt(s_wifi_status_label, "WiFi: Connected (%s)", wifi_manager_get_connected_ssid());
            break;
        case WIFI_MGR_EVT_DISCONNECTED:
        case WIFI_MGR_EVT_CONNECT_FAILED:
            lv_label_set_text(s_wifi_status_label, "WiFi: Disconnected");
            break;
        default:
            break;
        }
    }
}

static void results_screen_delete_cb(lv_event_t *e)
{
    if (s_result_timer) {
        lv_timer_del(s_result_timer);
        s_result_timer = NULL;
    }
}

void ui_main_screen_show(void)
{
    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x1E1E2E), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);

    lv_obj_t *title = lv_label_create(scr);
    lv_label_set_text(title, "Tightening Results");
    lv_obj_set_style_text_color(title, lv_color_white(), 0);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_24, 0);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 12);

    /* Connection status, top-left */
    s_wifi_status_label = lv_label_create(scr);
    lv_label_set_text_fmt(s_wifi_status_label, "WiFi: Connected (%s)", wifi_manager_get_connected_ssid());
    lv_obj_set_style_text_color(s_wifi_status_label, lv_color_hex(0xAAAAAA), 0);
    lv_obj_align(s_wifi_status_label, LV_ALIGN_TOP_LEFT, 12, 14);

    s_tool_status_label = lv_label_create(scr);
    lv_label_set_text(s_tool_status_label, "Tool: Linked");
    lv_obj_set_style_text_color(s_tool_status_label, lv_color_hex(0xAAAAAA), 0);
    lv_obj_align(s_tool_status_label, LV_ALIGN_TOP_LEFT, 12, 34);

    s_tally_label = lv_label_create(scr);
    lv_label_set_text_fmt(s_tally_label, "OK: %d   NOT OK: %d", s_ok_count, s_nok_count);
    lv_obj_set_style_text_color(s_tally_label, lv_color_white(), 0);
    lv_obj_set_style_text_font(s_tally_label, &lv_font_montserrat_20, 0);
    lv_obj_align(s_tally_label, LV_ALIGN_TOP_MID, 0, 44);

    s_table = lv_table_create(scr);
    lv_table_set_column_count(s_table, 4);
    lv_table_set_column_width(s_table, 0, 300);
    lv_table_set_column_width(s_table, 1, 140);
    lv_table_set_column_width(s_table, 2, 190);
    lv_table_set_column_width(s_table, 3, 190);
    lv_table_set_cell_value(s_table, 0, 0, "Timestamp");
    lv_table_set_cell_value(s_table, 0, 1, "Status");
    lv_table_set_cell_value(s_table, 0, 2, "Torque (Nm)");
    lv_table_set_cell_value(s_table, 0, 3, "Angle (deg)");
    lv_obj_set_size(s_table, lv_pct(95), lv_pct(72));
    lv_obj_align(s_table, LV_ALIGN_BOTTOM_MID, 0, -12);
    refresh_table();

    ui_nav_bar_add(scr, LV_ALIGN_TOP_RIGHT);
    lv_obj_add_event_cb(scr, results_screen_delete_cb, LV_EVENT_DELETE, NULL);

    lv_obj_t *old_scr = lv_scr_act();
    lv_scr_load(scr);
    if (old_scr) {
        lv_obj_del(old_scr);
    }

    ui_main_screen_get_op_queue();
    if (s_result_timer == NULL) {
        s_result_timer = lv_timer_create(result_poll_cb, 100, NULL);
    }
}
