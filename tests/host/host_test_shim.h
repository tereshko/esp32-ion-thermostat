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

#include <cstdio>
#include <cstring>
#include <string>

#include "esphome/components/select/select.h"

namespace host_test {

static const char *const TRIGGER_PATH = "/tmp/infinitesp-host-test/select_trigger";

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

}  // namespace host_test
