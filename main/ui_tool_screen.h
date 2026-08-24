#pragma once

/* Screen: on-screen keyboard for the tool's IP address and port. */
void ui_tool_screen_show_ip_entry(void);

/* Redisplays the tool connection status screen with the last-known state
 * (or a neutral "not connected yet" prompt if no attempt has been made). */
void ui_tool_screen_show_tool_status(void);
