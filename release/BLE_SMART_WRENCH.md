# Bluetooth Smart Wrench – Code Guide (BLE path only)

This file documents **only** the Bluetooth/BLE "Smart Wrench" flow of the firmware —
the alternate tool path selected from the device-select screen. It does **not** cover
the WiFi/Open Protocol (Durofix) flow, which is a separate, mutually-exclusive path
(`wifi_manager.*`, `open_protocol.*`, `ui_tool_*`, `ui_wifi_screen.*`, `tool_terminal.*`).

## Big picture

- The ESP32-P4 has no radio of its own. For this path, the onboard **ESP32-C6
  co-processor runs the BLE *controller*** (via ESP-Hosted over SDIO — the same
  physical link already used for the WiFi AP in the other flow), while **NimBLE's
  host stack runs on the P4**.
- Only one of the two tool paths (WiFi or BLE) is ever initialized per boot — chosen
  on `ui_device_select_screen`. Switching requires a reboot back to that screen.
- Flow: **scan for wrench adverts → connect/subscribe over GATT → receive & decode
  Modbus-framed result pushes → auto-ACK each → show them in a live table.**
- The wrench protocol is **Modbus RTU "Write Multiple Registers" (function 0x10)
  framed over a BLE UART-style transparent service**, not TCP/IP and not Open
  Protocol. It was ported from a standalone proven project
  (`D:\Espressif\smart_wrench\firmware`) where it was validated against real
  hardware via a `tools/web_ble_tester/` web app.

## Files involved

### Configuration

**`wrench_config.h`**
Compile-time constants for the BLE connection: the advertised name prefix the
station filters on (`WRENCH_ADV_NAME_PREFIX "XHXL"`), the wrench's GATT service/
characteristic UUIDs (both as strings and as the 16-bit values NimBLE needs:
`0xFFF0` service, `0xFFF1` notify, `0xFFF2` write), and passive-scan timing
parameters (interval/window/duration). Ported from the standalone gateway
project's `app_config.h`, renamed to avoid implying a general app-config
convention here.

### BLE scanning / radio bring-up

**`ble_manager.c` / `ble_manager.h`**
Brings the BLE stack up and scans for the wrench:
- `ble_manager_start_scan()` — one-time bring-up: connects to the C6 co-processor
  over ESP-Hosted, remotely initializes/enables its BLE controller, then starts
  NimBLE's host (Central/Observer role only — no local GAP/GATT server, since this
  side never advertises). Starts an indefinite **passive** scan for adverts whose
  name starts with `WRENCH_ADV_NAME_PREFIX`. Runs on its own NimBLE host FreeRTOS
  task.
- `ble_manager_get_found_queue()` — a queue of `ble_found_device_t` (name, address
  string, address type, RSSI) for each matching advert seen; meant to be drained
  from an LVGL timer, not from inside the NimBLE callback.
- `ble_manager_resume_scan()` — restarts scanning after a GATT connect attempt
  finishes or a connection drops (NimBLE can't scan and connect simultaneously, so
  scanning is explicitly cancelled/resumed around each connection attempt).

### GATT connection, framing & decoding

**`wrench_gatt.c` / `wrench_gatt.h`**
Owns the single wrench connection (only one at a time is supported):
- `wrench_gatt_connect(target)` — cancels the active scan, connects to the chosen
  device, then walks the GATT discovery chain: find service `0xFFF0` → find notify
  char `0xFFF1` → find write char `0xFFF2` → find the notify characteristic's CCCD
  → write `0x0001` to the CCCD to enable notifications. Also triggers an ATT MTU
  exchange right after connecting (needed — see "Notable fixes" below).
- Reassembles BLE-fragmented notifications into complete Modbus frames using the
  confirmed length formula (`7-byte header + byteCount(frame[6]) + 2-byte CRC`),
  then calls `protocol_parser` to validate/decode each complete frame.
