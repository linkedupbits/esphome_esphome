#include "wisafe2_framing.h"
#include "wisafe2_protocol.h"

#include <algorithm>
#include <cstring>

namespace esphome::fireangel {

size_t wisafe2_escape_frame(uint8_t *data, size_t len, size_t capacity) {
  uint8_t input[WISAFE2_MAX_FRAME_SIZE];
  const size_t copy_len = std::min(len, WISAFE2_MAX_FRAME_SIZE);
  std::memcpy(input, data, copy_len);

  size_t out = 0;
  for (size_t i = 0; i < copy_len && out < capacity; i++) {
    if (input[i] == WISAFE2_ESCAPE_BYTE) {
      data[out++] = WISAFE2_ESCAPE_BYTE;
      if (out == capacity)
        break;
      data[out++] = WISAFE2_ESCAPED_ESCAPE_BYTE;
    } else if (input[i] == WISAFE2_STOP_BYTE && i < copy_len - 1) {
      data[out++] = WISAFE2_ESCAPE_BYTE;
      if (out == capacity)
        break;
      data[out++] = WISAFE2_ESCAPED_STOP_BYTE;
    } else {
      data[out++] = input[i];
    }
  }
  return out;
}

size_t wisafe2_unescape_frame(uint8_t *data, size_t len) {
  size_t out = 0;
  for (size_t i = 0; i < len; i++) {
    uint8_t c = data[i];
    if (c == WISAFE2_ESCAPE_BYTE && i + 1 < len) {
      i++;
      c = data[i] == WISAFE2_ESCAPED_STOP_BYTE ? WISAFE2_STOP_BYTE : WISAFE2_ESCAPE_BYTE;
    }
    data[out++] = c;
  }
  return out;
}

}  // namespace esphome::fireangel
