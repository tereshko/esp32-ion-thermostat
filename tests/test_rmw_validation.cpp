// RMW base-row validation (R4 / registry C19):
// infinitesp_core::comfort_row_valid_for_rmw /
// sysctrl_row_valid_for_rmw / row_contains_embedded_frame.
//
// A full-row read-modify-write sends the cached row back to the
// wall whole, so the cached row IS the write: before any RMW
// write the row must be exactly 35 bytes, hold no embedded valid
// frame (a glued frame, upstream infinitesp #48), and keep every
// structured byte in its plausible range — comfort setpoints
// 40–99 °F (9–74 half-degrees °C on a Celsius bus), fan 0–3,
// sysctrl mode byte 0–4. A row that fails is refused, never
// repaired. The scan runs before the range checks, so a glued
// row is reported as glued even when its bytes also break the
// ranges. The FakeWriteCore in test_write_guards.cpp mirrors
// this guard; the component call sites are the one-line guards
// in write_comfort_bytes_ / write_sysctrl_mode_ /
// command_setpoint_half (infinitesp.cpp).
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "framework.h"
#include "infinitesp_core.h"
#include "vectors/vectors.h"

using namespace infinitesp_core;

// A valid Fahrenheit row: every entry heat 70 / cool 76 / fan
// auto, unstructured bytes 3–6 filled with a fixed pattern.
static std::vector<uint8_t> valid_row_f() {
  std::vector<uint8_t> row(kComfortRowSize, 0);
  for (uint8_t a = 0; a < kComfortActivityCount; a++) {
    size_t b = (size_t) a * kComfortEntrySize;
    row[b + 0] = 70;
    row[b + 1] = 76;
    row[b + 2] = kFanAuto;
    row[b + 3] = 0x44;
    row[b + 4] = 0x89;
    row[b + 5] = 0x1E;
    row[b + 6] = 0x1E;
  }
  return row;
}

// A valid Celsius-bus row (half-degrees C): heat 21 °C (42),
// cool 25 °C (50), fan auto.
static std::vector<uint8_t> valid_row_c() {
  std::vector<uint8_t> row(kComfortRowSize, 0);
  for (uint8_t a = 0; a < kComfortActivityCount; a++) {
    size_t b = (size_t) a * kComfortEntrySize;
    row[b + 0] = 42;
    row[b + 1] = 50;
    row[b + 2] = kFanAuto;
    row[b + 3] = 0x44;
    row[b + 4] = 0x89;
    row[b + 5] = 0x1E;
    row[b + 6] = 0x1E;
  }
  return row;
}

// A valid SYSCTRL row: the real captured 4605 row.
static std::vector<uint8_t> valid_row_sysctrl() {
  return std::vector<uint8_t>(kRow4605_Original, kRow4605_Original + sizeof(kRow4605_Original));
}

static int reason(RowValidation v) { return (int) v; }

// ---- Valid rows pass -----------------------------------------

TEST(rmw_valid_fahrenheit_row_passes) {
  CHECK_EQ(reason(comfort_row_valid_for_rmw(valid_row_f())), reason(RowValidation::kOk));
  // The real captured 2026-10-30 row passes too.
  std::vector<uint8_t> real(kRow400A_20261030, kRow400A_20261030 + sizeof(kRow400A_20261030));
  CHECK_EQ(reason(comfort_row_valid_for_rmw(real)), reason(RowValidation::kOk));
  CHECK(!row_contains_embedded_frame(real));
}

TEST(rmw_valid_sysctrl_row_passes) {
  CHECK_EQ(reason(sysctrl_row_valid_for_rmw(valid_row_sysctrl())), reason(RowValidation::kOk));
  CHECK(!row_contains_embedded_frame(valid_row_sysctrl()));
}

