#pragma once

#include "lvgl.h"

/*
 * Adds a small icon button in the given corner of scr that opens a modal
 * menu for jumping directly to any other screen (WiFi list, WiFi status,
 * tool connect, results). Call once per screen-build function, right
 * before handing scr off to swap_screen()/lv_scr_load().
 */
void ui_nav_bar_add(lv_obj_t *scr, lv_align_t corner);
