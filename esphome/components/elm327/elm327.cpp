#include "elm327.h"
#include "esphome/core/application.h"
#include "esphome/core/log.h"

#include <cinttypes>
#include <cstring>

namespace esphome::elm327 {

ESPHOME_LOG_TAG(TAG, "elm327");

// The hooks are set here so that an add_query() error raised before setup() is logged
Elm327::Elm327(size_t max_queries) {
  this->client_.init(max_queries);
  this->client_.set_send(bind_method<&Elm327::send_>(this));
  this->client_.set_on_result(bind_method<&Elm327::on_result_>(this));
  this->client_.set_on_error(bind_method<&Elm327::on_error_>(this));
  this->client_.set_on_cycle_end(bind_method<&Elm327::on_cycle_end_>(this));
}

void Elm327::setup() {
#ifdef USE_TEXT_SENSOR
  if (this->raw_response_text_sensor_ != nullptr)
    this->raw_buf_ = std::make_unique<char[]>(Query::MAX_NAME_LEN + 1 + IsoTpAssembler::MAX_MESSAGE_SIZE * 2 + 1);
#endif
}

void Elm327::loop() {
  const uint32_t now = App.get_loop_component_start_time();
  if (const bool up = this->parent_->is_connected(); up != this->link_up_) {
    this->link_up_ = up;
    if (up) {
      this->discard_available();  // a prompt left over from before would pass for the first answer
      this->client_.on_connected(now);
    } else {
      this->on_link_lost_();
    }
  }
  if (this->link_up_)
    this->read_available_chunks([this, now](const uint8_t *data, size_t len) { this->client_.on_rx(data, len, now); });
  this->client_.loop(now);
}

void Elm327::dump_config() {
  ESP_LOGCONFIG(TAG, "ELM327:");
  for (const auto &q : this->client_.queries()) {
    ESP_LOGCONFIG(TAG, "  Query %s: 0x%03X->0x%03X %s%s", q.name, q.request_id, q.response_id, q.service,
                  q.gate ? LOG_STR_LITERAL(" (gate)") : LOG_STR_LITERAL(""));
  }
#ifdef USE_TEXT_SENSOR
  LOG_TEXT_SENSOR("  ", "Raw response", this->raw_response_text_sensor_);
#endif
}

bool Elm327::request_poll() {
  bool ok = this->client_.request_poll();
  if (!ok) {
    ESP_LOGV(TAG, "Poll requested while disconnected, ignored");
  }
  return ok;
}

void Elm327::on_link_lost_() {
  ESP_LOGW(TAG, "Adapter disconnected");
  this->client_.on_disconnected();
#ifdef ELM327_DISCONNECT_CALLBACK_COUNT
  this->disconnect_callbacks_.call();
#endif
}

bool Elm327::send_(const char *text, size_t len) {
  if (!this->parent_->is_connected())
    return false;
  ESP_LOGV(TAG, "Sending %.*s", static_cast<int>(len - 1), text);  // without the '\r'
  this->write_array(reinterpret_cast<const uint8_t *>(text), len);
  return true;
}

void Elm327::on_result_(const Query &query, std::span<const uint8_t> data) {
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
#ifdef ELM327_RESULT_CALLBACK_COUNT
  this->result_callbacks_.call(query, data);
#endif
}

void Elm327::on_error_(bool routine, const char *message) {
  // An ECU that is asleep answers nothing; that is routine, not a warning.
  if (routine) {
    ESP_LOGD(TAG, "%s", message);
  } else {
    ESP_LOGW(TAG, "%s", message);
  }
}

void Elm327::on_cycle_end_(uint32_t replies) {
  ESP_LOGV(TAG, "Poll done, %" PRIu32 " replies", replies);
#ifdef ELM327_CYCLE_END_CALLBACK_COUNT
  this->cycle_end_callbacks_.call(replies);
#endif
}

}  // namespace esphome::elm327
