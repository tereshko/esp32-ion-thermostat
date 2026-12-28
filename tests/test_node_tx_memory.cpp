#include "framework.h"
#include "infinitesp_core.h"
#include "write_capture.h"

using esphome::infinitesp::WriteCaptureRing;

TEST(node_tx_fixed_buffer_preserves_wire_format_and_bounds) {
  using namespace infinitesp_core;
  std::array<uint8_t, kFrameMaxSize + 2> storage;
  for (size_t length : {0u, 1u, 3u, 128u, 254u, 255u}) {
    storage.fill(0xA5);
    std::vector<uint8_t> bytes(length);
    for (size_t i = 0; i < length; ++i) bytes[i] = static_cast<uint8_t>(i);
    const size_t n = build_frame_into(storage.data() + 1, 0x92, 1, 0x20, 2, 6, bytes.data(), length);
    CHECK_EQ(n, kFrameMinSize + length);
    CHECK_EQ(storage.front(), 0xA5);
    CHECK_EQ(storage.at(n + 1), 0xA5);
    BusFrame frame;
    CHECK(parse_frame(storage.data() + 1, n, frame));
    CHECK(frame.payload == bytes);
    CHECK_EQ(storage[5], length);
    CHECK_EQ(storage[8], 6);
  }
}

TEST(node_write_capture_rolls_records_without_losing_payloads) {
  WriteCaptureRing ring;
  WriteCaptureRing::Record record{};
  uint8_t out[UINT8_MAX];
  CHECK(!ring.get(0, record, out));
  for (unsigned i = 0; i < 2048; ++i) {
    uint8_t data[9];
    for (unsigned j = 0; j < sizeof(data); ++j) data[j] = static_cast<uint8_t>(i + j);
    ring.push(0x20, 0x92, i, data, sizeof(data));
  }
  CHECK_EQ(ring.size(), 32);
  CHECK_EQ(ring.bytes(), 288);
  CHECK_EQ(ring.first_sequence(), 2016);
  CHECK_EQ(ring.dropped(), 0);
  for (unsigned i = 0; i < 32; ++i) {
    CHECK(ring.get(i, record, out));
    CHECK_EQ(record.src, 0x20);
    CHECK_EQ(record.dst, 0x92);
    CHECK_EQ(record.reg_key, 2016 + i);
    CHECK_EQ(record.length, 9);
    for (unsigned j = 0; j < 9; ++j) CHECK_EQ(out[j], static_cast<uint8_t>(2016 + i + j));
  }
  CHECK(!ring.get(32, record, out));
}

TEST(node_write_capture_evicts_whole_records_at_byte_limit) {
  WriteCaptureRing ring;
  std::array<uint8_t, UINT8_MAX> input, out;
  for (size_t i = 0; i < input.size(); ++i) input[i] = static_cast<uint8_t>(i);
  ring.push(1, 2, 1, input.data(), 255);
  ring.push(1, 2, 2, input.data(), 255);
  ring.push(1, 2, 3, input.data(), 2);
  CHECK_EQ(ring.bytes(), 512);
  CHECK_EQ(ring.dropped(), 0);
  ring.push(1, 2, 4, input.data(), 255);
  CHECK_EQ(ring.dropped(), 1);
  CHECK_EQ(ring.first_sequence(), 1);
  CHECK_EQ(ring.size(), 3);
  WriteCaptureRing::Record record{};
  CHECK(ring.get(2, record, out.data()));
  CHECK_EQ(record.reg_key, 4);
  CHECK(input == out);
  ring.push(1, 2, 5, input.data(), 255);
  ring.push(1, 2, 6, input.data(), 255);
  CHECK_EQ(ring.dropped(), 4);
  CHECK_EQ(ring.size(), 2);
  CHECK_EQ(ring.bytes(), 510);
  CHECK(ring.get(0, record, out.data()));
  CHECK_EQ(record.reg_key, 5);
  CHECK(input == out);
}
