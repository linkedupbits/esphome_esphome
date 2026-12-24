#include "elm327_ble.h"
#include "esphome/core/application.h"
#include "esphome/core/log.h"

#include <cstring>

#ifdef USE_ESP32

namespace esphome::elm327_ble {

ESPHOME_LOG_TAG(TAG, "elm327_ble");

static constexpr uint32_t RECONNECT_TIMEOUT_ID = 0;
// Time for the disconnection to finish before the link is enabled again after a failed set-up.
static constexpr uint32_t RECONNECT_DELAY_MS = 2000;

void Elm327Ble::setup() {
  this->client_.set_send(bind_method<&Elm327Ble::send_>(this));
  this->client_.set_on_result(bind_method<&Elm327Ble::on_result_>(this));
  this->client_.set_on_error(bind_method<&Elm327Ble::on_error_>(this));
  this->client_.set_on_cycle_end(bind_method<&Elm327Ble::on_cycle_end_>(this));
  this->client_.set_on_setup_failed(bind_method<&Elm327Ble::on_setup_failed_>(this));
#ifdef USE_TEXT_SENSOR
  if (this->raw_response_text_sensor_ != nullptr) {
    size_t name_len = 0;
    for (const auto &q : this->client_.queries())
      name_len = std::max(name_len, strlen(q.name));
    this->raw_buf_ = std::make_unique<char[]>(name_len + 1 + IsoTpAssembler::MAX_MESSAGE_SIZE * 2 + 1);
  }
#endif
}

void Elm327Ble::loop() { this->client_.loop(App.get_loop_component_start_time()); }

void Elm327Ble::update() {
  if (!this->subscribed_) {
    ESP_LOGD(TAG, "Adapter not connected, polling after the next connection");
  }
  this->client_.request_poll();
}

void Elm327Ble::dump_config() {
  ESP_LOGCONFIG(TAG,
                "ELM327 over BLE:\n"
                "  Service: 0x%04X, characteristic: 0x%04X",
                this->service_uuid_, this->char_uuid_);
  for (const auto &q : this->client_.queries()) {
    ESP_LOGCONFIG(TAG, "  Query %s: 0x%03X->0x%03X %s%s", q.name, q.request_id, q.response_id, q.service,
                  q.gate ? LOG_STR_LITERAL(" (gate)") : LOG_STR_LITERAL(""));
  }
  LOG_UPDATE_INTERVAL(this);
#ifdef USE_TEXT_SENSOR
  LOG_TEXT_SENSOR("  ", "Raw response", this->raw_response_text_sensor_);
#endif
}

void Elm327Ble::set_link_enabled(bool enabled) {
  this->cancel_timeout(RECONNECT_TIMEOUT_ID);
  if (!enabled) {
    // Stop at once; subscribed_ stays set so the DISCONNECT event still reports the end of the link.
    this->client_.on_disconnected();
  }
  this->parent()->set_enabled(enabled);
}

bool Elm327Ble::send_(const char *text, size_t len) {
  ESP_LOGV(TAG, "Sending %.*s", static_cast<int>(len - 1), text);  // without the '\r'
  return this->parent()->write_char(this->char_handle_, reinterpret_cast<const uint8_t *>(text), len,
                                    ESP_GATT_WRITE_TYPE_RSP);
}

void Elm327Ble::on_result_(const Query &query, std::span<const uint8_t> data) {
#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_VERBOSE
  char hex[65];  // the first 32 bytes
  format_hex_to(hex, data.data(), data.size());
  ESP_LOGV(TAG, "%s (0x%03X->0x%03X %s): %zu bytes %s", query.name, query.request_id, query.response_id, query.service,
           data.size(), hex);
#endif
#ifdef USE_TEXT_SENSOR
  if (this->raw_response_text_sensor_ != nullptr) {
    size_t pos = strlen(query.name);
    memcpy(this->raw_buf_.get(), query.name, pos);
    this->raw_buf_[pos++] = '=';
    format_hex_to(this->raw_buf_.get() + pos, data.size() * 2 + 1, data.data(), data.size());
    this->raw_response_text_sensor_->publish_state(this->raw_buf_.get(), pos + data.size() * 2);
  }
#endif
#ifdef ELM327_BLE_RESULT_CALLBACK_COUNT
  this->result_callbacks_.call(query, data);
#endif
}

void Elm327Ble::on_error_(bool routine, const char *message) {
  // An ECU that is asleep answers nothing; that is routine, not a warning.
  if (routine) {
    ESP_LOGD(TAG, "%s", message);
  } else {
    ESP_LOGW(TAG, "%s", message);
  }
}

void Elm327Ble::on_cycle_end_(uint32_t replies) {
  ESP_LOGV(TAG, "Poll done, %" PRIu32 " replies", replies);
#ifdef ELM327_BLE_CYCLE_END_CALLBACK_COUNT
  this->cycle_end_callbacks_.call(replies);
#endif
}

void Elm327Ble::on_setup_failed_() {
  ESP_LOGW(TAG, "Adapter set-up failed %u times, reconnecting", ElmClient::MAX_INIT_RETRIES + 1);
  this->parent()->set_enabled(false);
  this->set_timeout(RECONNECT_TIMEOUT_ID, RECONNECT_DELAY_MS, [this]() { this->parent()->set_enabled(true); });
}

void Elm327Ble::gattc_event_handler(esp_gattc_cb_event_t event, esp_gatt_if_t gattc_if,
                                    esp_ble_gattc_cb_param_t *param) {
  switch (event) {
    case ESP_GATTC_DISCONNECT_EVT: {
      // A failed connection attempt also ends up here; only the end of a set-up link is news.
      bool was_up = this->subscribed_;
      this->subscribed_ = false;
      this->char_handle_ = 0;
      this->client_.on_disconnected();
      if (was_up) {
        ESP_LOGW(TAG, "Adapter disconnected");
#ifdef ELM327_BLE_DISCONNECT_CALLBACK_COUNT
        this->disconnect_callbacks_.call();
#endif
      }
      break;
    }
    case ESP_GATTC_SEARCH_CMPL_EVT:
      // The client base writes the CCCD once the registration completes; WRITE_DESCR below confirms it.
      this->char_handle_ = this->parent()->find_char_handle(this->service_uuid_, this->char_uuid_, true);
      break;
    case ESP_GATTC_WRITE_DESCR_EVT:
      if (this->char_handle_ != 0 && !this->subscribed_ && param->write.status == ESP_GATT_OK) {
        this->subscribed_ = true;
        this->node_state = esp32_ble_tracker::ClientState::ESTABLISHED;
        this->client_.on_connected(millis());
      }
      break;
    case ESP_GATTC_NOTIFY_EVT:
      if (param->notify.handle == this->char_handle_)
        this->client_.on_rx(param->notify.value, param->notify.value_len, millis());
      break;
    default:
      break;
  }
}

}  // namespace esphome::elm327_ble

#endif  // USE_ESP32
