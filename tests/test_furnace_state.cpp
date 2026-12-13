// Furnace operating state (owner, 2026-12-13): which heat stage
// the furnace runs, whether gas is actually burning, and the
// proof that stage is not flame. Golden vectors are real rows
// captured from the live bus (traces/ in the dev workspace):
//   segment 06 heat 75-79 F (2026-10-29, coldstart file),
//   segment 04 cool 70 F, segment 02 fan-only,
//   segment 07 heat rundown, phase3-validation3 (2026-11-03,
//   gas ignition observed at the wall ~15:01 EST),
//   400a-test-20261030-141705 (third heat call).
// The decoders live in infinitesp_core.h (idu_heat_stage /
// idu_burner_active); the hub getters and the HA entities are
// thin wrappers over them.
#include <cstdint>
#include <vector>

#include "framework.h"
#include "infinitesp_core.h"

using namespace infinitesp_core;

static std::vector<uint8_t> hex(const char *s) {
  std::vector<uint8_t> out;
  for (const char *p = s; p[0] && p[1]; p += 2) {
    unsigned v = 0;
    for (int i = 0; i < 2; i++) {
      char c = p[i];
      v = v * 16 + (unsigned) (c >= '0' && c <= '9' ? c - '0' : c >= 'a' ? c - 'a' + 10
                                                                              : c - 'A' + 10);
    }
    out.push_back((uint8_t) v);
  }
  return out;
}

// --- 0305 demand writes (thermostat -> furnace, 12 B) ---
// Steady-state idle (segment 06, 17:16:00 UTC): [11] = 0x78.
static const char *kDemandSteadyIdle = "000000000000000000000078";
// Steady-state stage-1 heat, CFM 384 (segment 06, 17:18:30).
static const char *kDemandSteadyHeat1 = "010000000180000000000078";
// Steady-state stage-2 heat, CFM 1617 (segment 06, 17:20:51).
static const char *kDemandSteadyHeat2 = "020000000651000000000078";
// SystemInit / commissioning write: [11] = 0x00 (coldstart,
// 1F persona, 16:57:57 UTC). Same 12 zero bytes the wall sends
// while the system is not yet commissioned.
static const char *kDemandCommissioning = "000000000000000000000000";

// --- 0306 status replies (furnace -> thermostat, 10 B) ---
// Idle (segment 06, 17:16:01): RPM 0, CFM 0, word 00 C8.
static const char *kStatusIdle = "010000000000C808CA00";
// Fan-only, blower at 1106 RPM / 1166 CFM (segment 02, 17:03:31).
static const char *kStatusFanOnly = "010452048E00C808CA08";
// Cool, blower at 1293 RPM / 1760 CFM (segment 04, 17:11:04):
// last byte 0x18 even though no gas is involved — the last
// byte tracks the blower, not the flame.
static const char *kStatusCoolHigh = "01050D06E000C808CA18";
// Pre-ignition: stage-1 demand is already on the wire, blower
// at 378 RPM / 384 CFM, burner word still 00 C8 (segment 06,
// 17:18:28 — 2 s before the stage-1 demand write, 84 s before
// the burner word flips).
static const char *kStatusPreIgnition = "01017A018000C808CA08";
// Burning, stage 1: blower stopped, furnace CFM already 1368,
// word 02 A8 (segment 06, 17:19:52 — the flip poll).
static const char *kStatusBurning1Stopped = "010000055802A808CA00";
// Burning, stage 1: blower at 1218 RPM / 1368 CFM (segment 06,
// 17:20:10).
static const char *kStatusBurning1 = "0104C2055802A808CA08";
// Burning, stage 2: blower at 1304 RPM / 1617 CFM (segment 06,
// 17:20:49).
static const char *kStatusBurning2 = "010518065102A808CA18";
// Rundown, 2 s after the demand dropped: blower still at 1299
// RPM / 1617 CFM, burner word already back to 00 C8 (segment
// 07, 17:22:13) — blowing heated air with the gas off.
static const char *kStatusRundown = "010513065100C808CA18";

// --- 0316 config replies (furnace -> thermostat, 14 B) ---
// Idle (segment 06, 17:16:10): stage 0, CFM 0.
static const char *kConfigIdle = "000000000000020000780100036B";
// Stage 1, CFM 384 (segment 06, 17:18:33).
static const char *kConfigStage1 = "010000000180020F41780100036B";
// Stage 2, CFM 1617 (segment 06, 17:20:56).
static const char *kConfigStage2 = "02000000065102BB2E780100036B";
// Cooling (segment 04, 17:07:33): heat stage 0, cooling flag
// [2] = 0x02.
static const char *kConfigCool = "000002000000020000780100036B";

TEST(furnace_stage_idle_and_cool_are_zero) {
  CHECK_EQ(idu_heat_stage(hex(kConfigIdle)), 0);
  CHECK_EQ(idu_heat_stage(hex(kConfigCool)), 0);
}

