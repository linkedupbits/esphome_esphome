#pragma once

#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/components/spi_peripheral/spi_peripheral.h"
#ifdef USE_BINARY_SENSOR
#include "esphome/components/binary_sensor/binary_sensor.h"
#endif
#ifdef USE_FIREANGEL_LAST_SEEN
#include "esphome/components/text_sensor/text_sensor.h"
#include "esphome/components/time/real_time_clock.h"
#endif
#include "wisafe2_framing.h"
#include "wisafe2_protocol.h"

#include <array>
#include <atomic>
#include <cstdint>

namespace esphome::fireangel {

// Bounds the TX queue: a handful of in-flight requests is always enough for this protocol's own
// request/response cadence (discovery queries one sid at a time), so this isn't exposed as a
// user-facing option.
static constexpr size_t FIREANGEL_TX_QUEUE_SIZE = 8;

// Received bytes the interrupt handler can hold until loop() reads them: several whole frames.
// A power of two, so the ring index wraps with a mask.
static constexpr size_t FIREANGEL_RX_RING_SIZE = 128;

// Minimum gap between two frames sent to the controller, matching the original ws2mqtt project's
// TX_MESSAGE_DELAY.
static constexpr uint32_t WISAFE2_TX_PACING_MS = 500;

// A frame the controller has not finished clocking out within this time is abandoned.
static constexpr uint32_t WISAFE2_TX_TIMEOUT_MS = 500;

// Times a frame is offered, WISAFE2_TX_TIMEOUT_MS apart, before it is dropped. On hardware the
// radio module ignored the handshake for a while after a quiet spell or a slot query.
static constexpr uint8_t WISAFE2_TX_ATTEMPTS = 10;

// How long to wait for a slot's answer before asking the next slot. On hardware the radio module
// refused frames for about 2 s after taking a slot query, and answers came 4 s to over 30 s
// later; a late answer is still decoded, it just no longer holds up the next query.
static constexpr uint32_t WISAFE2_SLOT_QUERY_TIMEOUT_MS = 5000;

// How often the discovery sequence (own sid + sid map) reruns, to notice devices that joined the
// mesh since the last pass, matching the original project's QUERY_NEW_DEVICES_INTERVAL.
static constexpr uint32_t WISAFE2_DISCOVERY_INTERVAL_MS = 60000;

// A slot that has missed n answers in a row is asked only on every 2^n-th discovery pass, at
// most every 2^5 = 32 passes (about half an hour), so a slot that never answers (an alarm out of
// range, or a mesh member that does not take queries) costs little radio time.
static constexpr uint8_t WISAFE2_SLOT_BACKOFF_MAX_SHIFT = 5;

// One alarm on the WiSafe2 network, listed in the configuration by its device id.
class FireAngelAlarm final {
 public:
  explicit FireAngelAlarm(uint32_t address) : address_(address) {}
  uint32_t get_address() const { return this->address_; }
  // The mesh slot the alarm was last heard in, or WISAFE2_SID_NOT_CONNECTED before that.
  uint8_t get_sid() const { return this->sid_; }
  void set_sid(uint8_t sid) { this->sid_ = sid; }

#ifdef USE_FIREANGEL_LAST_SEEN
  void publish_last_seen(const char *timestamp, size_t len) {
    PUBLISH_STATE(this->last_seen_text_sensor_, timestamp, len);
  }
  SUB_TEXT_SENSOR(last_seen)
#endif

#ifdef USE_BINARY_SENSOR
  void publish_alarm(bool state) { PUBLISH_STATE(this->alarm_binary_sensor_, state); }
  // An alarm reports no ongoing alarm when asked for its status, so one that answers is assumed
  // quiet until it sends an alarm event, as ws2mqtt does.
  void publish_reachable();
  void publish_flags(uint8_t flags);

  SUB_BINARY_SENSOR(alarm)
  SUB_BINARY_SENSOR(battery_low)
  SUB_BINARY_SENSOR(radio_module_battery_low)
  SUB_BINARY_SENSOR(docked)
  SUB_BINARY_SENSOR(fault)
#endif

