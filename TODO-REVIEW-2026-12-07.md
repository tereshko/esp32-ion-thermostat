# Review 2026-12-07 (GitHub Copilot, against 7fa2a2e) — verified line by line against bfbb5f1

Verdicts by Muse after checking every point in the current code. HIGH: all 3 confirmed.
MEDIUM: B1-B5, B7 confirmed (B5 one sub-point partial); B6 mixed — reviewer wrong on the
panel-calib-fw half. Reviewer also wrong/overstated: B5 late-give (pre-drain at main.cpp:419
closes the pending-token case), touch "no count check" (zero-count rejection exists),
"dead dithering defines" (none exist — comment only), "80 MHz" (stale; default is 60 since bfbb5f1).

## HIGH
- A1 Node network security: api without encryption, ota without password, open fallback AP +
  captive_portal; ports 23/2373 unauthenticated (23 is read-only console, 2373 drops input —
  live vector is OTA/AP/API). = TODO-REVIEW-2026-12-05 #12. OWNER DECISION PENDING.
  2026-12-08: repeated as R2/P0 in the external graphics review; the owner's explicit word:
  "Don't touch the keys for now — put it in the todo": NOT to be implemented until he says so;
  the fix-everything order of 2026-12-08 does not cover it.
- A2 external_components nebulous/esphome-uart-link without ref: (thermostat.yaml:191-195).
  Pin a tag/SHA.
- A3 panel-fw secrets.h NOT in .gitignore (root .gitignore has **/secrets.yaml only, no
  **/secrets.h, no .pio/; secrets.h.example falsely claims it is ignored). Fix .gitignore.

## MEDIUM
- B1 PIN flow breaks back stack: pin_cancel_cb and PIN-change success call go(SCR_SETTINGS)
  (ui.cpp:2039, 2058) instead of go_back(); stack becomes [MENU, SETTINGS, PIN]; standby<->PIN
  cycle grows stack +2 per cycle to the 16 cap. Fix: go_back() on these exits.
- B2 F-15 incomplete: save_state_if_changed checks only prefs.begin(); ~30 putInt/putFloat
  returns discarded, last=cur unconditional (main.cpp:838-859). pin_code_save logs "updated
  and stored" regardless of putString result (main.cpp:647-657) — PIN can revert on reboot.
- B3 PIN bypassed by reboot: boot always loads SCR_MAIN (main.cpp:1043); PIN gates only the
  standby exit; lockout counters RAM-only (documented ui.cpp:1968). OWNER DECISION: if
  pin_enabled, boot into standby/PIN.
- B4 No LVGL diagnostics/recovery: LV_USE_LOG and LV_USE_ASSERT_* unset (default 0); both
  fatal paths are while(true) delay(1000) (main.cpp:1025, 1040); no ESP.restart anywhere.
- B5 DMA flush hygiene: tx_param/tx_color returns unchecked (main.cpp:425-426, 433); a lost
  completion costs 100 ms per strip (~1.2 s per redraw); on timeout flush_ready fires while
  DMA may still read the buffer; lcd_done_cb is IRAM_ATTR but calls flash-resident
  perf_screen_done() and writes non-volatile perf globals. (Late-give sub-point: mostly
  closed by the pre-drain at main.cpp:419; residual race needs a >100 ms stall.)
- B6 Docs vs code: panel-fw README still says 40 MHz + sync flush "on purpose / do not
  restore DMA" — code defaults to esp_lcd DMA at 60 MHz. TODO-PANEL still lists DMA/80 MHz
  as a future stage. firmware/README claims object_id pins — thermostat.yaml has 0.
  thermostat.yaml:349 comment says cache <=10 min vs 90 s constant. Root README status is
  2026-11-26 (node "off the bus", unified "not compiled") — false today.
  (Reviewer WRONG on panel-calib-fw: its README matches its own still-sync code.)
- B7 Nursery law has no sensor plausibility range: lambda checks NaN + age <=900 s only
  (thermostat.yaml:812-818); core steer_next_state has no bounds; a -40 C reading yields a
  heat call, bounded by pair clamps. OWNER DECISION (live node): drop readings outside
  e.g. 5-40 C.

## LOW (all confirmed unless noted)
- Possible false VERIFY MISMATCH: verify flag set at queue time, send happens later behind
  the bus-idle gate; a pre-write 400A reply logs a spurious mismatch (warning only).
- Y2038: 4 (int) timestamp casts in thermostat.yaml lambdas.
- inject_cached_wifi_ still present (TODO-REVIEW-2026-12-05 #1).
- HA package TODO #3-6 all still in code (non-atomic pair, period wrap at 23:00, vacation
  heat min 40 vs 50, heartbeat vs D11 flags).
- panel-fw platformio.ini: board_build.flash_size without board_upload.flash_size;
  -DBOARD_HAS_PSRAM redundant next to qio_opi.
