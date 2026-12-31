#pragma once

#include <string>
#include <vector>

#include "esphome/components/uart/uart_virtual.h"

namespace esphome::elm327::testing {

// The UART with the adapter at its other end: records what is written and lets the test answer
class FakeAdapter final : public uart::VirtualUARTComponent<256> {
 public:
  void write_array(const uint8_t *data, size_t len) override {
    EXPECT_EQ(data[len - 1], '\r');
    this->sent.emplace_back(reinterpret_cast<const char *>(data), len - 1);
  }
  uart::UARTFlushResult flush() override { return uart::UARTFlushResult::UART_FLUSH_RESULT_SUCCESS; }
  bool is_connected() override { return this->connected; }
  void rx(const std::string &text) {
    EXPECT_TRUE(this->inject_rx(reinterpret_cast<const uint8_t *>(text.data()), text.size()));
  }

  std::vector<std::string> sent;  // without the '\r'
  bool connected{false};
};

}  // namespace esphome::elm327::testing