 protected:
  const uint32_t address_;
  uint8_t sid_{WISAFE2_SID_NOT_CONNECTED};
};

// Hub for the WiSafe2 mesh protocol (FireAngel smoke/heat/CO alarms), talking to the radio
// module over an SPI peripheral bus. The module is the SPI controller and clocks one byte per
// chip-select window (mode 0, MSB first, about 62.5 kHz); the gateway drives the handshake
// (SD_IRQ) line from the bus's transaction hooks the way the ws2mqtt ATmega does.
// Decodes and logs incoming frames, answers the controller's welcome handshake, and runs the
// discovery sequence that learns which mesh slot ids (sids) are present and resolves each to its
// stable device id.
class FireAngelComponent final : public Component {
 public:
  // The hooks are set here because the bus's setup() runs first.
  FireAngelComponent(spi_peripheral::SPIPeripheralComponent *bus, InternalGPIOPin *handshake_pin, uint32_t device_id,
                     uint16_t model, uint8_t device_type)
      : bus_(bus), handshake_pin_(handshake_pin), device_id_(device_id), model_(model), device_type_(device_type) {
    bus->set_transaction_hooks({this, &FireAngelComponent::pre_hook}, {this, &FireAngelComponent::post_hook});
  }

  void setup() override;
  void loop() override;
  void dump_config() override;

  // Makes every alarm on the network run its test, as pressing a test button does.
  void test_all();
  // Starts a real alarm on every device on the network, reported as coming from a device of this
  // type (WISAFE2_DEVICE_TYPE_SMOKE, _HEAT or _CO) that detected a fire or CO. Like a test, it
  // reaches every alarm whatever the type. It sounds until silenced. Sent during the alarms' hush
  // period, it is held and sounds when that ends, minutes later; on hardware a silence sent in
  // the meantime did not cancel it.
  void start_alarm(uint8_t device_type);
  // Silences every sounding alarm on the network, smoke and heat alarms as well as CO alarms.
  void silence();
  // Asks one alarm for its status now; the answer comes seconds to minutes later.
  void refresh(FireAngelAlarm *alarm);

  SLOT_LIST(FireAngelAlarm, alarms_, register_alarm, FIREANGEL_ALARM_COUNT)
#ifdef USE_FIREANGEL_LAST_SEEN
  void set_time(time::RealTimeClock *time) { this->time_ = time; }
#endif

 protected:
  static constexpr uint8_t NO_TX_SLOT = UINT8_MAX;

  static void pre_hook(void *arg, const spi_peripheral::TransactionInfo &info);
  static void post_hook(void *arg, const spi_peripheral::TransactionInfo &info);

  void read_rx_ring_(uint32_t now);
  void receive_byte_(uint8_t b, uint32_t now);
  void start_tx_(uint32_t now);
  void tx_timed_out_();

  void handle_frame_(uint8_t *data, size_t len);
  void dispatch_(const uint8_t *data, size_t len);
  void dispatch_diagnostic_details_(const uint8_t *data, size_t len);

  void enqueue_tx_(const uint8_t *data, size_t len);
  void send_welcome_response_();
  void send_silence_(uint8_t group);
  void send_diagnostic_request_();
  void send_query_sidmap_();
  void send_query_diagnostic_details_(uint8_t sid, uint8_t subsubtype);
  void queue_slot_query_(uint8_t sid);
  void slot_answered_(uint8_t sid, uint8_t subsubtype);
  void send_next_slot_query_(uint32_t now);
  void run_discovery_(uint32_t now);
  // The configured alarm with this device id, or nullptr; stamps its last-seen time and, when the
  // frame carries one (sid < 64), notes its slot.
  FireAngelAlarm *heard_from_(uint32_t address, uint8_t sid);
  void found_device_(uint32_t address, uint8_t sid, uint8_t device_type, uint16_t model);

