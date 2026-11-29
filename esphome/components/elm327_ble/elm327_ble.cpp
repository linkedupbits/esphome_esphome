#include "elm327_ble.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

#ifdef USE_ESP32

namespace esphome::elm327_ble {

ESPHOME_LOG_TAG(TAG, "elm327_ble");

void Elm327Ble::setup() {
  this->client_.set_send([this](const std::string &s) { return this->write_(s); });
  this->client_.set_on_error([](const std::string &e) {
    // An ECU that is asleep answers nothing; that is routine, not a warning.
    if (e.find("NO DATA") != std::string::npos || e.find("no response") != std::string::npos ||
        e.find("skipped") != std::string::npos || e.find("CAN ERROR") != std::string::npos) {
      ESP_LOGD(TAG, "%s", e.c_str());
    } else {
      ESP_LOGW(TAG, "%s", e.c_str());
    }
  });
  this->client_.set_on_result([this](const Query &q, const std::vector<uint8_t> &data) {
    std::string hex = to_hex(data);
    ESP_LOGD(TAG, "%s (0x%03X->0x%03X %s): %s", q.name.c_str(), q.request_id, q.response_id, q.service.c_str(),
             hex.c_str());
    if (this->raw_ != nullptr)
      this->raw_->publish_state(q.name + "=" + hex);
    this->cycle_replies_++;
    for (auto &cb : this->on_result_)
      cb(q, data);
  });
}

void Elm327Ble::loop() {
  uint32_t now = millis();
  this->client_.loop(now);
  // If init failed/timed out while the BLE link is still up, retry every 10 s.
  if (this->subscribed_ && this->client_.state() == ElmClient::State::DISCONNECTED &&
      now - this->last_init_attempt_ > 10000) {
    ESP_LOGW(TAG, "Retrying ELM init");
    this->last_init_attempt_ = now;
    this->client_.on_connected(now);
  }
  // A poll cycle ended: finished, or aborted by a timeout or a disconnect.
  if (this->cycle_running_ && this->client_.state() != ElmClient::State::RUNNING) {
    this->cycle_running_ = false;
    for (auto &cb : this->on_cycle_end_)
      cb(this->cycle_replies_);
  }
}

void Elm327Ble::update() {
  if (!this->subscribed_) {
    ESP_LOGD(TAG, "Skipping poll, adapter not connected");
    return;
  }
  if (this->client_.state() != ElmClient::State::IDLE) {
    ESP_LOGD(TAG, "Skipping poll, client busy");
    return;
  }
  this->cycle_replies_ = 0;
  this->cycle_running_ = true;
  this->client_.start_cycle(millis());
}

void Elm327Ble::dump_config() {
  ESP_LOGCONFIG(TAG, "ELM327 over BLE");
  char svc[esp32_ble_tracker::UUID_STR_LEN], chr[esp32_ble_tracker::UUID_STR_LEN];
  ESP_LOGCONFIG(TAG, "  Service: %s, characteristic: %s", this->service_uuid_.to_str(svc),
                this->char_uuid_.to_str(chr));
  for (const auto &q : this->client_.queries()) {
    ESP_LOGCONFIG(TAG, "  Query %s: 0x%03X->0x%03X %s%s", q.name.c_str(), q.request_id, q.response_id,
                  q.service.c_str(), q.gate ? LOG_STR_LITERAL(" (gate)") : LOG_STR_LITERAL(""));
  }
  LOG_UPDATE_INTERVAL(this);
}

bool Elm327Ble::write_(const std::string &text) {
  if (this->char_handle_ == 0 || this->parent() == nullptr)
    return false;
  esp_err_t err = esp_ble_gattc_write_char(
      this->parent()->get_gattc_if(), this->parent()->get_conn_id(), this->char_handle_, text.size(),
      reinterpret_cast<uint8_t *>(const_cast<char *>(text.data())), ESP_GATT_WRITE_TYPE_RSP, ESP_GATT_AUTH_REQ_NONE);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "BLE write failed: %d", err);
  }
  return err == ESP_OK;
}

// Mirrors the notify handling of ESPHome's ble_client text_sensor (register + write CCCD).
void Elm327Ble::gattc_event_handler(esp_gattc_cb_event_t event, esp_gatt_if_t gattc_if,
                                    esp_ble_gattc_cb_param_t *param) {
  switch (event) {
    case ESP_GATTC_OPEN_EVT:
      if (param->open.status == ESP_GATT_OK) {
        ESP_LOGI(TAG, "Adapter connected");
      }
      break;
    case ESP_GATTC_DISCONNECT_EVT: {
      // Only a real link loss is news; a failed connect attempt also ends up here.
      bool was_up = this->subscribed_;
      if (was_up) {
        ESP_LOGW(TAG, "Adapter disconnected");
      }
      this->subscribed_ = false;
      this->char_handle_ = 0;
      this->client_.on_disconnected();
      if (was_up) {
        for (auto &cb : this->on_disconnect_)
          cb();
      }
      break;
    }
    case ESP_GATTC_SEARCH_CMPL_EVT: {
      auto *chr = this->parent()->get_characteristic(this->service_uuid_, this->char_uuid_);
      if (chr == nullptr) {
        char svc[esp32_ble_tracker::UUID_STR_LEN], chr_s[esp32_ble_tracker::UUID_STR_LEN];
        ESP_LOGW(TAG, "Service %s / characteristic %s not found - is this an ELM327 BLE adapter?",
                 this->service_uuid_.to_str(svc), this->char_uuid_.to_str(chr_s));
        break;
      }
      this->char_handle_ = chr->handle;
      esp_err_t err = esp_ble_gattc_register_for_notify(this->parent()->get_gattc_if(),
                                                        this->parent()->get_remote_bda(), chr->handle);
      if (err != ESP_OK) {
        ESP_LOGW(TAG, "register_for_notify failed: %d", err);
      }
      break;
    }
    case ESP_GATTC_REG_FOR_NOTIFY_EVT: {
      auto *desc =
          this->parent()->get_descriptor(this->service_uuid_, this->char_uuid_,
                                         esp32_ble_tracker::ESPBTUUID::from_uint16(ESP_GATT_UUID_CHAR_CLIENT_CONFIG));
      if (desc == nullptr) {
        ESP_LOGW(TAG, "CCCD not found");
        break;
      }
      uint16_t notify_en = 1;
      esp_ble_gattc_write_char_descr(gattc_if, this->parent()->get_conn_id(), desc->handle, sizeof(notify_en),
                                     reinterpret_cast<uint8_t *>(&notify_en), ESP_GATT_WRITE_TYPE_RSP,
                                     ESP_GATT_AUTH_REQ_NONE);
      break;
    }
    case ESP_GATTC_WRITE_DESCR_EVT:
      if (!this->subscribed_ && param->write.status == ESP_GATT_OK) {
        this->subscribed_ = true;
        this->node_state = esp32_ble_tracker::ClientState::ESTABLISHED;
        this->last_init_attempt_ = millis();
        this->client_.on_connected(millis());
      }
      break;
    case ESP_GATTC_NOTIFY_EVT:
      if (param->notify.handle != this->char_handle_)
        break;
      this->client_.on_rx(param->notify.value, param->notify.value_len, millis());
      break;
    default:
      break;
  }
}

}  // namespace esphome::elm327_ble

#endif  // USE_ESP32