TEST(rmw_unstructured_bytes_are_not_range_checked) {
  // Bytes 3–6 of each comfort entry are the wall's own data;
  // any value there passes as long as no embedded frame forms.
  std::vector<uint8_t> row = valid_row_f();
  for (uint8_t a = 0; a < kComfortActivityCount; a++) {
    size_t b = (size_t) a * kComfortEntrySize;
    row[b + 3] = 0xFF;
    row[b + 4] = 0x00;
    row[b + 5] = 0xA5;
    row[b + 6] = 0x5A;
  }
  CHECK_EQ(reason(comfort_row_valid_for_rmw(row)), reason(RowValidation::kOk));
}

// ---- Size -----------------------------------------------------

TEST(rmw_short_and_long_rows_refused) {
  std::vector<uint8_t> empty;
  CHECK_EQ(reason(comfort_row_valid_for_rmw(empty)), reason(RowValidation::kBadSize));
  CHECK_EQ(reason(sysctrl_row_valid_for_rmw(empty)), reason(RowValidation::kBadSize));
  std::vector<uint8_t> short_row = valid_row_f();
  short_row.pop_back();
  CHECK_EQ(reason(comfort_row_valid_for_rmw(short_row)), reason(RowValidation::kBadSize));
  std::vector<uint8_t> long_row = valid_row_f();
  long_row.push_back(0x00);
  CHECK_EQ(reason(comfort_row_valid_for_rmw(long_row)), reason(RowValidation::kBadSize));
  CHECK_EQ(reason(sysctrl_row_valid_for_rmw(long_row)), reason(RowValidation::kBadSize));
}

// ---- Setpoint / fan boundaries --------------------------------

TEST(rmw_setpoint_boundaries_fahrenheit) {
  // 40 and 99 pass; 39 and 100 are refused — on every activity.
  for (uint8_t a = 0; a < kComfortActivityCount; a++) {
    size_t b = (size_t) a * kComfortEntrySize;
    std::vector<uint8_t> row = valid_row_f();
    row[b + 0] = 40;
    row[b + 1] = 99;
    CHECK_EQ(reason(comfort_row_valid_for_rmw(row)), reason(RowValidation::kOk));
    row = valid_row_f();
    row[b + 0] = 39;
    CHECK_EQ(reason(comfort_row_valid_for_rmw(row)), reason(RowValidation::kBadSetpoint));
    row = valid_row_f();
    row[b + 0] = 100;
    CHECK_EQ(reason(comfort_row_valid_for_rmw(row)), reason(RowValidation::kBadSetpoint));
    row = valid_row_f();
    row[b + 1] = 39;
    CHECK_EQ(reason(comfort_row_valid_for_rmw(row)), reason(RowValidation::kBadSetpoint));
    row = valid_row_f();
    row[b + 1] = 100;
    CHECK_EQ(reason(comfort_row_valid_for_rmw(row)), reason(RowValidation::kBadSetpoint));
  }
}

TEST(rmw_fan_boundaries) {
  for (uint8_t a = 0; a < kComfortActivityCount; a++) {
    size_t b = (size_t) a * kComfortEntrySize;
    std::vector<uint8_t> row = valid_row_f();
    row[b + 2] = 0;
    CHECK_EQ(reason(comfort_row_valid_for_rmw(row)), reason(RowValidation::kOk));
    row = valid_row_f();
    row[b + 2] = 3;
    CHECK_EQ(reason(comfort_row_valid_for_rmw(row)), reason(RowValidation::kOk));
    row = valid_row_f();
    row[b + 2] = 4;
    CHECK_EQ(reason(comfort_row_valid_for_rmw(row)), reason(RowValidation::kBadFan));
    row = valid_row_f();
    row[b + 2] = 255;
    CHECK_EQ(reason(comfort_row_valid_for_rmw(row)), reason(RowValidation::kBadFan));
  }
}

