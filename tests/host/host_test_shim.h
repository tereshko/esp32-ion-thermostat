// Host-test shim for the infinitesp host-platform build
// (tests/host). Included at the top of the generated main.cpp
// via `esphome: includes:` in infinitesp-host-test.yaml.
//
// The ONLY test seam in the host build, and it lives in the
// test YAML/shim, not in the production component: a scenario
// driver drops a file containing a select option name
// ("Heat", "Off", ...) into the trigger path; this shim —
// called from a 500 ms interval lambda in the test YAML —
// performs the template select call with that option, which
// runs the select's set_action lambda exactly as a Home
// Assistant select call does in thermostat.yaml.
#pragma once

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#include "esphome/components/select/select.h"
#include "esphome/core/log.h"

namespace host_test {

static const char *const TRIGGER_PATH = "/tmp/infinitesp-host-test/select_trigger";
static const char *const PAIR_TRIGGER_PATH = "/tmp/infinitesp-host-test/pair_trigger";

inline void poll_trigger(esphome::select::Select *sel) {
  FILE *f = std::fopen(TRIGGER_PATH, "r");
  if (f == nullptr)
    return;
  char buf[32] = {0};
  size_t n = std::fread(buf, 1, sizeof(buf) - 1, f);
  std::fclose(f);
  std::remove(TRIGGER_PATH);
  if (n == 0)
    return;
  std::string option(buf, n);
  while (!option.empty() && (option.back() == '\n' || option.back() == '\r' || option.back() == ' '))
    option.pop_back();
  if (option.empty())
    return;
  auto call = sel->make_call();
  call.set_option(option);
  call.perform();
}

// Steering pair write (scenario 2): the driver drops a file
// "HEAT COOL" (e.g. "74 77") into PAIR_TRIGGER_PATH; this calls
// hub->write_activity_pair(4, heat, cool) — the exact call the
// thermostat.yaml 30 s steering tick makes for the manual
// activity. Template on the hub type so this shim never needs
// the production component's header.
template <typename Hub>
inline void poll_pair_trigger(Hub *hub) {
  FILE *f = std::fopen(PAIR_TRIGGER_PATH, "r");
  if (f == nullptr)
    return;
  char buf[32] = {0};
  size_t n = std::fread(buf, 1, sizeof(buf) - 1, f);
  std::fclose(f);
  std::remove(PAIR_TRIGGER_PATH);
  if (n == 0)
    return;
  int heat = 0, cool = 0;
  if (std::sscanf(buf, "%d %d", &heat, &cool) != 2)
    return;
  hub->write_activity_pair(4, (uint8_t) heat, (uint8_t) cool);
}

// Furnace operating state (scenario 3): read the hub's furnace
// getters and log one line per call, so the driver can verify
// the end-to-end chain — fake furnace rows on the bus ->
// passive snooping -> core decode -> hub getter -> log. The
// getters return -1 while either source row is missing/stale,
// so a cold hub logs burner=-1 stage=-1 rpm=-1 until the wall's
// furnace script has run once. Template on the hub type so this
// shim never needs the production component's header.
template <typename Hub>
inline void log_furnace_state(Hub *hub) {
  ESP_LOGI("HostTest", "FURNACE STATE burner=%d stage=%d rpm=%d",
           hub->get_burner_active(), hub->get_idu_heat_stage(), hub->get_blower_rpm());
}

}  // namespace host_test
