#pragma once

#include "esphome/core/component.h"
#include "esphome/core/defines.h"
#include "esphome/core/helpers.h"
#include "esphome/components/ble_client/ble_client.h"
#ifdef USE_TEXT_SENSOR
#include "esphome/components/text_sensor/text_sensor.h"
#endif

#include <memory>
#include <span>

#include "elm_client.h"

#ifdef USE_ESP32
#include <esp_gattc_api.h>

namespace esphome::elm327_ble {

// An ELM327 OBD adapter on BLE (one characteristic for both directions, notify for the replies). Sets the adapter
// up once notifications are on, then on every update() or request_poll() sends each registered UDS query in turn. The
// replies (PCI stripped, the response SID first) go to the result callbacks. Vehicle components register the queries,
// decode the replies and decide when to poll and when to hold the link; this component knows nothing about any vehicle.
class Elm327Ble final : public PollingComponent, public ble_client::BLEClientNode {
 public:
  void setup() override;
  void loop() override;
  void update() override;
  void dump_config() override;

  void gattc_event_handler(esp_gattc_cb_event_t event, esp_gatt_if_t gattc_if,
                           esp_ble_gattc_cb_param_t *param) override;

  // Adds a query to every poll; call before the first connection. `name` and `service` must be string literals.
  // Duplicates (same request_id and service) are ignored, so several entities can ask for the same reply. A gate
  // query goes first for its request_id, and without a positive reply the rest of that poll's queries to the ECU
  // are skipped.
  void add_query(const char *name, uint16_t request_id, uint16_t response_id, const char *service, bool gate) {
    this->client_.add_query({name, request_id, response_id, service, gate});
  }

#ifdef ELM327_BLE_RESULT_CALLBACK_COUNT
  // Every positive reply, in the order received. The data is only valid during the call.
  template<typename F> void add_result_callback(F &&cb) { this->result_callbacks_.add(std::forward<F>(cb)); }
#endif
#ifdef ELM327_BLE_CYCLE_END_CALLBACK_COUNT
  // A poll ended (all queries done, or cut short by a timeout), with its number of positive replies; 0 means
  // nothing answered (asleep, out of range...).
  template<typename F> void add_cycle_end_callback(F &&cb) { this->cycle_end_callbacks_.add(std::forward<F>(cb)); }
#endif
#ifdef ELM327_BLE_DISCONNECT_CALLBACK_COUNT
  // The BLE link to a set-up adapter ended, lost or dropped by set_link_enabled(false).
  template<typename F> void add_disconnect_callback(F &&cb) { this->disconnect_callbacks_.add(std::forward<F>(cb)); }
#endif
  // Polls as soon as the adapter is idle, or right after the next connection's set-up.
  void request_poll() { this->client_.request_poll(); }
  // Sends an AT command (e.g. "ATRV"); see ElmClient::send_command().
  bool send_command(const char *command, ElmClient::ReplyFn done) { return this->client_.send_command(command, done); }
  // Connects to the adapter, or disconnects and stays away. Safe to call from any of the callbacks above.
  void set_link_enabled(bool enabled);
  // Connected, set up, and not polling.
  bool is_ready() const { return this->subscribed_ && this->client_.state() == ElmClient::State::IDLE; }

  void set_service_uuid16(uint16_t uuid) { this->service_uuid_ = uuid; }
  void set_char_uuid16(uint16_t uuid) { this->char_uuid_ = uuid; }
  void set_command_timeout(uint32_t ms) { this->client_.set_command_timeout_ms(ms); }

#ifdef USE_TEXT_SENSOR
  SUB_TEXT_SENSOR(raw_response)
#endif

 protected:
  bool send_(const char *text, size_t len);
  void on_result_(const Query &query, std::span<const uint8_t> data);
  void on_error_(bool routine, const char *message);
  void on_cycle_end_(uint32_t replies);
  void on_setup_failed_();

  ElmClient client_;
#ifdef ELM327_BLE_RESULT_CALLBACK_COUNT
  StaticCallbackManager<ELM327_BLE_RESULT_CALLBACK_COUNT, void(const Query &, std::span<const uint8_t>)>
      result_callbacks_;
#endif
#ifdef ELM327_BLE_CYCLE_END_CALLBACK_COUNT
  StaticCallbackManager<ELM327_BLE_CYCLE_END_CALLBACK_COUNT, void(uint32_t)> cycle_end_callbacks_;
#endif
#ifdef ELM327_BLE_DISCONNECT_CALLBACK_COUNT
  StaticCallbackManager<ELM327_BLE_DISCONNECT_CALLBACK_COUNT, void()> disconnect_callbacks_;
#endif
#ifdef USE_TEXT_SENSOR
  std::unique_ptr<char[]> raw_buf_;  // "<name>=<hex>", allocated in setup() when raw_response is configured
#endif
  uint16_t char_handle_{0};
  uint16_t service_uuid_{0xFFE0};
  uint16_t char_uuid_{0xFFE1};
  bool subscribed_{false};
};

}  // namespace esphome::elm327_ble

#endif  // USE_ESP32
