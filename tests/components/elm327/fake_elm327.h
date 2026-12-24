#pragma once

#include <string>
#include <vector>

#include "esphome/components/elm327/elm327.h"

namespace esphome::elm327::testing {

// An adapter with no transport: records what is written and lets the test play the adapter's part
class FakeElm327 final : public Elm327 {
 public:
  FakeElm327() : Elm327(8) {}
  void connect() { this->connected_(); }
  void disconnect() { this->disconnected_(); }
  void rx(const std::string &text) { this->receive_(reinterpret_cast<const uint8_t *>(text.data()), text.size()); }
  // Stands in for loop(), with a time the test chooses
  void tick(uint32_t now) { this->client_.loop(now); }

  void set_link_enabled(bool enabled) override {
    this->link_enabled = enabled;
    if (!enabled)
      this->stop_client_();  // as Elm327Ble does
  }

  std::vector<std::string> sent;  // without the '\r'
  int reconnects{0};
  bool link_enabled{true};

 protected:
  bool write_bytes(const char *text, size_t len) override {
    this->sent.emplace_back(text, len - 1);
    return true;
  }
  // A real connection drops the link, which then reports the disconnection
  void reconnect() override {
    this->reconnects++;
    this->disconnected_();
  }
};

}  // namespace esphome::elm327::testing
