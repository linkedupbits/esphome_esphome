#include "elm327_ble.h"
#include "esphome/core/log.h"

#ifdef USE_ESP32

namespace esphome::elm327_ble {

ESPHOME_LOG_TAG(TAG, "elm327_ble");

static constexpr uint32_t RECONNECT_TIMEOUT_ID = 0;
// Time for the disconnection to finish before the link is enabled again after a failed set-up.
static constexpr uint32_t RECONNECT_DELAY_MS = 2000;

void Elm327Ble::dump_config() {
  ESP_LOGCONFIG(TAG,
                "ELM327 over BLE:\n"
                "  Service: 0x%04X, characteristic: 0x%04X",
                this->service_uuid_, this->char_uuid_);
  Elm327::dump_config();
}

void Elm327Ble::set_link_enabled(bool enabled) {
  this->cancel_timeout(RECONNECT_TIMEOUT_ID);
  if (!enabled) {
    // Stop at once; the DISCONNECT event still reports the end of the link.
    this->stop_client_();
  }
  this->parent()->set_enabled(enabled);
}

bool Elm327Ble::write_bytes(const char *text, size_t len) {
  ESP_LOGV(TAG, "Sending %.*s", static_cast<int>(len - 1), text);  // without the '\r'
  return this->parent()->write_char(this->char_handle_, reinterpret_cast<const uint8_t *>(text), len,
                                    ESP_GATT_WRITE_TYPE_RSP);
}

void Elm327Ble::reconnect() {
  this->parent()->set_enabled(false);
  this->set_timeout(RECONNECT_TIMEOUT_ID, RECONNECT_DELAY_MS, [this]() { this->parent()->set_enabled(true); });
}

void Elm327Ble::gattc_event_handler(esp_gattc_cb_event_t event, esp_gatt_if_t gattc_if,
                                    esp_ble_gattc_cb_param_t *param) {
  switch (event) {
    case ESP_GATTC_DISCONNECT_EVT:
      this->char_handle_ = 0;
      this->disconnected_();
      break;
    case ESP_GATTC_SEARCH_CMPL_EVT:
      // The client base writes the CCCD once the registration completes; WRITE_DESCR below confirms it.
      this->char_handle_ = this->parent()->find_char_handle(this->service_uuid_, this->char_uuid_, true);
      break;
    case ESP_GATTC_WRITE_DESCR_EVT:
      if (this->char_handle_ != 0 && !this->link_up_ && param->write.status == ESP_GATT_OK) {
        this->node_state = esp32_ble_tracker::ClientState::ESTABLISHED;
        this->connected_();
      }
      break;
    case ESP_GATTC_NOTIFY_EVT:
      if (param->notify.handle == this->char_handle_)
        this->receive_(param->notify.value, param->notify.value_len);
      break;
    default:
      break;
  }
}

}  // namespace esphome::elm327_ble

#endif  // USE_ESP32
