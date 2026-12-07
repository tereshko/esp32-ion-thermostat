// Frame codec + CRC against REAL wire frames (tests/vectors/).
// Every frame below was captured from a live Ion bus with its
// CRC intact; the codec must accept them exactly as received
// and rebuild them byte-for-byte.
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

struct FrameExpect {
  const uint8_t *bytes;
  size_t len;
  uint8_t dst, dst_bus, src, src_bus, length, func;
  uint8_t payload_head[3];
};

static void check_frame(const FrameExpect &e) {
  std::vector<uint8_t> raw = vec(e.bytes, e.len);
  // The CRC the frame carried on the wire must validate.
  CHECK(frame_crc_valid(raw.data(), raw.size()));
  CHECK_EQ(bus_crc16(raw.data(), raw.size() - 2),
           raw[raw.size() - 2] | (raw[raw.size() - 1] << 8));
  // Parse must recover the header fields and the payload.
  BusFrame f;
  CHECK(parse_frame(raw.data(), raw.size(), f));
  CHECK_EQ(f.dst, e.dst);
  CHECK_EQ(f.dst_bus, e.dst_bus);
  CHECK_EQ(f.src, e.src);
  CHECK_EQ(f.src_bus, e.src_bus);
  CHECK_EQ(f.length, e.length);
  CHECK_EQ(f.pid, 0);
  CHECK_EQ(f.ext, 0);
  CHECK_EQ(f.func, e.func);
  CHECK_EQ(f.payload.size(), e.length);
  CHECK_EQ(f.payload[0], e.payload_head[0]);
  CHECK_EQ(f.payload[1], e.payload_head[1]);
  CHECK_EQ(f.payload[2], e.payload_head[2]);
  // Rebuilding from the parsed fields must reproduce the exact
  // wire bytes, CRC included (all captured frames have pid/ext 0).
  std::vector<uint8_t> rebuilt = build_frame(f.dst, f.dst_bus, f.src, f.src_bus, f.func, f.payload);
  CHECK_BYTES(rebuilt, raw);
}

TEST(frame_broadcast_write_golden) {
  check_frame({kFrameBroadcastWrite, sizeof(kFrameBroadcastWrite),
               0xF1, 0xF1, 0x1F, 0x01, 0x0F, 0x0C, {0x00, 0x03, 0x05}});
}

TEST(frame_read_request_golden) {
  check_frame({kFrameReadRequest, sizeof(kFrameReadRequest),
               0x20, 0x01, 0x1F, 0x01, 0x03, 0x0B, {0x00, 0x03, 0x0A}});
}

TEST(frame_device_info_reply_golden) {
  check_frame({kFrameDeviceInfoReply, sizeof(kFrameDeviceInfoReply),
               0x1F, 0x01, 0x40, 0x01, 0x7B, 0x06, {0x00, 0x01, 0x04}});
  // The payload is the furnace's device-info record: it carries
  // the model string in plain ASCII.
  BusFrame f;
  CHECK(parse_frame(kFrameDeviceInfoReply, sizeof(kFrameDeviceInfoReply), f));
  CHECK_EQ(f.payload[3], 'V');
  CHECK_EQ(f.payload[4], 'A');
  CHECK_EQ(f.payload[5], 'R');
  CHECK_EQ(f.payload[6], 'I');
}

TEST(frame_status_reply_golden) {
  check_frame({kFrameStatusReply, sizeof(kFrameStatusReply),
               0x20, 0x01, 0x40, 0x01, 0x24, 0x06, {0x00, 0x04, 0x02}});
}

TEST(frame_crc_known_answer) {
  // The read request's trailing CRC (0x2A06, little-endian on the
  // wire) over its first 11 bytes.
  CHECK_EQ(bus_crc16(kFrameReadRequest, 11), 0x2A06);
  CHECK_EQ(bus_crc16(kFrameReadRequest, 0), 0x0000);
}

TEST(frame_crc_rejects_corruption) {
  std::vector<uint8_t> raw = vec(kFrameReadRequest, sizeof(kFrameReadRequest));
  std::vector<uint8_t> corrupt = raw;
  corrupt[9] ^= 0xFF;  // flip a payload byte
  CHECK(!frame_crc_valid(corrupt.data(), corrupt.size()));
  corrupt = raw;
  corrupt[corrupt.size() - 1] ^= 0x01;  // flip a CRC bit
  CHECK(!frame_crc_valid(corrupt.data(), corrupt.size()));
}

TEST(frame_parse_bounds) {
  BusFrame f;
  // Too short to hold header + CRC.
  CHECK(!parse_frame(kFrameReadRequest, 9, f));
  CHECK(!frame_crc_valid(kFrameReadRequest, 9));
  CHECK(!frame_crc_valid(nullptr, 20));
  CHECK(!parse_frame(nullptr, 20, f));
  // A len byte claiming more than frame_len holds is refused.
  std::vector<uint8_t> raw = vec(kFrameReadRequest, sizeof(kFrameReadRequest));
  raw[4] = 0x40;
  CHECK(!parse_frame(raw.data(), raw.size(), f));
}
