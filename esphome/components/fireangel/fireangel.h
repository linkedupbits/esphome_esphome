#pragma once

#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "wisafe2_framing.h"

#include <array>
#include <atomic>
#include <cstdint>

namespace esphome::fireangel {

// Received bytes the interrupt handler can hold until loop() reads them: several whole frames.
// A power of two, so the ring index wraps with a mask.
static constexpr size_t FIREANGEL_RX_RING_SIZE = 128;

// Hub for the WiSafe2 mesh protocol (FireAngel smoke/heat/CO alarms), talking to the radio
// module directly over its SPI pins. The module is the SPI controller and clocks one byte per
// chip-select window (mode 0, MSB first, about 62.5 kHz); the gateway reads the bits from pin
// interrupts and pulses the handshake (SD_IRQ) line after each byte the way the ws2mqtt ATmega
// does. This chunk only decodes and logs incoming frames; sending, device discovery and entities
// land in later chunks.
class FireAngelComponent final : public Component {
 public:
  FireAngelComponent(InternalGPIOPin *cs_pin, InternalGPIOPin *clk_pin, InternalGPIOPin *mosi_pin,
                     InternalGPIOPin *miso_pin, InternalGPIOPin *handshake_pin)
      : cs_pin_(cs_pin), clk_pin_(clk_pin), mosi_pin_(mosi_pin), miso_pin_(miso_pin), handshake_pin_(handshake_pin) {}

  void setup() override;
  void loop() override;
  void dump_config() override;

 protected:
  static void cs_isr_(FireAngelComponent *self);
  static void clk_isr_(FireAngelComponent *self);

  void read_rx_ring_(uint32_t now);
  void receive_byte_(uint8_t b, uint32_t now);

  void handle_frame_(uint8_t *data, size_t len);
  void dispatch_(const uint8_t *data, size_t len);
  void dispatch_diagnostic_details_(const uint8_t *data, size_t len);

  InternalGPIOPin *cs_pin_;
  InternalGPIOPin *clk_pin_;
  InternalGPIOPin *mosi_pin_;
  InternalGPIOPin *miso_pin_;
  InternalGPIOPin *handshake_pin_;

  // Interrupt side. Each ring entry is the byte in the low 8 bits and the number of clock edges
  // seen for it in the high 8 bits; anything other than 8 edges means the byte is damaged.
  ISRInternalGPIOPin cs_isr_pin_;
  ISRInternalGPIOPin mosi_isr_pin_;
  ISRInternalGPIOPin handshake_isr_pin_;
  std::array<uint16_t, FIREANGEL_RX_RING_SIZE> rx_ring_{};
  std::atomic<uint32_t> rx_head_{0};  // written only by the interrupt handler
  std::atomic<uint32_t> rx_tail_{0};  // written only by loop()
  std::atomic<uint32_t> rx_overflows_{0};
  uint8_t rx_shift_{0};
  uint8_t rx_bits_{0};
  bool selected_{false};

  // Main loop side.
  std::array<uint8_t, WISAFE2_MAX_FRAME_SIZE> rx_frame_{};
  size_t rx_frame_len_{0};
  uint32_t last_byte_at_ms_{0};
  uint32_t rx_overflows_seen_{0};
};

}  // namespace esphome::fireangel
