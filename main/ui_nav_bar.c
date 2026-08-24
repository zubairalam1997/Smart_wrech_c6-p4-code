#include "ui_nav_bar.h"

#include "ui_wifi_screen.h"
#include "ui_tool_screen.h"
#include "ui_main_screen.h"

/*
 * Each nav destination is called from a footer button's own click handler,
 * which is a descendant of the msgbox - lv_msgbox_close() (synchronous)
 * would free the msgbox, and the button/event list along with it, while
 * LVGL is still dispatching that same event, which is a use-after-free.
 * lv_msgbox_close_async() defers the actual deletion until after event
 * dispatch finishes, which is the documented-safe way to do this.
 */
static void nav_wifi_list_cb(lv_event_t *e)
{
    lv_msgbox_close_async((lv_obj_t *)lv_event_get_user_data(e));
    ui_wifi_screen_show_scan();
}

static void nav_wifi_status_cb(lv_event_t *e)
{
    lv_msgbox_close_async((lv_obj_t *)lv_event_get_user_data(e));
    ui_tool_screen_show_wifi_status();
}

static void nav_tool_connect_cb(lv_event_t *e)
{
    lv_msgbox_close_async((lv_obj_t *)lv_event_get_user_data(e));
    ui_tool_screen_show_ip_entry();
}

static void nav_tool_status_cb(lv_event_t *e)
{
    lv_msgbox_close_async((lv_obj_t *)lv_event_get_user_data(e));
    ui_tool_screen_show_tool_status();
}

static void nav_results_cb(lv_event_t *e)
{
    lv_msgbox_close_async((lv_obj_t *)lv_event_get_user_data(e));
    ui_main_screen_show();
}

static void nav_icon_btn_cb(lv_event_t *e)
{
    lv_obj_t *mbox = lv_msgbox_create(NULL);
    lv_msgbox_add_title(mbox, "Navigate");
    lv_msgbox_add_close_button(mbox);

    lv_obj_t *b1 = lv_msgbox_add_footer_button(mbox, "WiFi Networks");
    lv_obj_add_event_cb(b1, nav_wifi_list_cb, LV_EVENT_CLICKED, mbox);

    lv_obj_t *b2 = lv_msgbox_add_footer_button(mbox, "WiFi Status");
    lv_obj_add_event_cb(b2, nav_wifi_status_cb, LV_EVENT_CLICKED, mbox);

    lv_obj_t *b3 = lv_msgbox_add_footer_button(mbox, "Tool Connect");
    lv_obj_add_event_cb(b3, nav_tool_connect_cb, LV_EVENT_CLICKED, mbox);

    lv_obj_t *b4 = lv_msgbox_add_footer_button(mbox, "Tool Status");
    lv_obj_add_event_cb(b4, nav_tool_status_cb, LV_EVENT_CLICKED, mbox);

    lv_obj_t *b5 = lv_msgbox_add_footer_button(mbox, "Results");
    lv_obj_add_event_cb(b5, nav_results_cb, LV_EVENT_CLICKED, mbox);

    /* The footer lays its buttons out in a row by default; stack them in a
     * column instead and let each one fill the width for a proper vertical
     * navigation list. */
    lv_obj_t *footer = lv_msgbox_get_footer(mbox);
    lv_obj_set_flex_flow(footer, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(footer, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_width(b1, lv_pct(100));
    lv_obj_set_width(b2, lv_pct(100));
    lv_obj_set_width(b3, lv_pct(100));
    lv_obj_set_width(b4, lv_pct(100));
    lv_obj_set_width(b5, lv_pct(100));
}

void ui_nav_bar_add(lv_obj_t *scr, lv_align_t corner)
{
    lv_obj_t *btn = lv_btn_create(scr);
    lv_obj_set_size(btn, 40, 40);
    lv_obj_set_style_bg_opa(btn, LV_OPA_50, 0);
    lv_obj_align(btn, corner, corner == LV_ALIGN_TOP_LEFT ? 8 : -8, 8);
    lv_obj_add_event_cb(btn, nav_icon_btn_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *label = lv_label_create(btn);
    lv_label_set_text(label, LV_SYMBOL_LIST);
    lv_obj_center(label);
}
