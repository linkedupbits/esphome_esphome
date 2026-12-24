#pragma once
// ELM327 client and ISO-TP reassembly for UDS through an ELM327 adapter, independent of the transport.
// With headers on (see INIT_COMMANDS) the adapter prints each CAN frame as "<3 hex id><PCI + data>".

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>

#include "esphome/core/helpers.h"

namespace esphome::elm327 {

struct Query {
  // The raw_response buffer is sized from this; longer names are refused by ElmClient::add_query().
  static constexpr size_t MAX_NAME_LEN = 32;
  const char *name;      // a string literal: it is stored, not copied
  uint16_t request_id;   // CAN id the request goes to, e.g. 0x7E0
  uint16_t response_id;  // e.g. 0x7E8
  const char *service;   // hex payload without PCI, e.g. "010D"; a string literal
  // If this query gets no positive reply, the rest of the cycle's queries to its request_id are skipped (for
  // example a diagnostic session request: no answer means the ECU is asleep).
  bool gate{false};
};

// Parses one ELM output line "<id:3 hex><1..8 bytes hex>", spaces tolerated. Returns false for anything else
// (OK, NO DATA, echoes, banners...).
bool parse_frame_line(const char *line, size_t len, uint16_t &id, std::array<uint8_t, 8> &bytes, size_t &count);
class IsoTpAssembler {
 public:
  // ISO-TP allows 4095 bytes; a longer reply than this is dropped and reported.
  static constexpr size_t MAX_MESSAGE_SIZE = 512;
  enum class Result : uint8_t { PENDING, COMPLETE, TOO_LONG };

  void reset() { this->active_ = false; }
  // Feeds one CAN frame's data bytes, PCI first. On COMPLETE, message() holds the reassembled message.
  Result feed(uint16_t id, std::span<const uint8_t> frame);
  std::span<const uint8_t> message() const { return {this->buf_.data(), this->size_}; }

 protected:
  std::array<uint8_t, MAX_MESSAGE_SIZE> buf_;
  size_t size_{0};
  size_t expected_{0};
  uint16_t id_{0};
  uint8_t next_seq_{0};
  bool active_{false};
};

// Runs the adapter session: set-up on connection, then one pass over every query for each requested poll. Every
// callback may call back into the client, including on_disconnected().
class ElmClient {
 public:
  enum class State : uint8_t { DISCONNECTED, INIT, IDLE, RUNNING };
  // Text to send, ending in '\r'; returns false when the transport could not send it.
  using SendFn = InstanceCallback<bool(const char *, size_t)>;
  using ResultFn = InstanceCallback<void(const Query &, std::span<const uint8_t>)>;
  // `routine` marks what is expected while a car sleeps: no answer, CAN ERROR, skipped queries.
  using ErrorFn = InstanceCallback<void(bool routine, const char *message)>;
  // A poll ended: all queries done, or cut short by a timeout. Not called for a poll a disconnection ended.
  using CycleEndFn = InstanceCallback<void(uint32_t replies)>;
  using SetupFailedFn = InstanceCallback<void()>;
  // The last line of the adapter's answer to send_command(), e.g. "12.6V", "OK" or "?"; "" for no line, nullptr
  // when no answer came (timeout, send failure or disconnection).
  using ReplyFn = InstanceCallback<void(const char *reply)>;

  static constexpr uint32_t INIT_RETRY_MS = 10000;
  static constexpr uint8_t MAX_INIT_RETRIES = 3;

  void set_send(SendFn fn) { this->send_ = fn; }
  void set_on_result(ResultFn fn) { this->on_result_ = fn; }
  void set_on_error(ErrorFn fn) { this->on_error_ = fn; }
  void set_on_cycle_end(CycleEndFn fn) { this->on_cycle_end_ = fn; }
  // The set-up failed MAX_INIT_RETRIES more times while the transport stayed up.
  void set_on_setup_failed(SetupFailedFn fn) { this->on_setup_failed_ = fn; }
  void set_command_timeout_ms(uint32_t ms) { this->timeout_ms_ = ms; }

