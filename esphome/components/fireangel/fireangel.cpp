#include "fireangel.h"
#include "wisafe2_protocol.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

#include <cinttypes>

namespace esphome::fireangel {

ESPHOME_LOG_TAG(TAG, "fireangel");

void FireAngelComponent::on_bytes_received(const uint8_t *data, size_t len) {
  for (size_t i = 0; i < len; i++) {
    const uint8_t b = data[i];
    if (this->rx_frame_len_ < this->rx_frame_.size()) {
      this->rx_frame_[this->rx_frame_len_++] = b;
    }
    this->last_byte_at_ms_.store(millis(), std::memory_order_relaxed);

    // A raw (not byte-stuffed) stop byte can only be the real frame terminator: the encoder
    // always escapes a literal 0x7E that isn't the final byte, so this never fires on data.
    if (b == WISAFE2_STOP_BYTE) {
      this->handle_frame_(this->rx_frame_.data(), this->rx_frame_len_);
      this->rx_frame_len_ = 0;
    }
  }
}

void FireAngelComponent::loop() {
  if (this->rx_frame_len_ == 0)
    return;
  const uint32_t now = App.get_loop_component_start_time();
  if (now - this->last_byte_at_ms_.load(std::memory_order_relaxed) >= WISAFE2_FRAME_TIMEOUT_MS) {
    ESP_LOGW(TAG, "Discarding incomplete frame (%zu bytes, no stop byte within %" PRIu32 "ms)", this->rx_frame_len_,
             WISAFE2_FRAME_TIMEOUT_MS);
    this->rx_frame_len_ = 0;
  }
}

void FireAngelComponent::handle_frame_(uint8_t *data, size_t len) {
  len = wisafe2_unescape_frame(data, len);
  if (len == 0)
    return;
  this->dispatch_(data, len);
}

void FireAngelComponent::dispatch_(const uint8_t *data, size_t len) {
  const uint8_t cmd = data[0];
  switch (cmd) {
    case WISAFE2_CMD_REQUEST_WELCOME:
      ESP_LOGD(TAG, "Controller requested welcome");
      break;
    case WISAFE2_CMD_EVENT_ALARM: {
      if (len < sizeof(WiSafe2EventAlarm))
        break;
      const auto *pkt = reinterpret_cast<const WiSafe2EventAlarm *>(data);
      ESP_LOGI(TAG, "Alarm event from device 0x%06" PRIX32 " (type 0x%02X)", wisafe2_read_device_id(pkt->device_id),
               pkt->device_type);
      break;
    }
    case WISAFE2_CMD_EVENT_ALARM_OFF: {
      if (len < sizeof(WiSafe2EventAlarmOff))
        break;
      const auto *pkt = reinterpret_cast<const WiSafe2EventAlarmOff *>(data);
      ESP_LOGI(TAG, "Alarm off event from device 0x%06" PRIX32, wisafe2_read_device_id(pkt->device_id));
      break;
    }
    case WISAFE2_CMD_EVENT_BUTTON: {
      if (len < sizeof(WiSafe2EventButtonIn))
        break;
      const auto *pkt = reinterpret_cast<const WiSafe2EventButtonIn *>(data);
      ESP_LOGI(TAG, "Test button pressed on device 0x%06" PRIX32, wisafe2_read_device_id(pkt->device_id));
      break;
    }
    case WISAFE2_CMD_ERROR: {
      if (len < sizeof(WiSafe2Error))
        break;
      const auto *pkt = reinterpret_cast<const WiSafe2Error *>(data);
      ESP_LOGD(TAG, "Error/state from device 0x%06" PRIX32 ": flags=0x%02X", wisafe2_read_device_id(pkt->device_id),
               pkt->error_flags);
      break;
    }
    case WISAFE2_CMD_DIAGNOSTIC_RESPONSE: {
      if (len < sizeof(WiSafe2DiagnosticResponse))
        break;
      const auto *pkt = reinterpret_cast<const WiSafe2DiagnosticResponse *>(data);
      ESP_LOGD(TAG, "Diagnostic response: own sid=%u battery=%u/%u rssi=%u", pkt->sid, pkt->battery1, pkt->battery2,
               pkt->rssi);
      break;
    }
    case WISAFE2_CMD_DIAGNOSTIC_DETAILS_REMOTE_ID: {
      if (len < sizeof(WiSafe2DiagnosticDetailsRemoteId))
        break;
      const auto *pkt = reinterpret_cast<const WiSafe2DiagnosticDetailsRemoteId *>(data);
      ESP_LOGD(TAG, "Remote id: sid=%u device_id=0x%06" PRIX32 " type=0x%02X model=0x%04X", pkt->sid,
               wisafe2_read_device_id(pkt->device_id), pkt->device_type, pkt->model);
      break;
    }
    case WISAFE2_CMD_DIAGNOSTIC_DETAILS_RESPONSE:
      this->dispatch_diagnostic_details_(data, len);
      break;
    default:
      ESP_LOGV(TAG, "Unhandled command 0x%02X (%zu bytes)", cmd, len);
      break;
  }
}

void FireAngelComponent::dispatch_diagnostic_details_(const uint8_t *data, size_t len) {
  if (len < 2)
    return;
  const uint8_t subtype = data[1];
  switch (subtype) {
    case WISAFE2_DIAG_UPDATE_SIDMAP: {
      if (len < sizeof(WiSafe2DiagnosticDetailsSidmap))
        break;
      const auto *pkt = reinterpret_cast<const WiSafe2DiagnosticDetailsSidmap *>(data);
      ESP_LOGD(TAG, "SID map update: 0x%016" PRIX64, pkt->sidmap);
      break;
    }
    case WISAFE2_DIAG_REMOTE_STATUS: {
      if (len < sizeof(WiSafe2DiagnosticDetailsRemoteStatus))
        break;
      const auto *pkt = reinterpret_cast<const WiSafe2DiagnosticDetailsRemoteStatus *>(data);
      ESP_LOGD(TAG, "Remote status: sid=%u device_id=0x%06" PRIX32 " battery=%u/%u rssi=%u flags=0x%02X", pkt->sid,
               wisafe2_read_device_id(pkt->device_id), pkt->battery1, pkt->battery2, pkt->rssi, pkt->flags);
      break;
    }
    case WISAFE2_DIAG_NEW_DEVICE: {
      if (len < sizeof(WiSafe2DiagnosticDetailsNewDevice))
        break;
      const auto *pkt = reinterpret_cast<const WiSafe2DiagnosticDetailsNewDevice *>(data);
      ESP_LOGI(TAG, "New device announced: sid=%u device_id=0x%06" PRIX32, pkt->sid,
               wisafe2_read_device_id(pkt->device_id));
      break;
    }
    default:
      ESP_LOGV(TAG, "Unhandled diagnostic details subtype 0x%02X (%zu bytes)", subtype, len);
      break;
  }
}

void FireAngelComponent::dump_config() { ESP_LOGCONFIG(TAG, "FireAngel:"); }

}  // namespace esphome::fireangel