TEST(furnace_stage_heat_low_and_high) {
  CHECK_EQ(idu_heat_stage(hex(kConfigStage1)), 1);
  CHECK_EQ(idu_heat_stage(hex(kConfigStage2)), 2);
}

TEST(furnace_stage_missing_row_is_unknown) {
  CHECK_EQ(idu_heat_stage(std::vector<uint8_t>()), -1);
}

TEST(furnace_stage_masks_the_low_nibble) {
  // A high nibble on byte 0 (other families pack flags there)
  // must not leak into the stage.
  std::vector<uint8_t> row = hex(kConfigStage2);
  row[0] = 0xF2;
  CHECK_EQ(idu_heat_stage(row), 2);
}

TEST(furnace_burner_idle_fan_cool_are_off) {
  std::vector<uint8_t> demand = hex(kDemandSteadyIdle);
  CHECK_EQ(idu_burner_active(hex(kStatusIdle), &demand), 0);
  CHECK_EQ(idu_burner_active(hex(kStatusFanOnly), &demand), 0);
  CHECK_EQ(idu_burner_active(hex(kStatusCoolHigh), &demand), 0);
}

TEST(furnace_burner_burning_stage1_and_stage2) {
  std::vector<uint8_t> demand1 = hex(kDemandSteadyHeat1);
  std::vector<uint8_t> demand2 = hex(kDemandSteadyHeat2);
  CHECK_EQ(idu_burner_active(hex(kStatusBurning1Stopped), &demand1), 1);
  CHECK_EQ(idu_burner_active(hex(kStatusBurning1), &demand1), 1);
  CHECK_EQ(idu_burner_active(hex(kStatusBurning2), &demand2), 1);
}

TEST(furnace_stage_is_not_flame) {
  // The ignition window, pinned as one case: at 17:18:33 the
  // furnace already reports stage 1 (0316), while the burner
  // word is still 00 C8 (0306 at 17:18:28, blower already at
  // 378 RPM / 384 CFM) — it flips to 02 A8 only at 17:19:52,
  // 82 s after the demand. Stage and burner disagree for over
  // a minute; a stage sensor alone cannot say gas is burning.
  CHECK_EQ(idu_heat_stage(hex(kConfigStage1)), 1);
  std::vector<uint8_t> demand1 = hex(kDemandSteadyHeat1);
  CHECK_EQ(idu_burner_active(hex(kStatusPreIgnition), &demand1), 0);
  // And the mirror image after the call ends: stage 0, blower
  // still running at heat airflow, burner off.
  CHECK_EQ(idu_heat_stage(hex(kConfigIdle)), 0);
  std::vector<uint8_t> demand0 = hex(kDemandSteadyIdle);
  CHECK_EQ(idu_burner_active(hex(kStatusRundown), &demand0), 0);
}

TEST(furnace_burner_commissioning_word_is_not_a_burner) {
  // The power-up default: the furnace reports 02 A8 for
  // minutes after a power-up / recommissioning with no demand
  // and no blower (coldstart 16:58:07-16:59:07, sam-commissioning
  // 18:34:21-18:48:54). While the demand marker is 0x00 the
  // word must read as OFF, never ON.
  std::vector<uint8_t> demand = hex(kDemandCommissioning);
  CHECK_EQ(idu_burner_active(hex(kStatusBurning2), &demand), 0);
  CHECK_EQ(idu_burner_active(hex(kStatusBurning1Stopped), &demand), 0);
}

TEST(furnace_burner_unknown_without_demand_or_status) {
  // No demand captured yet (node just booted, no 0305 seen):
  // unknown, never a guess.
  CHECK_EQ(idu_burner_active(hex(kStatusBurning2), nullptr), -1);
  std::vector<uint8_t> demand = hex(kDemandSteadyHeat2);
  CHECK_EQ(idu_burner_active(std::vector<uint8_t>(), &demand), -1);
  // A truncated status row cannot hold bytes [5..6].
  CHECK_EQ(idu_burner_active(hex("010518065102"), &demand), -1);
  // A truncated demand row cannot hold the marker byte [11].
  std::vector<uint8_t> short_demand = hex("02000000065100000000");
  CHECK_EQ(idu_burner_active(hex(kStatusBurning2), &short_demand), -1);
}

TEST(furnace_burner_needs_the_exact_word) {
  // Only the exact pair 02 A8 counts. A row with the stage bit
  // but the old low byte (or vice versa) is not a burner —
  // guards against reading a single bit as flame.
  std::vector<uint8_t> demand = hex(kDemandSteadyHeat2);
  std::vector<uint8_t> hi_only = hex(kStatusBurning2);
  hi_only[6] = 0xC8;
  CHECK_EQ(idu_burner_active(hi_only, &demand), 0);
  std::vector<uint8_t> lo_only = hex(kStatusBurning2);
  lo_only[5] = 0x00;
  CHECK_EQ(idu_burner_active(lo_only, &demand), 0);
}
