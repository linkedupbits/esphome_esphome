#pragma once

#include "esphome/components/ble_client/ble_client.h"
#include "esphome/components/elm327/elm327.h"

#ifdef USE_ESP32
#include <esp_gattc_api.h>

namespace esphome::elm327_ble {

// An ELM327 adapter on BLE: one characteristic for both directions, notify for the replies.
class Elm327Ble final : public elm327::Elm327, public ble_client::BLEClientNode {
 public:
  using Elm327::Elm327;
  void dump_config() override;
  void gattc_event_handler(esp_gattc_cb_event_t event, esp_gatt_if_t gattc_if,
                           esp_ble_gattc_cb_param_t *param) override;
  void set_link_enabled(bool enabled) override;

  void set_service_uuid16(uint16_t uuid) { this->service_uuid_ = uuid; }
  void set_char_uuid16(uint16_t uuid) { this->char_uuid_ = uuid; }

 protected:
  bool write_bytes(const char *text, size_t len) override;
  void reconnect() override;

  uint16_t char_handle_{0};
  uint16_t service_uuid_{0xFFE0};
  uint16_t char_uuid_{0xFFE1};
};

}  // namespace esphome::elm327_ble

#endif  // USE_ESP32
