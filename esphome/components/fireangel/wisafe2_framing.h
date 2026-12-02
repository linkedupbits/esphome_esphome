#pragma once

#include <cstddef>
#include <cstdint>

namespace esphome::fireangel {

// Bounds every fixed-size buffer that holds one escaped or unescaped frame, matching the
// original ws2mqtt project's TXBUF_SIZE.
static constexpr size_t WISAFE2_MAX_FRAME_SIZE = 32;

// A frame with no byte received for this long is considered complete even without having seen
// the stop byte - the controller can go silent mid-frame, and nothing else marks "done".
static constexpr uint32_t WISAFE2_FRAME_TIMEOUT_MS = 10;

// Byte-stuffs `len` bytes of `data` in place: WISAFE2_ESCAPE_BYTE always escapes itself, and
// WISAFE2_STOP_BYTE escapes unless it's the very last byte, which by convention is the frame's
// own terminator and must stay literal. `data` must have room for at least `capacity` bytes;
// stops (and returns a truncated length) rather than writing past it. Returns the new length,
// which never exceeds `capacity` and is never less than it would take to represent all of
// `data[0..len)` faithfully only if `capacity` is large enough - callers size `capacity` as
// WISAFE2_MAX_FRAME_SIZE, which is never exceeded by any real WiSafe2 frame.
size_t wisafe2_escape_frame(uint8_t *data, size_t len, size_t capacity);

// Reverses wisafe2_escape_frame in place: an escape byte followed by WISAFE2_ESCAPED_STOP_BYTE
// or WISAFE2_ESCAPED_ESCAPE_BYTE decodes to the stop or escape byte itself. A trailing escape
// byte with nothing after it (a malformed/truncated frame) is passed through literally rather
// than reading past the buffer. Returns the new (shorter or equal) length.
size_t wisafe2_unescape_frame(uint8_t *data, size_t len);

}  // namespace esphome::fireangel
