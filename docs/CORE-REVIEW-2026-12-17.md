# Core review 2026-12-17 (base cba6934) — fix status

Line-by-line review of the thermostat core (`infinitesp.cpp/.h`,
`infinitesp_core.h`, entities, `thermostat.yaml`, `home-assistant.yaml`).
Fixes ported from the review snapshot based on cba6934. The build 52
idle pair (target +/- 4 F) is retained.

Verification covers the host unit suite, the PTY scenarios, and the ESPHome
compile workflow. Items marked *(live)* require confirmation on the wall.

## Fixed — core (`infinitesp.cpp/.h/_core.h`, `log_ring.h`)

| ID | Change |
|---|---|
| C1-1 | At most one TX per `loop()` pass: discovery, metric poll and `diag_service_` are gated on the earlier senders (`odu_sent`, `disc_sent`, `metric_sent`). *(live)* |
| C1-2 | Log ring keeps ERROR..INFO only (`log_ring_wants_level`); per-frame DEBUG chatter no longer rolls the 100-line ring. |
| C1-3 / HD-9 | `commissioning_holdoff_active_()` clears `discovery_seen_` on expiry, wrap-safe compare. |
| C1-6 | `slow_poll_index_`, `odu_slow_poll_index_` widened to `uint32_t`. |
| C1-7 | `last_slow_poll_time_` / `tstat_slow_sent` set only when a poll was really sent. |
| C2-1 | 3B06 metric-units branch moved out of the unreachable position; fed from tstat 3B06 reply and from a tstat 3B06 write to our SAM. |
| C2-3 | A tabledef reply shorter than 10 bytes marks the pair `no_tabledef_` and returns. |
| C2-7 | 0104 debug-log guard `>= 96` -> `>= 120`. |
| C2-10 / C3-4 | `transmit_frame_` refuses payloads over 255 bytes (length byte is 8 bit); `diag_write_request` returns `VAL` when the row would exceed it. |
| C3-2 / C4-1 | Zone 1..8 range checks in all zone setters; `fan_mode > 3` and `system_mode > SYSMODE_OFF` refused. |
| C3-3 | `command_setpoint_half` checks `isfinite` and 4.5..37.0 C. |
| C3-7 / C3-8 | `write_ok_now` merged into `write_ok`; `format_hold_end` uses `uint32_t`. |
| C5-1 | `TrafficEntry` keeps only `count`; table capped at 256 keys. |
| C5-4 | `stream_bus_report_` buffer 256 -> 512 with a clamp (metadata JSON line could overrun the stack). |
| C5-5 / C5-6 / C5-7 / C5-9 | `write_zc_temp_entry_` clamps to 0..65535; ZC fallback skips zones whose zone-1 raw temp is 0x00/0xFF; `int8_t` -> `int16_t` for `fire_changed`, `nim_last_*`; `celsius_to_setpoint` returns 0 for NaN and clamps. |
| CH-2 | `write_comfort_bytes_` refuses to write when the bus runs in Celsius (the row bytes are whole F). |
| HD-1 / C5-3 | `inject_cached_wifi_` sets the STA in RAM only and no longer calls `save_wifi_sta` (it overwrote the flash credentials). |
| HD-8 | `odu_float_` returns NaN for `idx == 0`. |
| PE-3 | Dead `celsius_to_comfort_byte` removed. |
| misc | UART "BUFFER HIGH" threshold 768 -> 3072; `read_byte` result checked; `%u`/`size_t` format casts. |
| core.h | `steer_pair` / `steer_off_reset` map a non-finite target to 72 F (was 50/53 = max cooling); `steer_status_text(kStale, INT32_MAX)` = "BLE not seen yet". |

## Fixed — dead code removed

`write_manual_cool/heat/fan`, `get_manual_heat_f/cool_f/fan`,
`write_manual_entry_`, `write_manual_fan_entry_`, `compute_crc_`,
`diag_in_tx_`, `status_led_last_toggle_`, `wifi_cache_dirty_`, the write-only
`sysctrl_verify_{last_row,last_ok,armed_seq,done_seq}_`, the constants
`kIduStatusSize` / `kIduConfigSize`, `steer_*` globals and the
`Anticipation %` entity in the yaml.

## Fixed — entities / tools

- `fault_timestamp` latches its signature only after a successful publish.
- Live-measurement sensors publish NaN once when the bus goes offline
  (counters, hours, levels, vacation limits, fault timestamp and
  `raw_register` stay sticky). Sensors pinned with `device_address`, or to the
  hub's `idu_address` / `odu_address`, do not receive the notification and are
  unchanged.
- Datetime/number: optimistic publish + wrap-safe read-back hold-off.
- Climate/select: `control()` does nothing (and logs) when SAM is off or the
  row is not cached, instead of publishing a state the bus will not follow.
- Cover: damper step clamped to 15. Text sensor: removed the wrong leap-year
  `day_of_year++`.
- `tools/capture.py`: per-connection partial-line buffer.

## Fixed — yaml / Home Assistant

- YM-1 (P1): `hvac_apply_period` waited for nothing between the heat and cool
  writes, so the 10 s global rate limit refused the second one. Now 11 s apart
  and in a deadband-safe order. *(live)*
- `initial:` removed from runtime-state helpers (`hvac_hold_mode`,
  `hvac_filter_changed_at`); period times/temperatures keep theirs.
- `manual_heat_setpoint` min 50 -> 40 to match the HA helpers.
- Nursery offset numbers: `optimistic: false`, a rejected value no longer
  reaches flash; on boot an inverted/NaN pair resets to 0.7 / 0.3.
- Steering switch-off: no reset while `room_target` is NaN (boot).
- Fan circulation retains the existing read-back, timeout, and ownership rules from main.
- Steering fault WARNs throttled (reason change at once, same reason every
  10 min); status starts as "BLE not seen yet".
- `ha_heartbeat` is never internal; `temperature_unit: F` pinned on the hub.

## Not changed — by design

- **C2-2** (`bus_online_` / `last_reply_time_` stamped by snooped thermostat
  replies): `bus_online_` bootstraps the pollers and passive mode relies on
  it; `tests/test_write_guards.cpp` models the same semantics.

## Not changed — open

C1-5, C1-9 / C2-5 (diag counters), C1-10..C1-13, C2-9, C2-12, C5-8 (LED
blink throttle, cosmetic), CH-5, CH-6, HD-10, YM-10, PE-9/10/12, the
climate/hold/vacation/`sync_clock` path, `comfort_pair_verified`, the
`uart_rmtx` component, the unreachable `sam_ascii` block after the early
return, the remaining dead symbols (`poll_register`, `decode_int16_f_`,
`odu_setpoint_f_`, `zc_byte_for_zone_`, unused getters, `ODU_TLV_*` and other
unused register constants). API/OTA/AP password hardening is deferred by the
owner.

`ENTITY-INDEX.md` still describes the Temporary Hold expiry as calling the
period script twice; with the 11 s delay and `mode: single` the second call is
dropped with a warning (the first one applies the same pair).
