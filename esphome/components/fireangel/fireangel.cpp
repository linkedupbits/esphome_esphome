#include "fireangel.h"
#include "wisafe2_protocol.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

#include <cinttypes>

namespace esphome::fireangel {

ESPHOME_LOG_TAG(TAG, "fireangel");

// Width of each handshake pulse, about what the ws2mqtt ATmega produces by setting the pin high
// and straight back low; tested on hardware.
static constexpr uint32_t HANDSHAKE_PULSE_US = 4;

void FireAngelComponent::setup() {
  this->cs_pin_->setup();
  this->clk_pin_->setup();
  this->mosi_pin_->setup();
  setup_output_pin(this->miso_pin_, false);
  setup_output_pin(this->handshake_pin_, false);
  this->cs_isr_pin_ = this->cs_pin_->to_isr();
  this->mosi_isr_pin_ = this->mosi_pin_->to_isr();
  this->handshake_isr_pin_ = this->handshake_pin_->to_isr();
  this->selected_ = !this->cs_pin_->digital_read();
  this->clk_pin_->attach_interrupt(&FireAngelComponent::clk_isr_, this, gpio::INTERRUPT_RISING_EDGE);
  this->cs_pin_->attach_interrupt(&FireAngelComponent::cs_isr_, this, gpio::INTERRUPT_ANY_EDGE);
}

// Mode 0: the gateway samples MOSI on each rising clock edge.
void IRAM_ATTR FireAngelComponent::clk_isr_(FireAngelComponent *self) {
  if (!self->selected_)
    return;
  self->rx_shift_ = (self->rx_shift_ << 1) | (self->mosi_isr_pin_.digital_read() ? 1 : 0);
  if (self->rx_bits_ < UINT8_MAX)
    self->rx_bits_++;
}

void IRAM_ATTR FireAngelComponent::cs_isr_(FireAngelComponent *self) {
  const bool selected = !self->cs_isr_pin_.digital_read();
  if (selected == self->selected_)
    return;
  self->selected_ = selected;

  if (selected) {
    self->rx_shift_ = 0;
    self->rx_bits_ = 0;
    return;
  }

  if (self->rx_bits_ == 0)
    return;
  const uint32_t head = self->rx_head_.load(std::memory_order_relaxed);
  if (head - self->rx_tail_.load(std::memory_order_acquire) >= FIREANGEL_RX_RING_SIZE) {
    self->rx_overflows_.fetch_add(1, std::memory_order_relaxed);
  } else {
    self->rx_ring_[head & (FIREANGEL_RX_RING_SIZE - 1)] = (uint16_t(self->rx_bits_) << 8) | self->rx_shift_;
    self->rx_head_.store(head + 1, std::memory_order_release);
  }
  // Tells the controller the byte was taken, as the ws2mqtt ATmega does after every byte.
  self->handshake_isr_pin_.digital_write(true);
  delayMicroseconds(HANDSHAKE_PULSE_US);
  self->handshake_isr_pin_.digital_write(false);
}

void FireAngelComponent::read_rx_ring_(uint32_t now) {
  const uint32_t overflows = this->rx_overflows_.load(std::memory_order_relaxed);
  if (overflows != this->rx_overflows_seen_) {
    ESP_LOGW(TAG, "Receive buffer full, %" PRIu32 " bytes lost; discarding frame",
             overflows - this->rx_overflows_seen_);
    this->rx_overflows_seen_ = overflows;
    this->rx_frame_len_ = 0;
  }

  const uint32_t head = this->rx_head_.load(std::memory_order_acquire);
  uint32_t tail = this->rx_tail_.load(std::memory_order_relaxed);
  for (; tail != head; tail++) {
    const uint16_t entry = this->rx_ring_[tail & (FIREANGEL_RX_RING_SIZE - 1)];
    const uint8_t bits = entry >> 8;
    if (bits != 8) {
      ESP_LOGW(TAG, "Received a byte with %u clock edges instead of 8; discarding frame", bits);
      this->rx_frame_len_ = 0;
      continue;
    }
    this->receive_byte_(entry & 0xFF, now);
  }
  this->rx_tail_.store(tail, std::memory_order_release);
}

void FireAngelComponent::receive_byte_(uint8_t b, uint32_t now) {
  if (this->rx_frame_len_ < this->rx_frame_.size()) {
    this->rx_frame_[this->rx_frame_len_++] = b;
  }
  this->last_byte_at_ms_ = now;

  // A raw (not byte-stuffed) stop byte can only be the real frame terminator: the encoder
  // always escapes a literal 0x7E that isn't the final byte, so this never fires on data.
  if (b == WISAFE2_STOP_BYTE) {
    this->handle_frame_(this->rx_frame_.data(), this->rx_frame_len_);
    this->rx_frame_len_ = 0;
  }
}

void FireAngelComponent::loop() {
  const uint32_t now = App.get_loop_component_start_time();

  this->read_rx_ring_(now);

  if (this->rx_frame_len_ > 0 && now - this->last_byte_at_ms_ >= WISAFE2_FRAME_TIMEOUT_MS) {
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

void FireAngelComponent::dump_config() {
  ESP_LOGCONFIG(TAG, "FireAngel:");
  LOG_PIN("  CS Pin: ", this->cs_pin_);
  LOG_PIN("  CLK Pin: ", this->clk_pin_);
  LOG_PIN("  MOSI Pin: ", this->mosi_pin_);
  LOG_PIN("  MISO Pin: ", this->miso_pin_);
  LOG_PIN("  Handshake Pin: ", this->handshake_pin_);
}

}  // namespace esphome::fireangel
