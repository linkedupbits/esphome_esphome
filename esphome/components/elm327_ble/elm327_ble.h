#pragma once

#include "esphome/core/component.h"
#include "esphome/components/ble_client/ble_client.h"
#include "esphome/components/esp32_ble_tracker/esp32_ble_tracker.h"
#include "esphome/components/text_sensor/text_sensor.h"

#include <functional>
#include <vector>

#include "elm_client.h"

#ifdef USE_ESP32
#include <esp_gattc_api.h>

namespace esphome {
namespace elm327_ble {

// An ELM327 OBD adapter on BLE (LELink2: service 0xFFE0, characteristic 0xFFE1 for both
// directions, notify for replies). Sets the adapter up once the notify subscription is active,
// then on every update() sends each registered UDS query in turn and reports the replies
// (PCI stripped, byte 0 = response SID) to the result callbacks. Vehicle-specific components
// register their queries and decode the replies; this component knows nothing about any car.
class Elm327Ble : public PollingComponent, public ble_client::BLEClientNode {
 public:
  using ResultCallback = std::function<void(const Query &, const std::vector<uint8_t> &)>;
  using CycleEndCallback = std::function<void(uint32_t replies)>;
  using DisconnectCallback = std::function<void()>;

  void setup() override;
  void loop() override;
  void update() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::DATA; }

  void gattc_event_handler(esp_gattc_cb_event_t event, esp_gatt_if_t gattc_if,
                           esp_ble_gattc_cb_param_t *param) override;

  // Adds a query to every poll. Duplicates (same request_id and service) are ignored, so
  // several entities can ask for the same reply. A gate query goes first for its request_id,
  // and when it gets no positive reply the rest of that cycle's queries to the ECU are skipped.
  void add_query(const std::string &name, uint16_t request_id, uint16_t response_id, const std::string &service,
                 bool gate = false) {
    Query q{name, request_id, response_id, service};
    q.gate = gate;
    this->client_.add_query(std::move(q));
  }

  // Every positive reply, in the order received.
  void add_on_result_callback(ResultCallback cb) { this->on_result_.push_back(std::move(cb)); }
  // A poll cycle ended (all queries done, or aborted by a timeout or disconnect), with the
  // number of positive replies it got. 0 = nothing answered (car asleep, out of range...).
  void add_on_cycle_end_callback(CycleEndCallback cb) { this->on_cycle_end_.push_back(std::move(cb)); }
  // The BLE link to the adapter was lost.
  void add_on_disconnect_callback(DisconnectCallback cb) { this->on_disconnect_.push_back(std::move(cb)); }

  void set_service_uuid16(uint16_t uuid) { this->service_uuid_ = esp32_ble_tracker::ESPBTUUID::from_uint16(uuid); }
  void set_char_uuid16(uint16_t uuid) { this->char_uuid_ = esp32_ble_tracker::ESPBTUUID::from_uint16(uuid); }
  void set_command_timeout(uint32_t ms) { this->client_.set_command_timeout_ms(ms); }
  void set_raw_text_sensor(text_sensor::TextSensor *s) { this->raw_ = s; }

  bool is_ready() const { return this->subscribed_ && this->client_.state() == ElmClient::State::IDLE; }

 protected:
  bool write_(const std::string &text);

  ElmClient client_;
  std::vector<ResultCallback> on_result_;
  std::vector<CycleEndCallback> on_cycle_end_;
  std::vector<DisconnectCallback> on_disconnect_;
  text_sensor::TextSensor *raw_{nullptr};
  uint16_t char_handle_{0};
  uint32_t last_init_attempt_{0};
  uint32_t cycle_replies_{0};
  bool cycle_running_{false};
  bool subscribed_{false};
  esp32_ble_tracker::ESPBTUUID service_uuid_{esp32_ble_tracker::ESPBTUUID::from_uint16(0xFFE0)};
  esp32_ble_tracker::ESPBTUUID char_uuid_{esp32_ble_tracker::ESPBTUUID::from_uint16(0xFFE1)};
};

}  // namespace elm327_ble
}  // namespace esphome

#endif  // USE_ESP32
