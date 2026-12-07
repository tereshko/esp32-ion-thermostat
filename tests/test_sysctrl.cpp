// 4605 SYSCTRL mode codec against the REAL row read at the wall
// on 2026-12-01 (tests/vectors/), plus the emulator set_mode
// mapping table. Wire encoding (proven live 2026-12-01):
// 0 auto, 1 heat, 2 cool, 3 off, 4 fan only — byte 8 of the row.
#include <cstddef>
#include <cstdint>
#include <vector>

#include "framework.h"
#include "infinitesp_core.h"
#include "vectors/vectors.h"

using namespace infinitesp_core;

static std::vector<uint8_t> vec(const uint8_t *p, size_t n) {
  return std::vector<uint8_t>(p, p + n);
}

TEST(sysctrl_encoding_values) {
  CHECK_EQ(kModeAuto, 0);
  CHECK_EQ(kModeHeat, 1);
  CHECK_EQ(kModeCool, 2);
  CHECK_EQ(kModeOff, 3);
  CHECK_EQ(kModeFanOnly, 4);
  CHECK_EQ(kSysctrlModeOffset, 8);
}

TEST(sysctrl_golden_row_mode_is_off) {
  std::vector<uint8_t> row = vec(kRow4605_Original, sizeof(kRow4605_Original));
  CHECK_EQ(row.size(), 35);
  CHECK_EQ(sysctrl_mode(row), 3);  // the wall was Off when read
  CHECK_EQ(row[8], 0x03);
}

TEST(sysctrl_with_mode_changes_only_byte_8) {
  std::vector<uint8_t> orig = vec(kRow4605_Original, sizeof(kRow4605_Original));
  const uint8_t modes[] = {0, 1, 2, 4};
  for (uint8_t m : modes) {
    std::vector<uint8_t> row = orig;
    CHECK(sysctrl_with_mode(row, m));
    CHECK_EQ(sysctrl_mode(row), m);
    // The rest of the row is live data: preserved byte-for-byte.
    int diffs = 0;
    for (size_t i = 0; i < row.size(); i++)
      if (row[i] != orig[i])
        diffs++;
    CHECK_EQ(diffs, 1);
    CHECK_EQ(row[8], m);
  }
}

TEST(sysctrl_short_row_rejected) {
  std::vector<uint8_t> short_row(8, 0);  // byte 8 does not exist
  CHECK_EQ(sysctrl_mode(short_row), -1);
  CHECK(!sysctrl_with_mode(short_row, 1));
  std::vector<uint8_t> empty;
  CHECK_EQ(sysctrl_mode(empty), -1);
}

TEST(sysctrl_emulator_mapping_swaps_3_and_4) {
  // The emulator's set_mode: 3 = fan only, 4 = off. The 4605
  // wire byte means the opposite for those two values; 0/1/2
  // agree. Feeding one encoding into the other without this
  // table swaps Off and Fan Only.
  CHECK_EQ(sysctrl_mode_to_emulator(0), 0);  // auto
  CHECK_EQ(sysctrl_mode_to_emulator(1), 1);  // heat
  CHECK_EQ(sysctrl_mode_to_emulator(2), 2);  // cool
  CHECK_EQ(sysctrl_mode_to_emulator(3), 4);  // wire off -> emulator 4
  CHECK_EQ(sysctrl_mode_to_emulator(4), 3);  // wire fan only -> emulator 3
  CHECK_EQ(emulator_mode_to_sysctrl(3), 4);
  CHECK_EQ(emulator_mode_to_sysctrl(4), 3);
  // The mapping is an involution: applying it twice is identity.
  for (int m = 0; m <= 4; m++)
    CHECK_EQ(emulator_mode_to_sysctrl(sysctrl_mode_to_emulator((uint8_t) m)), m);
}