  // Allocates the query table and the command queue; call once, before add_query().
  void init(size_t max_queries);
  // Ignores a duplicate (same request_id and service) and refuses a query when the table is full. Keeps queries to
  // one request_id together, in the order added, so the header is switched once per ECU per cycle. A gate query goes
  // first in its ECU's group.
  bool add_query(const Query &query);
  const FixedVector<Query> &queries() const { return this->queries_; }
  State state() const { return this->state_; }
  // The transport is up: sets the adapter up.
  void on_connected(uint32_t now);
  // The transport is down: drops whatever was running.
  void on_disconnected();
  // Polls once the adapter is idle; forgotten if the link drops first. Returns false when the link is down.
  bool request_poll() {
    if (this->transport_up_)
      this->poll_wanted_ = true;
    return this->transport_up_;
  }
  // Sends one command of your own once the adapter is idle, before any requested poll. `command` must be a string
  // literal, without '\r'; it must not change the settings in INIT_COMMANDS. Returns false when a command is still
  // unanswered, this one is too long or the link is down. Otherwise `done` is called exactly once.
  bool send_command(const char *command, ReplyFn done);
  void on_rx(const uint8_t *data, size_t len, uint32_t now);
  // Call from the main loop: timeouts, set-up retries, and the start and end of a poll.
  void loop(uint32_t now);

 protected:
  enum class Cmd : uint8_t { INIT, SET_HEADER, FC_HEADER, FC_DATA, FC_MODE, RX_FILTER, QUERY, USER };
  struct Item {
    Cmd cmd;
    uint16_t arg;  // INIT: index, QUERY: query index, SET_HEADER/FC_HEADER/RX_FILTER: CAN id
  };

  // Fixed-capacity FIFO: allocates only in ensure_capacity(), called from init().
  class CommandQueue {
   public:
    void ensure_capacity(size_t min_capacity);
    void clear() { this->size_ = this->head_ = 0; }
    // Drops the item when there is no room; counted so it can be reported.
    void push_back(Item item);
    size_t take_dropped();
    bool empty() const { return this->head_ >= this->size_; }
    Item pop_front() { return this->data_[this->head_++]; }
    // Removes the not yet sent queries to one ECU; returns how many.
    size_t remove_queries(const FixedVector<Query> &queries, uint16_t request_id);

   protected:
    std::unique_ptr<Item[]> data_;
    size_t capacity_{0};
    size_t size_{0};
    size_t head_{0};
    size_t dropped_{0};
  };

  static constexpr size_t LINE_SIZE = 48;
  static constexpr size_t CMD_SIZE = 24;
  static constexpr uint16_t NO_QUERY = 0xFFFF;
  static constexpr uint16_t NO_ID = 0xFFFF;

  void start_init_(uint32_t now);
  void start_(State state, uint32_t now);
  void enqueue_query_(uint16_t index);
  size_t format_(const Item &item, char *buf) const;
  void error_(bool routine, const char *format, ...) __attribute__((format(printf, 3, 4)));
  void flush_line_();
  void on_line_(const char *line, size_t len);
  void on_prompt_(uint32_t now);
  void end_query_();
  void stop_(State state);
  void send_next_(uint32_t now);
  void step_(uint32_t now);
  void abort_(State state);
  void finish_command_(const char *reply);

  SendFn send_{};
  ResultFn on_result_{};
  ErrorFn on_error_{};
  CycleEndFn on_cycle_end_{};
  SetupFailedFn on_setup_failed_{};
  ReplyFn command_done_{};
  const char *command_{nullptr};  // of send_command(), until answered
  FixedVector<Query> queries_;
  CommandQueue queue_;
  IsoTpAssembler asm_;
  uint32_t sent_at_{0};
  uint32_t init_at_{0};
  uint32_t timeout_ms_{5000};
  uint32_t replies_{0};
  const char *last_error_{nullptr};  // an ELM error line, or "?" for a rejected command
  size_t line_len_{0};
  uint16_t cur_query_{NO_QUERY};
  uint16_t cur_req_{NO_ID};
  uint16_t cur_resp_{NO_ID};
  char line_[LINE_SIZE];
  char cur_cmd_[CMD_SIZE];
  char reply_[LINE_SIZE + 1];  // to send_command()
  State state_{State::DISCONNECTED};
  Cmd cur_kind_{Cmd::INIT};
  uint8_t init_retries_{0};
  bool transport_up_{false};
  bool poll_wanted_{false};
  bool cycle_running_{false};  // its end is still to be reported
  bool waiting_{false};
  bool have_msg_{false};
  bool line_overflow_{false};
};

}  // namespace esphome::elm327
