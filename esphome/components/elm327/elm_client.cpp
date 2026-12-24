#include "elm_client.h"

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace esphome::elm327 {

// Echo off, linefeeds off, spaces off, headers on, auto-format on, ISO 15765-4 11 bit 500 kbaud, adaptive timing 1,
// a longer timeout (0x64 * 4 ms) for slow multi-frame replies.
static constexpr const char *const INIT_COMMANDS[] = {"ATZ",    "ATE0",  "ATL0",  "ATS0",  "ATH1",
                                                      "ATCAF1", "ATSP6", "ATAT1", "ATST64"};
static constexpr size_t NUM_INIT_COMMANDS = sizeof(INIT_COMMANDS) / sizeof(INIT_COMMANDS[0]);
// Worst case per query: ATSH, ATFCSH, ATFCSD, ATFCSM1 for a new ECU, ATCRA for a new reply filter, the query.
static constexpr size_t MAX_ITEMS_PER_QUERY = 6;
static constexpr const char *const ELM_ERRORS[] = {"NO DATA",           "CAN ERROR", "BUFFER FULL", "BUS BUSY",
                                                   "BUS ERROR",         "FB ERROR",  "DATA ERROR",  "STOPPED",
                                                   "UNABLE TO CONNECT", "ERROR"};
static constexpr const char *NO_DATA = ELM_ERRORS[0];
static constexpr const char *CAN_ERROR = ELM_ERRORS[1];
static constexpr const char *REJECTED = "rejected by the adapter";

bool parse_frame_line(const char *line, size_t len, uint16_t &id, std::array<uint8_t, 8> &bytes, size_t &count) {
  char s[3 + 16];
  size_t n = 0;
  for (size_t i = 0; i < len; i++) {
    if (line[i] == ' ')
      continue;
    if (n == sizeof(s))
      return false;
    s[n++] = line[i];
  }
  // An odd first digit, then whole bytes: the 11 bit id, then 1 to 8 data bytes
  if (n < 5 || n % 2 == 0)
    return false;
  uint8_t id_high = parse_hex_char(s[0]);
  uint8_t id_low;
  if (id_high > 7 || parse_hex(s + 1, 2, &id_low, 1) != 2 ||
      parse_hex(s + 3, n - 3, bytes.data(), (n - 3) / 2) != n - 3)
    return false;
  id = static_cast<uint16_t>((id_high << 8) | id_low);
  count = (n - 3) / 2;
  return true;
}

IsoTpAssembler::Result IsoTpAssembler::feed(uint16_t id, std::span<const uint8_t> frame) {
  if (frame.empty())
    return Result::PENDING;
  switch (frame[0] >> 4) {
    case 0: {  // single frame
      size_t len = frame[0] & 0x0F;
      if (len == 0 || len > 7 || len > frame.size() - 1)
        return Result::PENDING;
      this->active_ = false;
      std::copy_n(frame.begin() + 1, len, this->buf_.begin());
      this->size_ = len;
      return Result::COMPLETE;
    }
    case 1: {  // first frame
      this->active_ = false;
      if (frame.size() < 3)
        return Result::PENDING;
      this->expected_ = static_cast<size_t>(((frame[0] & 0x0F) << 8) | frame[1]);
      if (this->expected_ < 8)
        return Result::PENDING;
      if (this->expected_ > MAX_MESSAGE_SIZE)
        return Result::TOO_LONG;
      this->active_ = true;
      this->id_ = id;
      this->next_seq_ = 1;
      this->size_ = std::min<size_t>(frame.size() - 2, 6);
      std::copy_n(frame.begin() + 2, this->size_, this->buf_.begin());
      return Result::PENDING;
    }
    case 2: {  // consecutive frame
      if (!this->active_ || id != this->id_)
        return Result::PENDING;
      if ((frame[0] & 0x0F) != this->next_seq_) {
        this->active_ = false;
        return Result::PENDING;
      }
      this->next_seq_ = (this->next_seq_ + 1) & 0x0F;
      size_t take = std::min(this->expected_ - this->size_, frame.size() - 1);
      std::copy_n(frame.begin() + 1, take, this->buf_.begin() + this->size_);
      this->size_ += take;
      if (this->size_ < this->expected_)
        return Result::PENDING;
      this->active_ = false;
      return Result::COMPLETE;
    }
    default:  // flow control and the rest: ignored
      return Result::PENDING;
  }
}

void ElmClient::CommandQueue::ensure_capacity(size_t min_capacity) {
  if (min_capacity <= this->capacity_)
    return;
  auto data = std::make_unique<Item[]>(min_capacity);
  std::copy_n(this->data_.get(), this->size_, data.get());
  this->data_ = std::move(data);
  this->capacity_ = min_capacity;
}

void ElmClient::CommandQueue::push_back(Item item) {
  if (this->size_ < this->capacity_) {
    this->data_[this->size_++] = item;
  } else {
    this->dropped_++;
  }
}

size_t ElmClient::CommandQueue::take_dropped() {
  size_t dropped = this->dropped_;
  this->dropped_ = 0;
  return dropped;
}

size_t ElmClient::CommandQueue::remove_queries(const FixedVector<Query> &queries, uint16_t request_id) {
  size_t write = this->head_;
  for (size_t read = this->head_; read < this->size_; read++) {
    const Item &it = this->data_[read];
    if (it.cmd == Cmd::QUERY && queries[it.arg].request_id == request_id)
      continue;
    this->data_[write++] = it;
  }
  size_t removed = this->size_ - write;
  this->size_ = write;
  return removed;
}

void ElmClient::init(size_t max_queries) {
  this->queries_.init(max_queries);
  this->queue_.ensure_capacity(std::max(NUM_INIT_COMMANDS, max_queries * MAX_ITEMS_PER_QUERY));
}

bool ElmClient::add_query(const Query &query) {
  if (strlen(query.name) > Query::MAX_NAME_LEN) {
    this->error_(false, "Query name longer than %zu characters, not added", Query::MAX_NAME_LEN);
    return false;
  }
  if (this->state_ == State::RUNNING) {
    // Queued commands hold query indexes, which an insert would shift
    this->error_(false, "Query %s not added: a poll is running", query.name);
    return false;
  }
  size_t insert_at = this->queries_.size();
  size_t first_of_ecu = this->queries_.size();
  bool seen_ecu = false;
  for (size_t i = 0; i < this->queries_.size(); i++) {
    const Query &q = this->queries_[i];
    if (q.request_id != query.request_id)
      continue;
    if (strcmp(q.service, query.service) == 0)
      return false;
    if (!seen_ecu)
      first_of_ecu = i;
    seen_ecu = true;
    insert_at = i + 1;
  }
  if (seen_ecu && query.gate)
    insert_at = first_of_ecu;
  if (this->queries_.full()) {
    this->error_(false, "Query table full (%zu), not added", this->queries_.capacity());
    return false;
  }
  this->queries_.push_back(query);
  std::rotate(this->queries_.begin() + insert_at, this->queries_.end() - 1, this->queries_.end());
  return true;
}

void ElmClient::on_connected(uint32_t now) {
  this->transport_up_ = true;
  this->init_retries_ = 0;
  this->start_init_(now);
}

void ElmClient::on_disconnected() {
  this->transport_up_ = false;
  this->stop_(State::DISCONNECTED);
  this->cycle_running_ = false;
  this->poll_wanted_ = false;
  this->finish_command_(nullptr);
}

bool ElmClient::send_command(const char *command, ReplyFn done) {
  if (!this->transport_up_ || this->command_ != nullptr || strlen(command) >= CMD_SIZE)
    return false;
  this->command_ = command;
  this->command_done_ = done;
  return true;
}

void ElmClient::finish_command_(const char *reply) {
  if (this->command_ == nullptr)
    return;
  this->command_ = nullptr;  // first: the callback may send the next one
  if (this->command_done_.is_set())
    this->command_done_.invoke(reply);
}

// Gives up on the command just sent.
void ElmClient::abort_(State state) {
  bool own = this->cur_kind_ == Cmd::USER;
  this->stop_(state);
  if (own)
    this->finish_command_(nullptr);
}

void ElmClient::on_rx(const uint8_t *data, size_t len, uint32_t now) {
  for (size_t i = 0; i < len; i++) {
    char c = static_cast<char>(data[i]);
    if (c == '>') {
      this->flush_line_();
      this->on_prompt_(now);
    } else if (c == '\r' || c == '\n') {
      this->flush_line_();
    } else if (this->line_len_ < LINE_SIZE) {
      this->line_[this->line_len_++] = c;
    } else {
      this->line_overflow_ = true;
    }
  }
}

void ElmClient::loop(uint32_t now) {
  if (this->waiting_ && now - this->sent_at_ > this->timeout_ms_) {
    this->error_(false, "Timeout waiting for the prompt after '%s'", this->cur_cmd_);
    this->abort_(this->state_ == State::INIT ? State::DISCONNECTED : State::IDLE);
  }
  if (this->transport_up_ && this->state_ == State::DISCONNECTED && now - this->init_at_ > INIT_RETRY_MS) {
    if (this->init_retries_ >= MAX_INIT_RETRIES) {
      this->init_retries_ = 0;
      this->init_at_ = now;
      if (this->on_setup_failed_.is_set())
        this->on_setup_failed_.invoke();
      return;
    }
    this->init_retries_++;
    this->error_(false, "Retrying the adapter set-up");
    this->start_init_(now);
    return;
  }
  this->step_(now);
}

// Once the adapter is idle: reports the end of a poll, or sends a waiting command, or starts the requested poll.
void ElmClient::step_(uint32_t now) {
  if (this->state_ != State::IDLE)
    return;
  if (this->cycle_running_) {
    this->cycle_running_ = false;
    if (this->on_cycle_end_.is_set())
      this->on_cycle_end_.invoke(this->replies_);
  } else if (this->command_ != nullptr) {
    this->queue_.clear();
    this->queue_.push_back({Cmd::USER, 0});
    this->reply_[0] = '\0';
    this->state_ = State::RUNNING;
    this->send_next_(now);
  } else if (this->poll_wanted_) {
    this->poll_wanted_ = false;
    this->cycle_running_ = true;
    this->start_(State::RUNNING, now);
  }
}

void ElmClient::start_init_(uint32_t now) {
  this->init_at_ = now;
  this->cycle_running_ = false;
  this->start_(State::INIT, now);
}

void ElmClient::start_(State state, uint32_t now) {
  this->queue_.clear();
  this->state_ = state;
  if (state == State::INIT) {
    this->cur_req_ = this->cur_resp_ = NO_ID;
    for (uint16_t i = 0; i < NUM_INIT_COMMANDS; i++)
      this->queue_.push_back({Cmd::INIT, i});
  } else {
    this->replies_ = 0;
    for (size_t i = 0; i < this->queries_.size(); i++)
      this->enqueue_query_(static_cast<uint16_t>(i));
  }
  if (size_t dropped = this->queue_.take_dropped(); dropped > 0)
    this->error_(false, "%zu commands dropped, the queue is too small (a bug)", dropped);
  if (this->queue_.empty()) {
    this->state_ = State::IDLE;
    return;
  }
  this->send_next_(now);
}

void ElmClient::enqueue_query_(uint16_t index) {
  const Query &q = this->queries_[index];
  if (q.request_id != this->cur_req_) {
    this->queue_.push_back({Cmd::SET_HEADER, q.request_id});
    this->queue_.push_back({Cmd::FC_HEADER, q.request_id});
    this->queue_.push_back({Cmd::FC_DATA, 0});
    this->queue_.push_back({Cmd::FC_MODE, 0});
    this->cur_req_ = q.request_id;
  }
  if (q.response_id != this->cur_resp_) {
    this->queue_.push_back({Cmd::RX_FILTER, q.response_id});
    this->cur_resp_ = q.response_id;
  }
  this->queue_.push_back({Cmd::QUERY, index});
}

size_t ElmClient::format_(const Item &item, char *buf) const {
  int n = 0;
  switch (item.cmd) {
    case Cmd::INIT:
      n = snprintf(buf, CMD_SIZE, "%s", INIT_COMMANDS[item.arg]);
      break;
    case Cmd::SET_HEADER:
      n = snprintf(buf, CMD_SIZE, "ATSH%03X", item.arg);
      break;
    case Cmd::FC_HEADER:
      n = snprintf(buf, CMD_SIZE, "ATFCSH%03X", item.arg);
      break;
    case Cmd::FC_DATA:
      n = snprintf(buf, CMD_SIZE, "ATFCSD300000");
      break;
    case Cmd::FC_MODE:
      n = snprintf(buf, CMD_SIZE, "ATFCSM1");
      break;
    case Cmd::RX_FILTER:
      n = snprintf(buf, CMD_SIZE, "ATCRA%03X", item.arg);
      break;
    case Cmd::USER:
      n = snprintf(buf, CMD_SIZE, "%s", this->command_);
      break;
    case Cmd::QUERY:
      n = snprintf(buf, CMD_SIZE, "%s", this->queries_[item.arg].service);
      break;
  }
  return std::min<size_t>(std::max(n, 0), CMD_SIZE - 1);
}

void ElmClient::error_(bool routine, const char *format, ...) {
  if (!this->on_error_.is_set())
    return;
  char buf[96];
  va_list args;
  va_start(args, format);
  vsnprintf(buf, sizeof(buf), format, args);
  va_end(args);
  this->on_error_.invoke(routine, buf);
}

void ElmClient::flush_line_() {
  size_t len = this->line_len_;
  bool overflow = this->line_overflow_;
  this->line_len_ = 0;
  this->line_overflow_ = false;
  if (overflow)
    return;  // longer than any line worth reading (frames are 19 characters at most)
  size_t b = 0;
  while (b < len && this->line_[b] == ' ')
    b++;
  while (len > b && this->line_[len - 1] == ' ')
    len--;
  if (len > b)
    this->on_line_(this->line_ + b, len - b);
}

void ElmClient::on_line_(const char *line, size_t len) {
  if (!this->waiting_)
    return;
  if (this->cur_kind_ == Cmd::USER) {
    memcpy(this->reply_, line, len);
    this->reply_[len] = '\0';
    return;
  }
  if (this->cur_kind_ == Cmd::QUERY) {
    uint16_t id;
    std::array<uint8_t, 8> bytes;
    size_t count;
    if (parse_frame_line(line, len, id, bytes, count)) {
      const Query &q = this->queries_[this->cur_query_];
      if (id == q.response_id && !this->have_msg_) {
        auto result = this->asm_.feed(id, {bytes.data(), count});
        if (result == IsoTpAssembler::Result::COMPLETE) {
          this->have_msg_ = true;
        } else if (result == IsoTpAssembler::Result::TOO_LONG) {
          this->error_(false, "%s: reply longer than %zu bytes, dropped", q.name, IsoTpAssembler::MAX_MESSAGE_SIZE);
        }
      }
      return;
    }
  }
  if (len == 1 && line[0] == '?') {
    this->last_error_ = REJECTED;
    return;
  }
  for (const char *e : ELM_ERRORS) {
    if (len == strlen(e) && memcmp(line, e, len) == 0) {
      this->last_error_ = e;
      return;
    }
  }
}

void ElmClient::on_prompt_(uint32_t now) {
  if (!this->waiting_)
    return;  // a stray prompt
  this->waiting_ = false;
  bool replied = false;
  Query query{};
  if (this->cur_kind_ == Cmd::QUERY) {
    query = this->queries_[this->cur_query_];
    auto msg = this->asm_.message();
    if (!this->have_msg_) {
      bool routine = this->last_error_ == nullptr || this->last_error_ == NO_DATA || this->last_error_ == CAN_ERROR;
      this->error_(routine, "%s: %s", query.name, this->last_error_ == nullptr ? "no response" : this->last_error_);
    } else if (msg.size() >= 3 && msg[0] == 0x7F) {
      this->error_(false, "%s: negative response, service 0x%02X code 0x%02X", query.name, msg[1], msg[2]);
    } else {
      replied = true;
      this->replies_++;
    }
    // An ECU that answers CAN ERROR is asleep, while others may still answer; a gate query without a positive
    // reply means the same for its ECU. Either way the rest of this cycle's queries to it are skipped.
    if (!replied && (this->last_error_ == CAN_ERROR || query.gate)) {
      if (size_t removed = this->queue_.remove_queries(this->queries_, query.request_id); removed > 0)
        this->error_(true, "Skipped %zu queries to 0x%03X, no answer (asleep?)", removed, query.request_id);
    }
  } else if (this->last_error_ != nullptr) {
    this->error_(false, "'%s': %s", this->cur_cmd_, this->last_error_);
  }
  this->end_query_();
  State state = this->state_;
  // The reply stays in the assembler until the next frame arrives, which is after this returns
  if (replied && this->on_result_.is_set())
    this->on_result_.invoke(query, this->asm_.message());
  if (this->state_ != state)
    return;  // the result callback disconnected
  if (!this->queue_.empty()) {
    this->send_next_(now);
    return;
  }
  this->state_ = State::IDLE;
  if (this->cur_kind_ == Cmd::USER) {
    this->cur_req_ = this->cur_resp_ = NO_ID;  // the command may have changed the headers
    this->finish_command_(this->reply_);
  }
}

void ElmClient::end_query_() {
  this->cur_query_ = NO_QUERY;
  this->have_msg_ = false;
  this->last_error_ = nullptr;
  this->asm_.reset();
}

// Ends whatever was sent or queued; the headers the adapter holds are unknown afterwards.
void ElmClient::stop_(State state) {
  this->queue_.clear();
  this->waiting_ = false;
  this->line_len_ = 0;
  this->line_overflow_ = false;
  this->end_query_();
  this->cur_req_ = this->cur_resp_ = NO_ID;
  this->state_ = state;
}

void ElmClient::send_next_(uint32_t now) {
  Item item = this->queue_.pop_front();
  size_t len = this->format_(item, this->cur_cmd_);
  this->cur_kind_ = item.cmd;
  this->cur_query_ = item.cmd == Cmd::QUERY ? item.arg : NO_QUERY;
  this->sent_at_ = now;
  this->waiting_ = true;
  char out[CMD_SIZE + 1];
  memcpy(out, this->cur_cmd_, len);
  out[len] = '\r';
  if (!this->send_.is_set() || !this->send_.invoke(out, len + 1)) {
    this->error_(false, "Send failed for '%s'", this->cur_cmd_);
    this->abort_(this->state_ == State::INIT ? State::DISCONNECTED : State::IDLE);
  }
}

}  // namespace esphome::elm327
