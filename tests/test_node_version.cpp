// Node firmware version (owner, 2026-12-12): the live node's
// build must be visible in Home Assistant, so a future "is the
// node on current firmware?" is answered by an entity, not by
// guessing. The single constant lives in infinitesp_core.h
// (kNodeFwVersion, bumped per node PR); thermostat.yaml exposes
// it as a text sensor and prints it in the boot log.
#include <cstdint>

#include "framework.h"
#include "infinitesp_core.h"

using namespace infinitesp_core;

TEST(node_fw_version_sane) {
  // A version of 0 or negative means "unset" — the sensor and
  // boot log would print nonsense. Upper bound is a typo guard.
  CHECK(kNodeFwVersion > 0);
  CHECK(kNodeFwVersion < 10000);
}
