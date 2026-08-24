#pragma once

/* Screen 1: WiFi access point scan list. */
void ui_wifi_screen_show_scan(void);

/* Screen 2: password entry (on-screen keyboard) for the given SSID. */
void ui_wifi_screen_show_password(const char *ssid);