- **Auto-ACK**: the instant a CRC-valid push frame (function 0x10) finishes
  assembling, it writes the fixed ACK bytes
  (`protocol_commands.h`'s `WRENCH_EXAMPLE_RESULT_UPLOAD_ACK`) back to the write
  characteristic — the wrench waits for this exact ACK before it will proceed/send
  more data.
- On disconnect (explicit or unexpected), resets internal state and calls
  `ble_manager_resume_scan()` so the scan screen's found-device flow can reconnect.
- `wrench_gatt_is_connected()` / `wrench_gatt_is_busy()` — state queried by the UI
  to show connecting/connected/disconnected status.
- `wrench_gatt_get_result_queue()` — queue of decoded `wrench_result_t`, one per
  successfully parsed push frame, drained by the results screen.

**`protocol_parser.c` / `protocol_parser.h`**
Pure decode logic, no BLE/IO dependency — the actual Modbus frame format:
- `modbus_crc16()` — standard CRC-16/MODBUS (poly `0xA001`, init `0xFFFF`).
- `wrench_parser_checksum_status()` — validates a frame's trailing CRC bytes.
- `wrench_parser_decode_frame()` — validates function code (`0x10`) and declared
  length, then extracts the confirmed fields from fixed byte offsets:
  slave address, 12-byte wrench UID (printed as 24 hex chars), battery %, torque
  unit, angle decimal places, peak torque (big-endian 32-bit ÷ 1000), accumulated
  angle (same), and raw/interpreted result status (`1` = OK; any other value is
  `UNKNOWN` — the NG value has never actually been observed/confirmed yet). Always
  preserves the raw bytes and checksum outcome even when decode fails, per spec.

**`protocol_commands.h`** (no corresponding `.c` logic yet — header-only /stub)
Holds command/register constants given directly by the vendor spec, used only for
the fixed ACK payload today:
- `WRENCH_EXAMPLE_RESULT_UPLOAD_ACK` — the exact 8-byte ACK frame `wrench_gatt.c`
  sends back after each valid push (this is the one thing actually used).
- `WRENCH_REG_ACTIVE_RESULT_UPLOAD`, `WRENCH_REG_TCP_ROLE_SELECT`,
  `WRENCH_REG_TRIGGER_PROACTIVE_UPLOAD` — register addresses for future
  provisioning commands (enabling wireless result upload, forcing a proactive
  push, etc.).
- `protocol_commands_set_active_result_upload()` — declared but **not implemented**
  (`ESP_ERR_NOT_SUPPORTED` stub); deliberately never auto-called on connect, since
  the spec forbids silently changing wrench settings — it must only ever be an
  explicit, separately-invoked provisioning action in the future.

### UI screens (this flow's own)

**`ui_device_select_screen.c` / `.h`** *(shared entry point for both tool paths)*
First screen after boot. Shows two cards: "WiFi Tool" (Durofix/Open Protocol) and
"Smart Wrench" (Bluetooth). Tapping the Bluetooth card calls
`ble_manager_start_scan()` and, on success, shows `ui_ble_scan_screen`. This is
also where the mutual-exclusivity rule (only one radio path per boot) is enforced
and documented.

**`ui_ble_scan_screen.c` / `.h`**
Live list of nearby wrenches matching the name filter:
- Polls `ble_manager_get_found_queue()` on a 150 ms LVGL timer and adds/updates a
  row per discovered device (name, address, live RSSI in dBm).
- Tapping a row calls `wrench_gatt_connect()` for that device and navigates to
  `ui_ble_results_screen`.
- Shows a placeholder message ("Looking for a wrench advertising as \"XHXL*\"...")
  until at least one match appears.

**`ui_ble_results_screen.c` / `.h`**
Live results table once connected:
- A full-screen overlay shows a spinner ("Connecting to wrench...") until the GATT
  subscription completes, then briefly shows a "Connected" checkmark before
  revealing the table.
- Polls `wrench_gatt_get_result_queue()` every 100 ms and prepends new results into
  a RAM-only, newest-first history of the **last 10 results** (S.No, time since
  connect, wrench UID, battery %, torque, angle, OK/UNKNOWN) — same "no persistent
  storage yet" scope as the Durofix flow's own table.
- **Backlog discard window**: for 5 seconds after the connection reaches the
  subscribed state, incoming results are treated as a stale backlog the wrench
  flushes on reconnect and are dropped rather than shown; only results arriving
  after that fixed window count as live. (This window is anchored to the moment of
  connection, not reset by each incoming frame — see the long comment in the file
  for the bug this fixes.)
- A back button calls `wrench_gatt_disconnect()` (which resumes scanning
  internally) and returns to the scan screen.

### Shared helpers used by this flow (defined elsewhere, not BLE-specific)

- **`ui_theme.h`** — shared color palette and button/background style helpers used
  by every screen in the app, including the three BLE screens above.
- **`ui_nav_bar.h`/`.c`** — provides `ui_back_button_create()`, used by the results
  screen's back button (also used by the WiFi-path screens).
- **`ui_logo_nexage_large.c`/`.h`** — the Nexage logo image shown on the
  device-select screen.
- **`main.c`** — entry point for *both* tool paths. Relevant to this flow only in
  that: it reserves TCM before `vTaskStartScheduler()` (ESP32-P4 boot-crash
  workaround, unrelated to BLE itself), initializes NVS before any radio stack
  runs, and finally calls `ui_device_select_screen_show()` instead of going
  straight to a tool-specific screen as the firmware did before this flow existed.
  BLE/NimBLE/ESP-Hosted-BT init itself is deferred until the operator actually taps
  "Smart Wrench".

## Notable implementation details / fixes baked into the code

- **MTU exchange is explicit.** NimBLE doesn't request a larger ATT MTU on its
  own even with `CONFIG_BT_NIMBLE_ATT_PREFERRED_MTU` set — `wrench_gatt.c` calls
  `ble_gattc_exchange_mtu()` right after connecting. Without it, the link stayed at
  the default 23-byte MTU and the wrench's ~83-byte frames never got past their
  first 20-byte fragment.
- **CCCD discovery range bug (fixed).** `ble_gattc_disc_all_dscs()`'s start handle
  must be the characteristic's own value handle, not value+1 — using value+1
  produced an invalid range and a disconnect/reconnect loop on this exact wrench.
- **Notification buffer sizing.** The flat-copy buffer for each BLE notification
  must be large enough for a full single notification payload —
  `ble_hs_mbuf_to_flat()` silently truncates instead of erroring on overflow, which
  previously corrupted frame reassembly (consistent CRC failures) with an
  undersized buffer.
- **No local GAP/GATT server.** This side is Central/Observer only
  (`BT_NIMBLE_ROLE_PERIPHERAL` disabled in `sdkconfig.defaults`), so
  `ble_svc_gap_init()`/`ble_svc_gatt_init()` are deliberately never called.

## Known-open items (per the code's own comments)

- The "NG" (not-OK) value for `result_status` (byte 51 of the frame) has never
  actually been observed — only `1` (OK) is confirmed; anything else decodes as
  `WRENCH_RESULT_UNKNOWN`, not `WRENCH_RESULT_NG`.
- `torque_unit` and `angle_decimal_places` offsets are confirmed by position only;
  every captured sample so far used the same unit (Nm) and precision (3 decimals).
- Running both the WiFi-remote and BLE-remote paths over ESP-Hosted to the C6 at
  the same time is unconfirmed/untested — this is *why* the two tool paths are
  kept strictly mutually exclusive rather than a hard technical limitation that's
  been proven.
- Whole BLE path is not yet confirmed against physical hardware from *this*
  project (only the ported standalone gateway project and the web BLE tester are
  confirmed working).
