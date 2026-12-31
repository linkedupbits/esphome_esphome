#include "ble_client_uart.h"
#include "esphome/core/log.h"

#ifdef USE_ESP32

#include <algorithm>

namespace esphome::ble_client_uart {

ESPHOME_LOG_TAG(TAG, "ble_client_uart");

// What one write holds at the smallest MTU, which every device accepts.
static constexpr size_t MAX_WRITE_SIZE = 20;

void BLEClientUART::dump_config() {
  char service[espbt::UUID_STR_LEN];
  char notify[espbt::UUID_STR_LEN];
  char write[espbt::UUID_STR_LEN];
  ESP_LOGCONFIG(TAG,
                "BLE Client UART:\n"
                "  Service: %s\n"
                "  Notify characteristic: %s\n"
                "  Write characteristic: %s",
                this->service_uuid_.to_str(service), this->notify_uuid_.to_str(notify),
                this->write_uuid_.to_str(write));
}

void BLEClientUART::write_array(const uint8_t *data, size_t len) {
  if (!this->connected_) {
    ESP_LOGW(TAG, "Not connected, %zu bytes dropped", len);
    return;
  }
  this->debug_tx_(data, len);
  while (len > 0) {
    const size_t chunk = std::min(len, MAX_WRITE_SIZE);
    const esp_err_t err =
        esp_ble_gattc_write_char(this->parent()->get_gattc_if(), this->parent()->get_conn_id(), this->write_handle_,
                                 chunk, const_cast<uint8_t *>(data), this->write_type_, ESP_GATT_AUTH_REQ_NONE);
    if (err != ESP_OK) {
      ESP_LOGW(TAG, "Write failed, status=%d", err);
      return;  // the rest would arrive with a gap in it
    }
    data += chunk;
    len -= chunk;
  }
}

void BLEClientUART::gattc_event_handler(esp_gattc_cb_event_t event, esp_gatt_if_t gattc_if,
                                        esp_ble_gattc_cb_param_t *param) {
  switch (event) {
    case ESP_GATTC_DISCONNECT_EVT:
      this->connected_ = false;
      this->notify_handle_ = this->cccd_handle_ = this->write_handle_ = 0;
      break;
    case ESP_GATTC_SEARCH_CMPL_EVT: {
      auto *write = this->parent()->get_characteristic(this->service_uuid_, this->write_uuid_);
      if (write == nullptr) {
        ESP_LOGW(TAG, "Write characteristic not found");
        break;
      }
      this->write_handle_ = write->handle;
      this->write_type_ =
          (write->properties & ESP_GATT_CHAR_PROP_BIT_WRITE) ? ESP_GATT_WRITE_TYPE_RSP : ESP_GATT_WRITE_TYPE_NO_RSP;
      // The BLE client then turns notifications on at the device, which WRITE_DESCR below confirms
      auto *notify = this->parent()->get_characteristic(this->service_uuid_, this->notify_uuid_);
      if (notify == nullptr) {
        ESP_LOGW(TAG, "Notify characteristic not found");
        break;
      }
      this->notify_handle_ = notify->handle;
      if (const esp_err_t err = this->parent()->register_for_notify(notify->handle); err != ESP_OK)
        ESP_LOGW(TAG, "Registering for notifications failed, status=%d", err);
      if (auto *cccd = this->parent()->get_config_descriptor(this->notify_handle_); cccd != nullptr) {
        this->cccd_handle_ = cccd->handle;
      } else {
        ESP_LOGW(TAG, "Characteristic has no notifications to turn on");
      }
      break;
    }
    case ESP_GATTC_WRITE_DESCR_EVT:
      // Other nodes of the BLE client write descriptors too
      if (this->cccd_handle_ == 0 || param->write.handle != this->cccd_handle_ || this->connected_)
        break;
      if (param->write.status != ESP_GATT_OK) {
        ESP_LOGW(TAG, "Device refused to turn notifications on, status=%d", param->write.status);
        break;
      }
      this->rx_.clear();
      this->node_state = espbt::ClientState::ESTABLISHED;
      this->connected_ = true;
      break;
    case ESP_GATTC_NOTIFY_EVT:
      if (param->notify.handle == this->notify_handle_ && this->connected_ &&
          !this->inject_rx(param->notify.value, param->notify.value_len)) {
        ESP_LOGW(TAG, "RX buffer full, %u bytes dropped", param->notify.value_len);
      }
      break;
    default:
      break;
  }
}

}  // namespace esphome::ble_client_uart

#endif  // USE_ESP32
