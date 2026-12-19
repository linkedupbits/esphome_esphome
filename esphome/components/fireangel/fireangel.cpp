#include "fireangel.h"
#include "wisafe2_protocol.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

#include <algorithm>
#include <cinttypes>
#include <cstring>

namespace esphome::fireangel {

ESPHOME_LOG_TAG(TAG, "fireangel");

// Placeholder values with no documented meaning upstream, carried over unchanged from the
// original ws2mqtt project's hardcoded gateway identity.
static constexpr uint8_t WISAFE2_WELCOME_FLAGS = 0x05;
static constexpr uint16_t WISAFE2_WELCOME_FIRMWARE = 0x1234;

// Width of each handshake pulse, about what the ws2mqtt ATmega produces by setting the pin high
// and straight back low; tested on hardware.
static constexpr uint32_t HANDSHAKE_PULSE_US = 4;

void FireAngelComponent::setup() {
  setup_output_pin(this->handshake_pin_, false);
  this->handshake_isr_pin_ = this->handshake_pin_->to_isr();
  this->run_discovery_(millis());
}

// The bus loaded the next slot. The controller clocks nothing until the handshake rises, so this
// is where a received byte is acknowledged, or the controller asked to clock out a byte to send.
void IRAM_ATTR FireAngelComponent::pre_hook(void *arg, const spi_peripheral::TransactionInfo &info) {
  auto *self = static_cast<FireAngelComponent *>(arg);
  portENTER_CRITICAL_ISR(&self->tx_lock_);
  const bool ack = self->ack_pending_;
  self->ack_pending_ = false;
  self->loaded_tx_ = self->tx_active_.load(std::memory_order_relaxed) && info.slot == self->tx_slot_;
  if (self->loaded_tx_) {
    // As ws2mqtt: the handshake dropped when the last byte ended and rises again while bytes remain.
    delayMicroseconds(HANDSHAKE_PULSE_US);
    self->handshake_isr_pin_.digital_write(true);
  } else if (ack) {
    // Tells the controller the byte was taken, as the ws2mqtt ATmega does after every byte.
    self->handshake_isr_pin_.digital_write(true);
    delayMicroseconds(HANDSHAKE_PULSE_US);
    self->handshake_isr_pin_.digital_write(false);
  }
  portEXIT_CRITICAL_ISR(&self->tx_lock_);
}

void IRAM_ATTR FireAngelComponent::post_hook(void *arg, const spi_peripheral::TransactionInfo &info) {
  auto *self = static_cast<FireAngelComponent *>(arg);
  portENTER_CRITICAL_ISR(&self->tx_lock_);
  const bool sent = self->loaded_tx_;
  self->loaded_tx_ = false;
  if (info.slot == self->tx_slot_)
    self->tx_slot_ = NO_TX_SLOT;
  const bool active = self->tx_active_.load(std::memory_order_relaxed);
  // A byte loaded for a frame loop() has since abandoned was clocked by the controller on its own,
  // so it is a received byte.
  if (sent && active) {
    // Whatever the controller clocks in while the gateway sends is ignored.
    self->handshake_isr_pin_.digital_write(false);
    if (info.bits != 8)
      self->tx_damaged_.fetch_add(1, std::memory_order_relaxed);
    if (++self->tx_pos_ >= self->tx_len_) {
      self->tx_active_.store(false, std::memory_order_release);
    } else {
      self->tx_slot_ = self->bus_->set_next_tx_bytes(&self->tx_buf_[self->tx_pos_], 1);
    }
  } else {
    if (info.bits > 0) {
      const uint32_t head = self->rx_head_.load(std::memory_order_relaxed);
      if (head - self->rx_tail_.load(std::memory_order_acquire) >= FIREANGEL_RX_RING_SIZE) {
        self->rx_overflows_.fetch_add(1, std::memory_order_relaxed);
      } else {
        const uint16_t bits = std::min<uint32_t>(info.bits, UINT8_MAX);
        self->rx_ring_[head & (FIREANGEL_RX_RING_SIZE - 1)] = (bits << 8) | info.rx_data[0];
        self->rx_head_.store(head + 1, std::memory_order_release);
      }
      self->ack_pending_ = true;
    }
    // A frame loop() started during this byte goes out from the next slot.
    if (active && self->tx_slot_ == NO_TX_SLOT)
      self->tx_slot_ = self->bus_->set_next_tx_bytes(&self->tx_buf_[self->tx_pos_], 1);
  }
  portEXIT_CRITICAL_ISR(&self->tx_lock_);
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

void FireAngelComponent::start_tx_(uint32_t now) {
  const TxFrame &frame = this->tx_queue_[this->tx_head_];
  std::memcpy(this->tx_buf_.data(), frame.data.data(), frame.len);
  this->tx_len_ = frame.len;
  this->tx_attempts_ = frame.attempts + 1;
  this->tx_pos_ = 0;
  this->tx_head_ = (this->tx_head_ + 1) % this->tx_queue_.size();
  this->tx_count_--;
  this->last_tx_at_ms_ = now;
  // The controller clocks the frame out one byte per handshake, which the pre hook raises once a
  // slot holding the next byte is loaded. Between bytes the bus restarts with the first byte in
  // slot 0; during one, the post hook puts it in the next slot.
  portENTER_CRITICAL(&this->tx_lock_);
  this->tx_active_.store(true, std::memory_order_release);
  const bool restart = !this->bus_->is_selected();
  if (restart)
    this->tx_slot_ = 0;
  portEXIT_CRITICAL(&this->tx_lock_);
  if (restart)
    this->bus_->restart_tx(this->tx_buf_.data(), 1);
}

void FireAngelComponent::tx_timed_out_() {
  portENTER_CRITICAL(&this->tx_lock_);
  this->tx_active_.store(false, std::memory_order_release);
  this->handshake_pin_->digital_write(false);
  this->tx_slot_ = NO_TX_SLOT;
  // A slot still holding a byte of the frame sends it if the controller clocks on its own; the
  // post hook takes that transaction as a received byte.
  portEXIT_CRITICAL(&this->tx_lock_);

  // Only a frame the controller never started on is offered again: resending a partly sent one
  // would repeat its first bytes.
  if (this->tx_pos_ == 0 && this->tx_attempts_ < WISAFE2_TX_ATTEMPTS && this->tx_count_ < this->tx_queue_.size()) {
    this->tx_head_ = (this->tx_head_ + this->tx_queue_.size() - 1) % this->tx_queue_.size();
    this->tx_count_++;
    TxFrame &frame = this->tx_queue_[this->tx_head_];
    std::memcpy(frame.data.data(), this->tx_buf_.data(), this->tx_len_);
    frame.len = this->tx_len_;
    frame.attempts = this->tx_attempts_;
    ESP_LOGV(TAG, "Controller did not take frame 0x%02X, offering it again", this->tx_buf_[0]);
    return;
  }
  ESP_LOGW(TAG, "Dropping frame 0x%02X: controller took %u of %u bytes in %u attempts", this->tx_buf_[0], this->tx_pos_,
           this->tx_len_, this->tx_attempts_);
}

void FireAngelComponent::loop() {
  const uint32_t now = App.get_loop_component_start_time();

  this->read_rx_ring_(now);

  // The radio module acknowledges a damaged frame but never answers it, so nothing else would show this.
  const uint32_t damaged = this->tx_damaged_.load(std::memory_order_relaxed);
  if (damaged != this->tx_damaged_seen_ && !this->tx_active_.load(std::memory_order_relaxed)) {
    ESP_LOGW(TAG, "%" PRIu32 " sent bytes did not have 8 clock edges; the radio module got wrong data",
             damaged - this->tx_damaged_seen_);
    this->tx_damaged_seen_ = damaged;
  }

  if (this->rx_frame_len_ > 0 && now - this->last_byte_at_ms_ >= WISAFE2_FRAME_TIMEOUT_MS) {
    ESP_LOGW(TAG, "Discarding incomplete frame (%zu bytes, no stop byte within %" PRIu32 "ms)", this->rx_frame_len_,
             WISAFE2_FRAME_TIMEOUT_MS);
    this->rx_frame_len_ = 0;
  }

  if (this->tx_active_.load(std::memory_order_acquire)) {
    if (now - this->last_tx_at_ms_ >= WISAFE2_TX_TIMEOUT_MS) {
      this->tx_timed_out_();
    }
  } else if (this->tx_count_ > 0 && this->rx_frame_len_ == 0 && now - this->last_tx_at_ms_ >= WISAFE2_TX_PACING_MS) {
    this->start_tx_(now);
  }

  if (this->awaiting_sid_ != WISAFE2_SID_NOT_CONNECTED &&
      now - this->slot_query_at_ms_ >= WISAFE2_SLOT_QUERY_TIMEOUT_MS) {
    ESP_LOGD(TAG, "No answer yet from slot %u after %" PRIu32 "ms, asking the next slot", this->awaiting_sid_,
             WISAFE2_SLOT_QUERY_TIMEOUT_MS);
    uint8_t &misses = this->slot_misses_[this->awaiting_sid_];
    if (misses < WISAFE2_SLOT_BACKOFF_MAX_SHIFT)
      misses++;
    this->awaiting_sid_ = WISAFE2_SID_NOT_CONNECTED;
  }
  if (this->awaiting_sid_ == WISAFE2_SID_NOT_CONNECTED)
    this->send_next_slot_query_(now);

  if (now - this->last_discovery_at_ms_ >= WISAFE2_DISCOVERY_INTERVAL_MS) {
    this->run_discovery_(now);
  }
}

void FireAngelComponent::queue_slot_query_(uint8_t sid) {
  if (sid >= 64 || sid == this->own_sid_)
    return;
  if ((this->discovery_pass_ & ((UINT32_C(1) << this->slot_misses_[sid]) - 1)) != 0)
    return;
  const uint64_t bit = UINT64_C(1) << sid;
  if ((this->identified_sids_ & bit) == 0) {
    if (sid != this->awaiting_sid_ || this->awaiting_subsubtype_ != WISAFE2_DIAG_REMOTE_STATUS_ID)
      this->pending_id_sids_ |= bit;
  } else if ((this->status_known_sids_ & bit) == 0) {
    if (sid != this->awaiting_sid_ || this->awaiting_subsubtype_ != WISAFE2_DIAG_REMOTE_STATUS_STATE)
      this->pending_state_sids_ |= bit;
  }
}

void FireAngelComponent::slot_answered_(uint8_t sid, uint8_t subsubtype) {
  if (sid < 64)
    this->slot_misses_[sid] = 0;
  if (sid == this->awaiting_sid_ && subsubtype == this->awaiting_subsubtype_)
    this->awaiting_sid_ = WISAFE2_SID_NOT_CONNECTED;
}

// The radio module handles one slot query at a time, so the next goes out only once the last
// one is answered or has timed out.
void FireAngelComponent::send_next_slot_query_(uint32_t now) {
  uint64_t *pending = &this->pending_id_sids_;
  uint8_t subsubtype = WISAFE2_DIAG_REMOTE_STATUS_ID;
  if (*pending == 0) {
    pending = &this->pending_state_sids_;
    subsubtype = WISAFE2_DIAG_REMOTE_STATUS_STATE;
  }
  if (*pending == 0)
    return;
  const uint8_t sid = __builtin_ctzll(*pending);
  *pending &= ~(UINT64_C(1) << sid);
  this->awaiting_sid_ = sid;
  this->awaiting_subsubtype_ = subsubtype;
  this->slot_query_at_ms_ = now;
  this->send_query_diagnostic_details_(sid, subsubtype);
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
      this->send_welcome_response_();
      break;
    case WISAFE2_CMD_EVENT_ALARM: {
      if (len < sizeof(WiSafe2EventAlarm))
        break;
      const auto *pkt = reinterpret_cast<const WiSafe2EventAlarm *>(data);
      const uint32_t address = wisafe2_read_device_id(pkt->device_id);
      ESP_LOGI(TAG, "Alarm event from device 0x%06" PRIX32 " (type 0x%02X)", address, pkt->device_type);
      auto *alarm = this->heard_from_(address, pkt->sid);
#ifdef USE_BINARY_SENSOR
      if (alarm != nullptr)
        alarm->publish_alarm(true);
#endif
      break;
    }
    case WISAFE2_CMD_EVENT_ALARM_OFF: {
      if (len < sizeof(WiSafe2EventAlarmOff))
        break;
      const auto *pkt = reinterpret_cast<const WiSafe2EventAlarmOff *>(data);
      const uint32_t address = wisafe2_read_device_id(pkt->device_id);
      ESP_LOGI(TAG, "Alarm off event from device 0x%06" PRIX32, address);
      auto *alarm = this->heard_from_(address, pkt->sid);
#ifdef USE_BINARY_SENSOR
      if (alarm != nullptr)
        alarm->publish_alarm(false);
#endif
      break;
    }
    case WISAFE2_CMD_ACK:
      ESP_LOGV(TAG, "Radio module acknowledged a command");
      break;
    case WISAFE2_CMD_SILENCE: {
      if (len < sizeof(WiSafe2Silence))
        break;
      const auto *pkt = reinterpret_cast<const WiSafe2Silence *>(data);
      const uint32_t address = wisafe2_read_device_id(pkt->device_id);
      ESP_LOGI(TAG, "Alarms silenced by device 0x%06" PRIX32 " (group 0x%02X)", address, pkt->group);
      this->heard_from_(address, WISAFE2_SID_NOT_CONNECTED);
      break;
    }
    case WISAFE2_CMD_EVENT_BUTTON: {
      if (len < sizeof(WiSafe2EventButtonIn))
        break;
      const auto *pkt = reinterpret_cast<const WiSafe2EventButtonIn *>(data);
      const uint32_t address = wisafe2_read_device_id(pkt->device_id);
      ESP_LOGI(TAG, "Test button pressed on device 0x%06" PRIX32, address);
      this->heard_from_(address, pkt->sid);
      break;
    }
    case WISAFE2_CMD_ERROR: {
      if (len < sizeof(WiSafe2Error))
        break;
      const auto *pkt = reinterpret_cast<const WiSafe2Error *>(data);
      const uint32_t address = wisafe2_read_device_id(pkt->device_id);
      ESP_LOGD(TAG, "Error/state from device 0x%06" PRIX32 ": flags=0x%02X", address, pkt->error_flags);
      auto *alarm = this->heard_from_(address, pkt->sid);
#ifdef USE_BINARY_SENSOR
      if (alarm != nullptr)
        alarm->publish_flags(pkt->error_flags);
#endif
      break;
    }
    case WISAFE2_CMD_DIAGNOSTIC_RESPONSE: {
      if (!this->diagnostic_requested_) {
        // Not an answer to the gateway, so its sid may not be the gateway's own; logged to learn what it means.
        char hex[WISAFE2_MAX_FRAME_SIZE * 2 + 1];
        ESP_LOGI(TAG, "Unrequested diagnostic response (%zu bytes): %s", len, format_hex_to(hex, data, len));
        break;
      }
      this->diagnostic_requested_ = false;
      if (len < sizeof(WiSafe2DiagnosticResponse))
        break;
      const auto *pkt = reinterpret_cast<const WiSafe2DiagnosticResponse *>(data);
      ESP_LOGD(TAG, "Diagnostic response: own sid=%u battery=%u/%u rssi=%u", pkt->sid, pkt->battery1, pkt->battery2,
               pkt->rssi);
      this->own_sid_ = pkt->sid;
      break;
    }
    case WISAFE2_CMD_DIAGNOSTIC_DETAILS_REMOTE_ID: {
      if (len < sizeof(WiSafe2DiagnosticDetailsRemoteId))
        break;
      const auto *pkt = reinterpret_cast<const WiSafe2DiagnosticDetailsRemoteId *>(data);
      this->found_device_(wisafe2_read_device_id(pkt->device_id), pkt->sid, pkt->device_type, pkt->model);
      // Response to a WISAFE2_DIAG_REMOTE_STATUS_ID query: now that the sid's stable identity is
      // known, follow up for its current battery/RSSI/error status.
      this->slot_answered_(pkt->sid, WISAFE2_DIAG_REMOTE_STATUS_ID);
      if (pkt->sid < 64) {
        this->identified_sids_ |= UINT64_C(1) << pkt->sid;
        this->pending_state_sids_ |= UINT64_C(1) << pkt->sid;
      }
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
      for (uint8_t sid = 0; sid < 64; sid++) {
        if (((pkt->sidmap >> sid) & 1) != 0)
          this->queue_slot_query_(sid);
      }
      break;
    }
    case WISAFE2_DIAG_REMOTE_STATUS: {
      if (len < sizeof(WiSafe2DiagnosticDetailsRemoteStatus))
        break;
      const auto *pkt = reinterpret_cast<const WiSafe2DiagnosticDetailsRemoteStatus *>(data);
      const uint32_t address = wisafe2_read_device_id(pkt->device_id);
      ESP_LOGD(TAG, "Remote status: sid=%u device_id=0x%06" PRIX32 " battery=%u/%u rssi=%u flags=0x%02X", pkt->sid,
               address, pkt->battery1, pkt->battery2, pkt->rssi, pkt->flags);
      this->slot_answered_(pkt->sid, WISAFE2_DIAG_REMOTE_STATUS_STATE);
      if (pkt->sid < 64)
        this->status_known_sids_ |= UINT64_C(1) << pkt->sid;
      auto *alarm = this->heard_from_(address, pkt->sid);
#ifdef USE_BINARY_SENSOR
      if (alarm != nullptr) {
        alarm->publish_reachable();
        alarm->publish_flags(pkt->flags);
      }
#endif
      break;
    }
    case WISAFE2_DIAG_NEW_DEVICE: {
      if (len < sizeof(WiSafe2DiagnosticDetailsNewDevice))
        break;
      const auto *pkt = reinterpret_cast<const WiSafe2DiagnosticDetailsNewDevice *>(data);
      ESP_LOGI(TAG, "New device announced: sid=%u device_id=0x%06" PRIX32, pkt->sid,
               wisafe2_read_device_id(pkt->device_id));
      if (pkt->sid < 64)
        this->slot_misses_[pkt->sid] = 0;
      this->queue_slot_query_(pkt->sid);
      break;
    }
    default:
      ESP_LOGV(TAG, "Unhandled diagnostic details subtype 0x%02X (%zu bytes)", subtype, len);
      break;
  }
}

void FireAngelComponent::enqueue_tx_(const uint8_t *data, size_t len) {
  if (this->tx_count_ == this->tx_queue_.size()) {
    ESP_LOGW(TAG, "TX queue full, dropping frame (cmd 0x%02X)", data[0]);
    return;
  }
  TxFrame &frame = this->tx_queue_[(this->tx_head_ + this->tx_count_) % this->tx_queue_.size()];
  const size_t copy_len = std::min(len, frame.data.size());
  std::memcpy(frame.data.data(), data, copy_len);
  frame.len = wisafe2_escape_frame(frame.data.data(), copy_len, frame.data.size());
  frame.attempts = 0;
  this->tx_count_++;
}

void FireAngelComponent::send_welcome_response_() {
  WiSafe2Welcome pkt{};
  pkt.cmd = WISAFE2_CMD_RESPONSE_WELCOME;
  wisafe2_write_device_id(pkt.device_id, this->device_id_);
  pkt.model = this->model_;
  pkt.device_type = this->device_type_;
  pkt.flags = WISAFE2_WELCOME_FLAGS;
  pkt.firmware = WISAFE2_WELCOME_FIRMWARE;
  pkt.stop = WISAFE2_STOP_BYTE;
  this->enqueue_tx_(reinterpret_cast<const uint8_t *>(&pkt), sizeof(pkt));
}

void FireAngelComponent::test_all() {
  // Same frame as ws2mqtt's sendTestButtonMsg(); the unknown byte and model are its values. The
  // device type is the sender's, not a target: on hardware, a heat type still tested every alarm.
  WiSafe2EventButtonOut pkt{};
  pkt.cmd = WISAFE2_CMD_EVENT_BUTTON;
  wisafe2_write_device_id(pkt.device_id, this->device_id_);
  pkt.device_type = WISAFE2_DEVICE_TYPE_ALL;
  pkt.unknown = 0x01;
  pkt.model = WISAFE2_MODEL_ST630DE;
  pkt.stop = WISAFE2_STOP_BYTE;
  ESP_LOGI(TAG, "Sending test to all alarms");
  this->enqueue_tx_(reinterpret_cast<const uint8_t *>(&pkt), sizeof(pkt));
}

void FireAngelComponent::start_alarm(uint8_t device_type) {
  WiSafe2EventAlarmOut pkt{};
  pkt.cmd = WISAFE2_CMD_EVENT_ALARM;
  wisafe2_write_device_id(pkt.device_id, this->device_id_);
  pkt.device_type = device_type;
  pkt.unknown = 0x00;
  pkt.stop = WISAFE2_STOP_BYTE;
  ESP_LOGW(TAG, "Starting a real alarm on all alarms, reported by device type 0x%02X", device_type);
  this->enqueue_tx_(reinterpret_cast<const uint8_t *>(&pkt), sizeof(pkt));
}

void FireAngelComponent::silence() {
  ESP_LOGI(TAG, "Silencing all alarms");
  this->send_silence_(WISAFE2_SILENCE_GROUP_SMOKE);
  this->send_silence_(WISAFE2_SILENCE_GROUP_CO);
}

void FireAngelComponent::refresh(FireAngelAlarm *alarm) {
  const uint8_t sid = alarm->get_sid();
  if (sid >= 64) {
    ESP_LOGW(TAG, "Alarm 0x%06" PRIX32 " has not been heard from yet, so its slot is not known", alarm->get_address());
    return;
  }
  ESP_LOGD(TAG, "Asking alarm 0x%06" PRIX32 " at sid %u for its status", alarm->get_address(), sid);
  this->status_known_sids_ &= ~(UINT64_C(1) << sid);
  this->slot_misses_[sid] = 0;
  this->queue_slot_query_(sid);
}

void FireAngelComponent::send_silence_(uint8_t group) {
  // Same frame as the C19HOP bridge's silence commands; the unknown byte is its value.
  WiSafe2Silence pkt{};
  pkt.cmd = WISAFE2_CMD_SILENCE;
  wisafe2_write_device_id(pkt.device_id, this->device_id_);
  pkt.group = group;
  pkt.unknown = 0x01;
  pkt.stop = WISAFE2_STOP_BYTE;
  this->enqueue_tx_(reinterpret_cast<const uint8_t *>(&pkt), sizeof(pkt));
}

void FireAngelComponent::send_diagnostic_request_() {
  const uint8_t pkt[2] = {WISAFE2_CMD_DIAGNOSTIC_REQUEST, WISAFE2_STOP_BYTE};
  this->enqueue_tx_(pkt, sizeof(pkt));
  this->diagnostic_requested_ = true;
}

void FireAngelComponent::send_query_sidmap_() {
  WiSafe2DiagnosticDetailsRequest pkt{};
  pkt.cmd = WISAFE2_CMD_DIAGNOSTIC_DETAILS_REQUEST;
  pkt.subtype = WISAFE2_DIAG_UPDATE_SIDMAP;
  pkt.stop = WISAFE2_STOP_BYTE;
  this->enqueue_tx_(reinterpret_cast<const uint8_t *>(&pkt), sizeof(pkt));
}

void FireAngelComponent::send_query_diagnostic_details_(uint8_t sid, uint8_t subsubtype) {
  WiSafe2DiagnosticDetailsRequest2Arg pkt{};
  pkt.cmd = WISAFE2_CMD_DIAGNOSTIC_DETAILS_REQUEST;
  pkt.subtype = WISAFE2_DIAG_REMOTE_STATUS;
  pkt.arg1 = sid;
  pkt.arg2 = subsubtype;
  pkt.stop = WISAFE2_STOP_BYTE;
  this->enqueue_tx_(reinterpret_cast<const uint8_t *>(&pkt), sizeof(pkt));
}

void FireAngelComponent::run_discovery_(uint32_t now) {
  this->send_diagnostic_request_();
  this->send_query_sidmap_();
  this->last_discovery_at_ms_ = now;
  this->discovery_pass_++;
}

#ifdef USE_BINARY_SENSOR
// Assumes the status answer's flags use the error frame's bits; every alarm seen so far sent 0.
void FireAngelAlarm::publish_flags(uint8_t flags) {
  PUBLISH_STATE(this->battery_low_binary_sensor_, (flags & WISAFE2_ERROR_FLAG_SENSOR_BATTERY) != 0);
  PUBLISH_STATE(this->radio_module_battery_low_binary_sensor_, (flags & WISAFE2_ERROR_FLAG_RADIO_MODULE_BATTERY) != 0);
  PUBLISH_STATE(this->docked_binary_sensor_, (flags & WISAFE2_ERROR_FLAG_DOCKED) != 0);
  PUBLISH_STATE(this->fault_binary_sensor_, (flags & WISAFE2_ERROR_FLAG_GENERIC) != 0);
}

void FireAngelAlarm::publish_reachable() {
  if (this->alarm_binary_sensor_ != nullptr && !this->alarm_binary_sensor_->has_state())
    this->alarm_binary_sensor_->publish_state(false);
}
#endif

FireAngelAlarm *FireAngelComponent::heard_from_(uint32_t address, uint8_t sid) {
  for (auto *alarm : this->alarms_) {
    if (alarm->get_address() != address)
      continue;
    if (sid < 64)
      alarm->set_sid(sid);
#ifdef USE_FIREANGEL_LAST_SEEN
    // Without a valid clock yet, the frame goes undated rather than dated wrongly.
    // Local time with its UTC offset: the same instant to Home Assistant, readable in the logs.
    ESPTime now = this->time_->now();
    if (now.is_valid()) {
      char timestamp[sizeof("2026-01-01T00:00:00+13:00")];
      size_t len = now.strftime(timestamp, sizeof(timestamp), "%Y-%m-%dT%H:%M:%S");
      const int32_t offset = ESPTime::timezone_offset();
      const uint32_t offset_minutes = static_cast<uint32_t>(offset < 0 ? -offset : offset) / 60;
      len += snprintf(timestamp + len, sizeof(timestamp) - len, "%c%02" PRIu32 ":%02" PRIu32, offset < 0 ? '-' : '+',
                      offset_minutes / 60, offset_minutes % 60);
      alarm->publish_last_seen(timestamp, len);
    }
#endif
    return alarm;
  }
  return nullptr;
}

void FireAngelComponent::found_device_(uint32_t address, uint8_t sid, uint8_t device_type, uint16_t model) {
  if (this->heard_from_(address, sid) != nullptr) {
    ESP_LOGD(TAG, "Found alarm 0x%06" PRIX32 " at sid %u (type 0x%02X, model 0x%04X)", address, sid, device_type,
             model);
    return;
  }
  ESP_LOGW(TAG,
           "Found alarm 0x%06" PRIX32 " at sid %u (type 0x%02X, model 0x%04X) that the configuration does not list; "
           "add a fireangel binary_sensor with address: 0x%06" PRIX32,
           address, sid, device_type, model, address);
}

void FireAngelComponent::dump_config() {
  ESP_LOGCONFIG(TAG, "FireAngel:");
  ESP_LOGCONFIG(TAG,
                "  Device ID: 0x%06" PRIX32 "\n"
                "  Model: 0x%04X\n"
                "  Device type: 0x%02X",
                this->device_id_, this->model_, this->device_type_);
  LOG_PIN("  Handshake Pin: ", this->handshake_pin_);
  for (auto *alarm : this->alarms_) {
    ESP_LOGCONFIG(TAG, "  Alarm: 0x%06" PRIX32, alarm->get_address());
  }
}

}  // namespace esphome::fireangel
