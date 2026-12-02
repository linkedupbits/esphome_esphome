#pragma once

#include "esphome/core/component.h"
#include "esphome/components/spi_peripheral/spi_peripheral.h"
#include "wisafe2_framing.h"

#include <array>
#include <atomic>

namespace esphome::fireangel {

// Hub for the WiSafe2 mesh protocol (FireAngel smoke/heat/CO alarms), talking to the radio
// module over an spi_peripheral bus. This chunk only decodes and logs incoming frames; sending,
// device discovery and entities land in later chunks.
class FireAngelComponent : public Component, public spi_peripheral::SPIPeripheralDevice {
 public:
  explicit FireAngelComponent(spi_peripheral::SPIPeripheralComponent *bus) : bus_(bus) {}

  void loop() override;
  void dump_config() override;

  // SPIPeripheralDevice - called from the bus's transaction-pump task, not the main loop.
  void on_bytes_received(const uint8_t *data, size_t len) override;

 protected:
  void handle_frame_(uint8_t *data, size_t len);
  void dispatch_(const uint8_t *data, size_t len);
  void dispatch_diagnostic_details_(const uint8_t *data, size_t len);

  spi_peripheral::SPIPeripheralComponent *bus_;

  std::array<uint8_t, WISAFE2_MAX_FRAME_SIZE> rx_frame_{};
  size_t rx_frame_len_{0};
  // Written from the pump task (on_bytes_received), read from the main loop: a timestamp, so a
  // plain atomic store/load is enough without a lock.
  std::atomic<uint32_t> last_byte_at_ms_{0};
};

}  // namespace esphome::fireangel
