#include "ui_wifi_screen.h"

#include <stdio.h>

#include "lvgl.h"

#include "app_state.h"
#include "wifi_manager.h"
#include "ui_tool_screen.h"
#include "ui_nav_bar.h"

static lv_obj_t *s_status_label = NULL;
static lv_timer_t *s_poll_timer = NULL;

static void set_status_label(void)
{
    if (wifi_manager_is_station_connected()) {
        lv_label_set_text(s_status_label, "Tool: connected to this AP");
        lv_obj_set_style_text_color(s_status_label, lv_color_hex(0x2ECC71), 0);
    } else {
        lv_label_set_text(s_status_label, "Tool: not connected yet");
        lv_obj_set_style_text_color(s_status_label, lv_color_hex(0xAAAAAA), 0);
    }
}

static void poll_cb(lv_timer_t *timer)
{
    wifi_mgr_event_t evt;
    QueueHandle_t q = wifi_manager_get_event_queue();
    while (xQueueReceive(q, &evt, 0) == pdTRUE) {
        set_status_label();
    }
}

static void screen_delete_cb(lv_event_t *e)
{
    if (s_poll_timer) {
        lv_timer_del(s_poll_timer);
        s_poll_timer = NULL;
    }
}

static void connect_to_tool_btn_cb(lv_event_t *e)
{
    ui_tool_screen_show_ip_entry();
}

void ui_wifi_screen_show_info(void)
{
    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x1E1E2E), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);

    lv_obj_t *title = lv_label_create(scr);
    lv_label_set_text(title, "WiFi Access Point");
    lv_obj_set_style_text_color(title, lv_color_white(), 0);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_24, 0);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 40);

    lv_obj_t *hint = lv_label_create(scr);
    lv_label_set_text(hint, "Enter this SSID/password into the tool's own\nWiFi provisioning dashboard once - it will\nauto-join whenever this AP is broadcasting.");
    lv_obj_set_style_text_color(hint, lv_color_hex(0xAAAAAA), 0);
    lv_obj_set_style_text_font(hint, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(hint, LV_ALIGN_TOP_MID, 0, 80);

    lv_obj_t *creds = lv_label_create(scr);
    lv_label_set_text_fmt(creds, "SSID: %s\nPassword: %s\nAP IP: %s",
                           wifi_manager_get_ssid(), wifi_manager_get_password(),
                           wifi_manager_get_ip_str());
    lv_obj_set_style_text_color(creds, lv_color_white(), 0);
    lv_obj_set_style_text_font(creds, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_align(creds, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(creds, LV_ALIGN_CENTER, 0, -10);

    s_status_label = lv_label_create(scr);
    lv_obj_set_style_text_font(s_status_label, &lv_font_montserrat_20, 0);
    lv_obj_align(s_status_label, LV_ALIGN_CENTER, 0, 70);
    set_status_label();

    lv_obj_t *connect_btn = lv_btn_create(scr);
    lv_obj_align(connect_btn, LV_ALIGN_BOTTOM_MID, 0, -20);
    lv_obj_add_event_cb(connect_btn, connect_to_tool_btn_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *connect_label = lv_label_create(connect_btn);
    lv_label_set_text(connect_label, "Connect to Tool");

    ui_nav_bar_add(scr, LV_ALIGN_TOP_RIGHT);
    lv_obj_add_event_cb(scr, screen_delete_cb, LV_EVENT_DELETE, NULL);
    lv_obj_t *old_scr = lv_scr_act();
    lv_scr_load(scr);
    if (old_scr) {
        lv_obj_del(old_scr);
    }

    if (s_poll_timer) {
        lv_timer_del(s_poll_timer);
    }
    s_poll_timer = lv_timer_create(poll_cb, 300, NULL);
}