- validate_state: filter_hours has no upper bound; bool fields loaded raw via getInt, no
  0/1 normalization; PersistPack exactly full (32/32 i, 3/3 f).
- Version strings: About "panel-fw 1.0" vs boot banner "build 1.2".
- Picker overlays stay open across navigation away and back (they are per-screen children,
  so they cannot float over another screen).
- Touch: zero-count rejected (main.cpp:387) — reviewer imprecise; but count value 0x0F
  garbage passes and coordinates get no sanity check beyond clamping.
- Dead settings: wd_noheat, wd_long, alert_low, alert_hum persisted and shown, read by
  nothing (watchdog/alerts not implemented).
- lv_conf.h: LV_TICK_CUSTOM is a dead define in LVGL 9.6; perf_screen_done header comment
  predates the esp_lcd/ISR arrangement (stale wording).
- tests/host not in CI (hardcoded ~/workspace/.venv-esphome path in run_host_tests.py).
- Test vectors not regenerable from the repo (generate_vectors.py reads private traces/).
- No CI build or tests for panel-fw.
- NOTICE lacks Nunito (SIL OFL 1.1) and Material Icons (Apache-2.0) credits.
- firmware/components/uart_rmtx unused by any config.
- "Anticipation %" entity defined/published, never read.
- tools/capture.py HOST = 192.168.1.72 (node is 192.168.50.72).
- secrets.yaml.example points at the "infinitesp directory" — belongs in firmware/.
- docs/ holds exactly 93 files with no currency index.

## Fix order — status (2026-12-07)
- Batch A3 / B2 / B1 / A2 / B6 / NOTICE: approved by the owner 2026-12-07 and
  IMPLEMENTED (working tree, pending commit). A3: .gitignore now covers **/secrets.h
  and .pio/ (check-ignore verified). B2: every put* return is checked in
  save_state_if_changed (state stays dirty on any failure) and pin_code_save logs
  "stored" only on a successful write. B1: PIN-change success and PIN-cancel abort
  now exit via go_back(). A2: esphome-uart-link pinned to commit
  9c45e71b2f80982463045a089f944617f835a49b (repo HEAD as of 2026-12-07; no tags
  published). B6: panel-fw README rewritten to the esp_lcd DMA truth (60 MHz
  default, sync fallback), TODO-PANEL DMA stage marked DONE, firmware/README
  object_id claim corrected, thermostat.yaml cache comment fixed to 90 s, root
  README status replaced with the 2026-12-07 status. NOTICE: Nunito (SIL OFL 1.1)
  and Material Icons (Apache 2.0) credited.
- A1, B3, B7: remain OWNER DECISIONS, recorded above (A1 also = TODO-REVIEW-2026-12-05
  #12). Not implemented.
- B4 + B5 (panel robustness batch: LVGL log/assert, restart-on-fatal, flush return
  checks, perf accounting out of the ISR) and the LOW group: remain in TODO,
  not scheduled.

---

## Recheck 2026-12-07 (Copilot, по 8fbb981) — вердикты Muse, проверено по коду c657376

- Подтверждения фиксов A2, A3, B1 (основной путь), B2, B6, NOTICE — **подтверждены** построчно; тесты 46/46 прогнаны заново.
- **B1 остаток — подтверждён:** Cancel на экране разблокировки (pin_mode == 0) идёт через go(SCR_STANDBY) и кладёт PIN в стек: +2 записи за цикл standby→PIN→Cancel, потолок 16; успешная разблокировка чистит стек корневым go(SCR_MAIN). Вреда практически нет; фикс — переход без push в этой ветке, по желанию владельца.
- **N1 (новая находка) — подтверждена по исходнику ESP-IDF 6.1.1 из локального тулчейна** (spi_ll_master_cal_clock): прямой путь без делителя только при hz > (fapb/4)*3, то есть строго выше 60 МГц; при запросе ровно 60 МГц поиск делителя даёт минимум ÷2 = **40 МГц**. Достижимые частоты сверху: 80 / 40 / 26,7 МГц — между 40 и 80 ничего нет, любой запрос >60 МГц даёт настоящие 80. Итог: панель с константой 60000000u реально работает на 40 МГц (стендово чистая частота); «60 МГц» — только подпись в коде, README и строке загрузки. Решение владельца: честные 40000000u + правка подписей, либо осознанный тест 80.
- B4, B5, B7 остаются открыты — подтверждено (фатальные ветки теперь main.cpp:1060 и 1075; строки сдвинулись коммитами после 8fbb981).
- Три самопоправки рецензента (B5 late-give, проверка касаний, dithering defines) — верны, совпадают с нашими вердиктами.
- Замечание отчёта про глиф микрофона в font_icon.c относилось к 8fbb981; в c657376 микрофон уже перенесён в font_icon24 по замечанию владельца о размере.