TEST(rmw_setpoint_boundaries_celsius) {
  // Half-degrees C: 9 (40 °F) and 74 (99 °F) pass; 8 and 75 fail.
  // The same bytes mean something else in Fahrenheit: 32
  // half-degrees (16 °C) is fine on a Celsius bus and refused
  // as 32 °F; 80 half-degrees (40 °C) is refused on a Celsius
  // bus and fine as 80 °F.
  std::vector<uint8_t> row = valid_row_c();
  CHECK_EQ(reason(comfort_row_valid_for_rmw(row, true)), reason(RowValidation::kOk));
  row = valid_row_c();
  row[0] = 9;
  row[1] = 74;
  CHECK_EQ(reason(comfort_row_valid_for_rmw(row, true)), reason(RowValidation::kOk));
  row = valid_row_c();
  row[0] = 8;
  CHECK_EQ(reason(comfort_row_valid_for_rmw(row, true)), reason(RowValidation::kBadSetpoint));
  row = valid_row_c();
  row[0] = 75;
  CHECK_EQ(reason(comfort_row_valid_for_rmw(row, true)), reason(RowValidation::kBadSetpoint));
  row = valid_row_c();
  row[0] = 32;
  CHECK_EQ(reason(comfort_row_valid_for_rmw(row, true)), reason(RowValidation::kOk));
  CHECK_EQ(reason(comfort_row_valid_for_rmw(row, false)), reason(RowValidation::kBadSetpoint));
  row = valid_row_c();
  row[0] = 80;
  CHECK_EQ(reason(comfort_row_valid_for_rmw(row, true)), reason(RowValidation::kBadSetpoint));
  CHECK_EQ(reason(comfort_row_valid_for_rmw(row, false)), reason(RowValidation::kOk));
}

// ---- Glued frames ----------------------------------------------

TEST(rmw_glued_frame_embedded_at_offset_3) {
  // A complete frame (empty payload, 10 bytes) glued into the
  // row at offset 3. Its bytes also overwrite entry-1 setpoints,
  // but the scan runs before the range checks, so the verdict
  // names the glued frame, not the broken setpoints.
  std::vector<uint8_t> frame = build_frame(0x20, 0x01, 0x40, 0x01, 0x0C, {});
  CHECK_EQ(frame.size(), 10u);
  std::vector<uint8_t> row = valid_row_f();
  for (size_t i = 0; i < frame.size(); i++)
    row[3 + i] = frame[i];
  CHECK(row_contains_embedded_frame(row));
  CHECK_EQ(reason(comfort_row_valid_for_rmw(row)), reason(RowValidation::kGluedFrame));
}

TEST(rmw_glued_frame_embedded_at_tail) {
  // Same frame glued at the last 10 bytes of the row.
  std::vector<uint8_t> frame = build_frame(0x20, 0x01, 0x40, 0x01, 0x0C, {});
  std::vector<uint8_t> row = valid_row_f();
  for (size_t i = 0; i < frame.size(); i++)
    row[25 + i] = frame[i];
  CHECK(row_contains_embedded_frame(row));
  CHECK_EQ(reason(comfort_row_valid_for_rmw(row)), reason(RowValidation::kGluedFrame));
}

TEST(rmw_glued_frame_with_payload_embedded) {
  // A longer frame (3-byte payload, 13 bytes) glued mid-row.
  std::vector<uint8_t> frame = build_frame(0x52, 0x01, 0x20, 0x01, 0x15, {0x11, 0x22, 0x33});
  CHECK_EQ(frame.size(), 13u);
  std::vector<uint8_t> row = valid_row_sysctrl();
  for (size_t i = 0; i < frame.size(); i++)
    row[10 + i] = frame[i];
  CHECK(row_contains_embedded_frame(row));
  CHECK_EQ(reason(sysctrl_row_valid_for_rmw(row)), reason(RowValidation::kGluedFrame));
}

