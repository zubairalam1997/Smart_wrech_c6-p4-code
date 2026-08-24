#pragma once

/*
 * Screen 3: spinner + status message. Reused both while waiting for WiFi
 * to connect and (internally) while waiting for the Open Protocol
 * handshake to complete.
 */
void ui_tool_screen_show_connecting(const char *message);

/* Screen 4: on-screen keyboard for the tool's IP address and port. */
void ui_tool_screen_show_ip_entry(void);

/* WiFi status screen: current network/IP/gateway, static-IP/DHCP toggle. */
void ui_tool_screen_show_wifi_status(void);

/* Redisplays the tool connection status screen with the last-known state
 * (or a neutral "not connected yet" prompt if no attempt has been made). */
void ui_tool_screen_show_tool_status(void);
