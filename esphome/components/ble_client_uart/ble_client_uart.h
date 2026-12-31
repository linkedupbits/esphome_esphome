#pragma once

#include "esphome/components/ble_client/ble_client.h"
#include "esphome/components/uart/uart_virtual.h"
#include "esphome/core/component.h"

#ifdef USE_ESP32

namespace esphome::ble_client_uart {

namespace espbt = esphome::esp32_ble_tracker;

/// The serial service of a BLE device (HM-10, Nordic UART and alike) as a UART. Connected once notifications are on.
class BLEClientUART final : public uart::VirtualUARTComponent<512>, public Component, public ble_client::BLEClientNode {
 public:
  BLEClientUART(espbt::ESPBTUUID service, espbt::ESPBTUUID notify_char, espbt::ESPBTUUID write_char)
      : service_uuid_(service), notify_uuid_(notify_char), write_uuid_(write_char) {}
  void dump_config() override;

  void write_array(const uint8_t *data, size_t len) override;
  // Written data is with the Bluetooth stack, which does not say when it has arrived.
  uart::UARTFlushResult flush() override { return uart::UARTFlushResult::UART_FLUSH_RESULT_ASSUMED_SUCCESS; }
  bool is_connected() override { return this->connected_; }

  void gattc_event_handler(esp_gattc_cb_event_t event, esp_gatt_if_t gattc_if,
                           esp_ble_gattc_cb_param_t *param) override;

 protected:
  espbt::ESPBTUUID service_uuid_;
  espbt::ESPBTUUID notify_uuid_;
  espbt::ESPBTUUID write_uuid_;
  uint16_t notify_handle_{0};
  uint16_t cccd_handle_{0};  // the descriptor that turns notifications on
  uint16_t write_handle_{0};
  esp_gatt_write_type_t write_type_{ESP_GATT_WRITE_TYPE_RSP};
  bool connected_{false};
};

}  // namespace esphome::ble_client_uart

#endif  // USE_ESP32
