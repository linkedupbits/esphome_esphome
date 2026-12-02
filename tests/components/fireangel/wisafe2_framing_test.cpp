#include "esphome/components/fireangel/wisafe2_framing.h"
#include "esphome/components/fireangel/wisafe2_protocol.h"

#include <cstring>
#include <gtest/gtest.h>

namespace esphome::fireangel::testing {

size_t escape_in_place(uint8_t *data, size_t len, size_t capacity) { return wisafe2_escape_frame(data, len, capacity); }

TEST(WiSafe2Framing, PlainBytesAreUnchanged) {
  uint8_t frame[] = {0xD1, 0x7E};
  size_t len = escape_in_place(frame, sizeof(frame), sizeof(frame));
  ASSERT_EQ(len, 2u);
  EXPECT_EQ(frame[0], 0xD1);
  EXPECT_EQ(frame[1], WISAFE2_STOP_BYTE);
}

TEST(WiSafe2Framing, EscapeByteAlwaysEscapesItself) {
  uint8_t frame[] = {0x7D, 0x01, 0x7E};
  uint8_t buf[WISAFE2_MAX_FRAME_SIZE];
  std::memcpy(buf, frame, sizeof(frame));
  size_t len = escape_in_place(buf, sizeof(frame), sizeof(buf));
  ASSERT_EQ(len, 4u);
  EXPECT_EQ(buf[0], WISAFE2_ESCAPE_BYTE);
  EXPECT_EQ(buf[1], WISAFE2_ESCAPED_ESCAPE_BYTE);
  EXPECT_EQ(buf[2], 0x01);
  EXPECT_EQ(buf[3], WISAFE2_STOP_BYTE);
}

TEST(WiSafe2Framing, StopByteMidFrameIsEscaped) {
  uint8_t frame[] = {0x12, 0x7E, 0x34, 0x7E};  // the 0x7E at index 1 is mid-frame data
  uint8_t buf[WISAFE2_MAX_FRAME_SIZE];
  std::memcpy(buf, frame, sizeof(frame));
  size_t len = escape_in_place(buf, sizeof(frame), sizeof(buf));
  ASSERT_EQ(len, 5u);
  EXPECT_EQ(buf[0], 0x12);
  EXPECT_EQ(buf[1], WISAFE2_ESCAPE_BYTE);
  EXPECT_EQ(buf[2], WISAFE2_ESCAPED_STOP_BYTE);
  EXPECT_EQ(buf[3], 0x34);
  EXPECT_EQ(buf[4], WISAFE2_STOP_BYTE);  // the final byte, left literal as the frame terminator
}

TEST(WiSafe2Framing, EscapeStopsCleanlyAtCapacity) {
  // Every byte needs escaping, so the output would need 6 bytes; give it room for only 4.
  uint8_t frame[] = {0x7D, 0x7D, 0x7D};
  uint8_t buf[6] = {};
  std::memcpy(buf, frame, sizeof(frame));
  size_t len = escape_in_place(buf, sizeof(frame), 4);
  EXPECT_LE(len, 4u);
}

TEST(WiSafe2Framing, UnescapeReversesEscaping) {
  uint8_t original[] = {0x12, 0x7E, 0x34, 0x7D, 0x56, 0x7E};
  uint8_t buf[WISAFE2_MAX_FRAME_SIZE];
  std::memcpy(buf, original, sizeof(original));
  size_t escaped_len = escape_in_place(buf, sizeof(original), sizeof(buf));

  size_t unescaped_len = wisafe2_unescape_frame(buf, escaped_len);
  ASSERT_EQ(unescaped_len, sizeof(original));
  EXPECT_EQ(memcmp(buf, original, sizeof(original)), 0);
}

TEST(WiSafe2Framing, TrailingLoneEscapeByteIsPassedThroughSafely) {
  // A malformed/truncated frame: an escape byte with nothing after it. ASan would catch an
  // out-of-bounds read here if the bounds check were missing.
  uint8_t buf[] = {0x12, WISAFE2_ESCAPE_BYTE};
  size_t len = wisafe2_unescape_frame(buf, sizeof(buf));
  ASSERT_EQ(len, 2u);
  EXPECT_EQ(buf[0], 0x12);
  EXPECT_EQ(buf[1], WISAFE2_ESCAPE_BYTE);
}

TEST(WiSafe2Framing, DeviceIdRoundTrips) {
  uint8_t bytes[3] = {};
  wisafe2_write_device_id(bytes, 0x317E33);
  EXPECT_EQ(wisafe2_read_device_id(bytes), 0x317E33u);
}

}  // namespace esphome::fireangel::testing