TEST(rmw_corrupt_crc_is_not_a_glued_frame) {
  // The same bytes with one CRC byte flipped are not a frame:
  // the scan must not fire on a near-miss.
  std::vector<uint8_t> frame = build_frame(0x20, 0x01, 0x40, 0x01, 0x0C, {});
  frame[frame.size() - 1] ^= 0xFF;
  std::vector<uint8_t> row = valid_row_f();
  for (size_t i = 0; i < frame.size(); i++)
    row[3 + i] = frame[i];
  CHECK(!row_contains_embedded_frame(row));
}

TEST(rmw_frame_header_overrunning_the_row_is_not_a_frame) {
  // A header at offset 25 whose len byte claims 60 more bytes
  // cannot fit in the row — no complete frame, no verdict. The
  // header bytes sit on structured positions, so they keep
  // in-range values (heat 70, cool 60 at 28/29) and the row
  // stays valid.
  std::vector<uint8_t> row = valid_row_f();
  row[25] = 0x20;  // dst
  row[26] = 0x01;  // dst_bus
  row[27] = 0x40;  // src
  row[28] = 70;    // src_bus (also entry-4 heat: still in range)
  row[29] = 60;    // len 60: 25 + 10 + 60 overruns the 35-byte row
  CHECK(!row_contains_embedded_frame(row));
  CHECK_EQ(reason(comfort_row_valid_for_rmw(row)), reason(RowValidation::kOk));
}

TEST(rmw_zero_runs_are_not_frames) {
  // The real 4605 row holds a 10-byte zero run (bytes 10–19):
  // a CRC-only scan would read it as a valid empty frame (the
  // CRC of all-zero bytes is 0x0000). The scan requires a
  // nonzero bus address, so the genuine row passes.
  std::vector<uint8_t> row = valid_row_sysctrl();
  CHECK(!row_contains_embedded_frame(row));
  CHECK_EQ(reason(sysctrl_row_valid_for_rmw(row)), reason(RowValidation::kOk));
  // An all-zero comfort row is refused for its setpoints (0 is
  // outside 40–99), not as a glued frame.
  std::vector<uint8_t> zeros(kComfortRowSize, 0);
  CHECK(!row_contains_embedded_frame(zeros));
  CHECK_EQ(reason(comfort_row_valid_for_rmw(zeros)), reason(RowValidation::kBadSetpoint));
}

// ---- SYSCTRL mode byte ------------------------------------------

TEST(rmw_sysctrl_mode_boundaries) {
  for (uint8_t mode = 0; mode <= 4; mode++) {
    std::vector<uint8_t> row = valid_row_sysctrl();
    row[kSysctrlModeOffset] = mode;
    CHECK_EQ(reason(sysctrl_row_valid_for_rmw(row)), reason(RowValidation::kOk));
  }
  std::vector<uint8_t> row = valid_row_sysctrl();
  row[kSysctrlModeOffset] = 5;
  CHECK_EQ(reason(sysctrl_row_valid_for_rmw(row)), reason(RowValidation::kBadMode));
  row = valid_row_sysctrl();
  row[kSysctrlModeOffset] = 255;
  CHECK_EQ(reason(sysctrl_row_valid_for_rmw(row)), reason(RowValidation::kBadMode));
}

// ---- Reason strings (what the refusal log prints) ---------------

TEST(rmw_reason_strings) {
  CHECK(std::string(row_validation_reason(RowValidation::kOk)) == "ok");
  CHECK(std::string(row_validation_reason(RowValidation::kBadSize)) == "row is not 35 bytes");
  CHECK(std::string(row_validation_reason(RowValidation::kGluedFrame)) ==
        "embedded valid frame inside the row (glued frame)");
  CHECK(std::string(row_validation_reason(RowValidation::kBadSetpoint)) ==
        "setpoint byte outside 40-99 F (9-74 half-degrees C)");
  CHECK(std::string(row_validation_reason(RowValidation::kBadFan)) == "fan byte outside 0-3");
  CHECK(std::string(row_validation_reason(RowValidation::kBadMode)) == "mode byte outside 0-4");
}