  spi_peripheral::SPIPeripheralComponent *bus_;
  InternalGPIOPin *handshake_pin_;
#ifdef USE_FIREANGEL_LAST_SEEN
  time::RealTimeClock *time_{nullptr};
#endif
  const uint32_t device_id_;
  const uint16_t model_;
  const uint8_t device_type_;

  // Interrupt side. Each ring entry is the byte in the low 8 bits and the number of clock edges
  // seen for it in the high 8 bits (capped at 255); anything other than 8 means the byte is damaged.
  ISRInternalGPIOPin handshake_isr_pin_;
  std::array<uint16_t, FIREANGEL_RX_RING_SIZE> rx_ring_{};
  std::atomic<uint32_t> rx_head_{0};  // written only by the interrupt handler
  std::atomic<uint32_t> rx_tail_{0};  // written only by loop()
  std::atomic<uint32_t> rx_overflows_{0};
  std::atomic<uint32_t> tx_damaged_{0};  // sent bytes that did not have 8 clock edges
  std::array<uint8_t, WISAFE2_MAX_FRAME_SIZE> tx_buf_{};
  // Guards the sending state and the handshake between loop() and the hooks.
  portMUX_TYPE tx_lock_ = portMUX_INITIALIZER_UNLOCKED;
  // Set by loop() once tx_buf_ holds a frame; cleared by the post hook after the last byte, or by
  // loop() on WISAFE2_TX_TIMEOUT_MS.
  std::atomic<bool> tx_active_{false};
  uint8_t tx_len_{0};
  uint8_t tx_pos_{0};
  // The bus slot that holds tx_buf_[tx_pos_], or NO_TX_SLOT.
  uint8_t tx_slot_{NO_TX_SLOT};
  bool loaded_tx_{false};    // the loaded slot sends tx_buf_[tx_pos_]
  bool ack_pending_{false};  // a byte was received and the controller waits for the handshake pulse

  // Main loop side.
  std::array<uint8_t, WISAFE2_MAX_FRAME_SIZE> rx_frame_{};
  size_t rx_frame_len_{0};
  uint32_t last_byte_at_ms_{0};
  uint32_t rx_overflows_seen_{0};
  uint32_t tx_damaged_seen_{0};

  struct TxFrame {
    std::array<uint8_t, WISAFE2_MAX_FRAME_SIZE> data{};
    uint8_t len{0};
    uint8_t attempts{0};
  };
  std::array<TxFrame, FIREANGEL_TX_QUEUE_SIZE> tx_queue_{};
  size_t tx_head_{0};
  size_t tx_count_{0};
  uint32_t last_tx_at_ms_{0};
  uint8_t tx_attempts_{0};  // attempts made so far at the frame in tx_buf_

  // One bit per sid (0-63) whose identity, and whose status, has arrived. A sid in a sid map that
  // is missing either is asked again at the next discovery, so a dropped query or a slot that was
  // out of range is retried.
  uint64_t identified_sids_{0};
  uint64_t status_known_sids_{0};
  // Unanswered queries in a row, per sid, capped at WISAFE2_SLOT_BACKOFF_MAX_SHIFT.
  std::array<uint8_t, 64> slot_misses_{};
  uint32_t discovery_pass_{0};
  // One bit per sid still to be asked for its identity, and for its status.
  uint64_t pending_id_sids_{0};
  uint64_t pending_state_sids_{0};
  uint32_t last_discovery_at_ms_{0};
  uint32_t slot_query_at_ms_{0};
  uint8_t own_sid_{WISAFE2_SID_NOT_CONNECTED};
  // The sid whose answer is awaited, or WISAFE2_SID_NOT_CONNECTED when no slot query is out.
  uint8_t awaiting_sid_{WISAFE2_SID_NOT_CONNECTED};
  uint8_t awaiting_subsubtype_{0};
  // A diagnostic request is out and its answer has not arrived. Any other diagnostic response is
  // one the radio module sent unasked, which the C19HOP bridge reads as a missing-device event.
  bool diagnostic_requested_{false};
};

}  // namespace esphome::fireangel
