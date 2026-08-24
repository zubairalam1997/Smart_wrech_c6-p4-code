#include "ui_wifi_screen.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "lvgl.h"

#include "app_state.h"
#include "wifi_manager.h"
#include "ui_tool_screen.h"
#include "ui_nav_bar.h"

static const char *TAG = "ui_wifi_screen";

static lv_obj_t *s_list = NULL;
static lv_obj_t *s_ta_password = NULL;
static char s_selected_ssid[33];
static lv_timer_t *s_scan_timer = NULL;

static void stop_scan_timer(void)
{
    if (s_scan_timer) {
        lv_timer_del(s_scan_timer);
        s_scan_timer = NULL;
    }
}

static void ap_row_delete_cb(lv_event_t *e)
{
    lv_obj_t *btn = lv_event_get_target_obj(e);
    void *ap_copy = lv_obj_get_user_data(btn);
    free(ap_copy);
}

static void ap_row_clicked_cb(lv_event_t *e)
{
    lv_obj_t *btn = lv_event_get_target_obj(e);
    wifi_ap_info_t *ap = (wifi_ap_info_t *)lv_obj_get_user_data(btn);
    if (!ap) {
        return;
    }

    stop_scan_timer();
    if (ap->authmode == WIFI_AUTH_OPEN) {
        ESP_LOGI(TAG, "Connecting to open network '%s'", ap->ssid);
        wifi_manager_connect(ap->ssid, NULL);
        ui_tool_screen_show_connecting("Connecting to WiFi...");
    } else {
        ui_wifi_screen_show_password(ap->ssid);
    }
}

static void refresh_scan_list(void)
{
    if (!s_list) {
        return;
    }
    lv_obj_clean(s_list);

    wifi_ap_info_t aps[WIFI_MGR_MAX_APS];
    int count = wifi_manager_get_scan_results(aps, WIFI_MGR_MAX_APS);

    if (count == 0) {
        lv_list_add_text(s_list, "No networks found");
        return;
    }

    for (int i = 0; i < count; i++) {
        bool secured = (aps[i].authmode != WIFI_AUTH_OPEN);
        char row_text[80];
        snprintf(row_text, sizeof(row_text), "%.32s%s   %d dBm",
                 aps[i].ssid, secured ? "  (secured)" : "", aps[i].rssi);

        lv_obj_t *btn = lv_list_add_button(s_list, LV_SYMBOL_WIFI, row_text);

        wifi_ap_info_t *ap_copy = malloc(sizeof(wifi_ap_info_t));
        *ap_copy = aps[i];
        lv_obj_set_user_data(btn, ap_copy);
        lv_obj_add_event_cb(btn, ap_row_clicked_cb, LV_EVENT_CLICKED, NULL);
        lv_obj_add_event_cb(btn, ap_row_delete_cb, LV_EVENT_DELETE, NULL);
    }
}

static void scan_poll_cb(lv_timer_t *timer)
{
    wifi_mgr_event_t evt;
    QueueHandle_t q = wifi_manager_get_event_queue();
    while (xQueueReceive(q, &evt, 0) == pdTRUE) {
        if (evt == WIFI_MGR_EVT_SCAN_DONE) {
            refresh_scan_list();
        }
    }
}

static void refresh_btn_cb(lv_event_t *e)
{
    wifi_manager_start_scan();
}

/* Stops this screen's poll timer whenever its root object is deleted, no
 * matter which navigation path (a screen-specific button or the generic
 * nav bar) triggered the delete - the timer would otherwise keep running
 * and eventually touch now-dangling widget pointers. */
static void scan_screen_delete_cb(lv_event_t *e)
{
    stop_scan_timer();
}

static void swap_screen(lv_obj_t *new_scr)
{
    lv_obj_t *old_scr = lv_scr_act();
    lv_scr_load(new_scr);
    if (old_scr) {
        lv_obj_del(old_scr);
    }
}

void ui_wifi_screen_show_scan(void)
{
    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x1E1E2E), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);

    lv_obj_t *title = lv_label_create(scr);
    lv_label_set_text(title, "Select WiFi Network");
    lv_obj_set_style_text_color(title, lv_color_white(), 0);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_24, 0);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 16);

    lv_obj_t *refresh_btn = lv_btn_create(scr);
    lv_obj_align(refresh_btn, LV_ALIGN_TOP_RIGHT, -16, 12);
    lv_obj_add_event_cb(refresh_btn, refresh_btn_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *refresh_label = lv_label_create(refresh_btn);
    lv_label_set_text(refresh_label, LV_SYMBOL_REFRESH " Rescan");

    s_list = lv_list_create(scr);
    lv_obj_set_size(s_list, lv_pct(90), lv_pct(75));
    lv_obj_align(s_list, LV_ALIGN_BOTTOM_MID, 0, -16);

    /* Rescan already occupies the top-right corner here, so the nav menu
     * icon goes top-left instead. */
    ui_nav_bar_add(scr, LV_ALIGN_TOP_LEFT);
    lv_obj_add_event_cb(scr, scan_screen_delete_cb, LV_EVENT_DELETE, NULL);
    swap_screen(scr);

    stop_scan_timer();
    s_scan_timer = lv_timer_create(scan_poll_cb, 200, NULL);
    wifi_manager_start_scan();
}

static void kb_connect_btn_cb(lv_event_t *e)
{
    const char *password = lv_textarea_get_text(s_ta_password);
    ESP_LOGI(TAG, "Connecting to '%s'", s_selected_ssid);
    wifi_manager_connect(s_selected_ssid, password);
    ui_tool_screen_show_connecting("Connecting to WiFi...");
}

static void kb_back_btn_cb(lv_event_t *e)
{
    ui_wifi_screen_show_scan();
}

void ui_wifi_screen_show_password(const char *ssid)
{
    snprintf(s_selected_ssid, sizeof(s_selected_ssid), "%s", ssid);

    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x1E1E2E), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);

    char title_text[48];
    snprintf(title_text, sizeof(title_text), "Password for %s", ssid);
    lv_obj_t *title = lv_label_create(scr);
    lv_label_set_text(title, title_text);
    lv_obj_set_style_text_color(title, lv_color_white(), 0);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_20, 0);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 12);

    s_ta_password = lv_textarea_create(scr);
    lv_textarea_set_password_mode(s_ta_password, true);
    lv_textarea_set_one_line(s_ta_password, true);
    lv_textarea_set_placeholder_text(s_ta_password, "Password");
    lv_obj_set_width(s_ta_password, lv_pct(60));
    lv_obj_align(s_ta_password, LV_ALIGN_TOP_MID, -60, 56);

    lv_obj_t *connect_btn = lv_btn_create(scr);
    lv_obj_align_to(connect_btn, s_ta_password, LV_ALIGN_OUT_RIGHT_MID, 12, 0);
    lv_obj_add_event_cb(connect_btn, kb_connect_btn_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *connect_label = lv_label_create(connect_btn);
    lv_label_set_text(connect_label, "Connect");

    lv_obj_t *back_btn = lv_btn_create(scr);
    lv_obj_align(back_btn, LV_ALIGN_TOP_LEFT, 12, 12);
    lv_obj_add_event_cb(back_btn, kb_back_btn_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *back_label = lv_label_create(back_btn);
    lv_label_set_text(back_label, LV_SYMBOL_LEFT);

    lv_obj_t *kb = lv_keyboard_create(scr);
    lv_keyboard_set_textarea(kb, s_ta_password);

    ui_nav_bar_add(scr, LV_ALIGN_TOP_RIGHT);
    swap_screen(scr);
}
