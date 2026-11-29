#pragma once
// Transport-independent ELM327 client + ISO-TP reassembly for talking UDS to vehicle ECUs
// through an ELM327 adapter (here a LELink2 over BLE). No ESPHome dependencies so it can be
// unit-tested on a PC.
//
// Assumed ELM settings (see INIT_COMMANDS): echo off, linefeeds off, spaces off, headers ON,
// auto-formatting ON (ELM adds/strips nothing for us except flow control), protocol 6
// (ISO 15765-4, 11 bit, 500 kbaud). With headers on the ELM prints every CAN frame as
// "<3 hex id><PCI + data bytes>", e.g. "7BB037F2111" or "7BB10..." / "7BB21...".
// We reassemble multi-frame messages ourselves from those lines.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace esphome::elm327_ble {

struct Query {
  std::string name;
  uint16_t request_id;   // CAN id the request goes to, e.g. 0x79B
  uint16_t response_id;  // e.g. 0x7BB
  std::string service;   // hex payload without PCI, e.g. "2101"
  // Gate: if this query gets no positive reply, skip the rest of this cycle's queries to the
  // same request_id (e.g. a diagnostic session request: no answer means the ECU is asleep).
  bool gate{false};
};

struct IsoTpMessage {
  uint16_t id{0};
  std::vector<uint8_t> data;
};

inline int hex_val(char c) {
  if (c >= '0' && c <= '9')
    return c - '0';
  if (c >= 'A' && c <= 'F')
    return c - 'A' + 10;
  if (c >= 'a' && c <= 'f')
    return c - 'a' + 10;
  return -1;
}

// Parses one ELM output line "<id:3 hex><1..8 bytes hex>" (spaces tolerated).
// Returns false for anything else (OK, NO DATA, echoes, banners, ...).
inline bool parse_frame_line(const std::string &raw, uint16_t &id, std::vector<uint8_t> &bytes) {
  std::string s;
  for (char c : raw) {
    if (c != ' ')
      s.push_back(c);
  }
  if (s.size() < 5 || s.size() > 3 + 16 || ((s.size() - 3) % 2) != 0)
    return false;
  uint16_t v = 0;
  for (size_t i = 0; i < 3; i++) {
    int h = hex_val(s[i]);
    if (h < 0)
      return false;
    v = static_cast<uint16_t>((v << 4) | h);
  }
  if (v > 0x7FF)
    return false;
  std::vector<uint8_t> out;
  for (size_t i = 3; i < s.size(); i += 2) {
    int hi = hex_val(s[i]), lo = hex_val(s[i + 1]);
    if (hi < 0 || lo < 0)
      return false;
    out.push_back(static_cast<uint8_t>((hi << 4) | lo));
  }
  id = v;
  bytes = std::move(out);
  return true;
}

inline std::string to_hex(const std::vector<uint8_t> &d) {
  static const char *k = "0123456789ABCDEF";
  std::string s;
  for (uint8_t b : d) {
    s.push_back(k[b >> 4]);
    s.push_back(k[b & 0xF]);
  }
  return s;
}

class IsoTpAssembler {
 public:
  void reset() {
    active_ = false;
    buf_.clear();
  }

  // Feed one CAN frame's data bytes (PCI first). Returns true when `out` holds a complete message.
  bool feed(uint16_t id, const std::vector<uint8_t> &d, IsoTpMessage &out) {
    if (d.empty())
      return false;
    switch (d[0] >> 4) {
      case 0: {  // single frame
        size_t len = d[0] & 0x0F;
        if (len == 0 || len > 7 || len > d.size() - 1)
          return false;
        active_ = false;
        out.id = id;
        out.data.assign(d.begin() + 1, d.begin() + 1 + len);
        return true;
      }
      case 1: {  // first frame
        if (d.size() < 3)
          return false;
        expected_ = static_cast<size_t>(((d[0] & 0x0F) << 8) | d[1]);
        if (expected_ < 8) {
          active_ = false;
          return false;
        }
        active_ = true;
        id_ = id;
        next_seq_ = 1;
        buf_.assign(d.begin() + 2, d.end());
        if (buf_.size() > 6)
          buf_.resize(6);
        return false;
      }
      case 2: {  // consecutive frame
        if (!active_ || id != id_)
          return false;
        if ((d[0] & 0x0F) != next_seq_) {
          active_ = false;
          return false;
        }
        next_seq_ = (next_seq_ + 1) & 0x0F;
        size_t take = std::min(expected_ - buf_.size(), d.size() - 1);
        buf_.insert(buf_.end(), d.begin() + 1, d.begin() + 1 + take);
        if (buf_.size() >= expected_) {
          active_ = false;
          out.id = id_;
          out.data = buf_;
          return true;
        }
        return false;
      }
      default:  // flow control etc: ignore
        return false;
    }
  }

 private:
  bool active_{false};
  uint16_t id_{0};
  size_t expected_{0};
  uint8_t next_seq_{0};
  std::vector<uint8_t> buf_;
};

class ElmClient {
 public:
  using SendFn = std::function<bool(const std::string &)>;  // must transmit text verbatim (BLE write)
  using ResultFn = std::function<void(const Query &, const std::vector<uint8_t> &)>;
  using ErrorFn = std::function<void(const std::string &)>;
  enum class State { DISCONNECTED, INIT, IDLE, RUNNING };

  void set_send(SendFn f) { send_ = std::move(f); }
  void set_on_result(ResultFn f) { on_result_ = std::move(f); }
  void set_on_error(ErrorFn f) { on_error_ = std::move(f); }
  void set_command_timeout_ms(uint32_t ms) { timeout_ms_ = ms; }
  // Ignores a duplicate (same request_id and service). Keeps queries to one request_id
  // together, in the order added, so the header is switched once per ECU per cycle. A gate
  // query always goes first in its ECU's group, whenever it is added.
  bool add_query(Query q) {
    size_t insert_at = queries_.size();
    size_t first_of_ecu = queries_.size();
    bool seen_ecu = false;
    for (size_t i = 0; i < queries_.size(); i++) {
      if (queries_[i].request_id != q.request_id)
        continue;
      if (queries_[i].service == q.service)
        return false;
      if (!seen_ecu)
        first_of_ecu = i;
      seen_ecu = true;
      insert_at = i + 1;
    }
    if (!seen_ecu) {
      insert_at = queries_.size();
    } else if (q.gate) {
      insert_at = first_of_ecu;  // a gate always runs first for its ECU
    }
    queries_.insert(queries_.begin() + insert_at, std::move(q));
    return true;
  }
  const std::vector<Query> &queries() const { return queries_; }
  State state() const { return state_; }

  // Call once the BLE notify subscription is active.
  void on_connected(uint32_t now) {
    ensure_queue_capacity_();
    reset_();
    state_ = State::INIT;
    for (const char *c : INIT_COMMANDS)
      queue_.push_back({c, -1});
    report_dropped_();
    send_next_(now);
  }
  void on_disconnected() {
    reset_();
    state_ = State::DISCONNECTED;
  }

  // Queue one poll of every query. Ignored unless idle.
  void start_cycle(uint32_t now) {
    if (state_ != State::IDLE)
      return;
    state_ = State::RUNNING;
    // A query added after the first connection (add_query() doesn't forbid it, even though
    // queries are meant to be registered during setup()) needs queue_ to grow to fit it.
    ensure_queue_capacity_();
    // queue_ keeps its capacity between cycles; clear() just resets it for reuse -- the previous
    // cycle already drained it, since we're only here when IDLE.
    queue_.clear();
    for (size_t i = 0; i < queries_.size(); i++)
      enqueue_query_(i);
    report_dropped_();
    send_next_(now);
  }

  void on_rx(const uint8_t *data, size_t n, uint32_t now) {
    for (size_t i = 0; i < n; i++) {
      char c = static_cast<char>(data[i]);
      if (c == '>') {
        flush_line_();
        on_prompt_(now);
      } else if (c == '\r' || c == '\n') {
        flush_line_();
      } else {
        line_.push_back(c);
      }
    }
  }

  // Call from loop(): detects a command that never produced a prompt.
  void loop(uint32_t now) {
    if (waiting_ && static_cast<uint32_t>(now - sent_at_) > timeout_ms_) {
      error_("timeout waiting for prompt after '" + cur_cmd_ + "'");
      bool was_init = state_ == State::INIT;
      queue_.clear();
      waiting_ = false;
      cur_query_ = -1;
      state_ = was_init ? State::DISCONNECTED : State::IDLE;
    }
  }

 private:
  struct Item {
    std::string cmd;
    int query_idx;
  };

  // A fixed-capacity FIFO of commands. Unlike std::deque (which allocates in 512-byte blocks on
  // every push/pop), this only (re)allocates in ensure_capacity(), and never on push_back/clear.
  class CommandQueue {
   public:
    // Grows to at least `min_capacity`, carrying over any existing (sent or still-queued)
    // items. A no-op -- so allocation-free -- whenever the capacity already suffices, which is
    // every call after the one that first reaches the eventual high-water mark.
    void ensure_capacity(size_t min_capacity) {
      if (min_capacity <= capacity_)
        return;
      auto new_data = std::make_unique<Item[]>(min_capacity);
      for (size_t i = 0; i < size_; i++)
        new_data[i] = std::move(data_[i]);
      data_ = std::move(new_data);
      capacity_ = min_capacity;
    }
    void clear() {
      size_ = 0;
      head_ = 0;
    }
    // Drops the item if ensure_capacity() wasn't called with enough room; counted so the caller
    // can report it -- this should never actually happen, so it's a bug if it does.
    void push_back(Item item) {
      if (size_ < capacity_) {
        data_[size_++] = std::move(item);
      } else {
        dropped_++;
      }
    }
    // Returns the count of pushes dropped since the last call, resetting it to 0.
    size_t take_dropped() {
      size_t d = dropped_;
      dropped_ = 0;
      return d;
    }
    bool empty() const { return head_ >= size_; }
    Item &front() { return data_[head_]; }
    void pop_front() { head_++; }
    // Removes not-yet-sent items matching pred, keeping the rest in order. Returns the count removed.
    template<typename Pred> size_t erase_if(Pred pred) {
      size_t write = head_, removed = 0;
      for (size_t read = head_; read < size_; read++) {
        if (pred(data_[read])) {
          removed++;
          continue;
        }
        if (write != read)
          data_[write] = std::move(data_[read]);
        write++;
      }
      size_ = write;
      return removed;
    }

   private:
    std::unique_ptr<Item[]> data_;
    size_t capacity_{0};
    size_t size_{0};
    size_t head_{0};
    size_t dropped_{0};
  };

  // Echo off, linefeeds off, spaces off, headers on, auto-format on, ISO 15765-4 11 bit/500 kbaud,
  // adaptive timing 1, longer timeout (0x64 * 4 ms) for slow multi-frame replies.
  static constexpr const char *INIT_COMMANDS[] = {"ATZ",    "ATE0",  "ATL0",  "ATS0",  "ATH1",
                                                  "ATCAF1", "ATSP6", "ATAT1", "ATST64"};
  // Worst case per query in enqueue_query_(): ATSH/ATFCSH/ATFCSD/ATFCSM1 (new ECU) + ATCRA (new
  // response filter) + the command itself.
  static constexpr size_t MAX_ITEMS_PER_QUERY = 6;

  void reset_() {
    queue_.clear();
    line_.clear();
    asm_.reset();
    waiting_ = false;
    cur_query_ = -1;
    have_msg_ = false;
    last_error_.clear();
    cur_req_ = cur_resp_ = 0xFFFF;
  }

  // The most queue_ ever needs to hold at once: the init handshake, or one full poll cycle.
  void ensure_queue_capacity_() {
    constexpr size_t num_init_commands = sizeof(INIT_COMMANDS) / sizeof(INIT_COMMANDS[0]);
    queue_.ensure_capacity(std::max(num_init_commands, queries_.size() * MAX_ITEMS_PER_QUERY));
  }

  // Logs (once) if queue_ ever had to drop a command -- it shouldn't, since ensure_queue_capacity_()
  // is called before every use; a drop here means that sizing is wrong.
  void report_dropped_() {
    if (size_t d = queue_.take_dropped(); d > 0)
      error_(size_to_str(d) + " commands dropped, queue capacity too small (this is a bug)");
  }

  static std::string size_to_str(size_t v) {
    char buf[20];
    snprintf(buf, sizeof(buf), "%zu", v);
    return buf;
  }

  static std::string hex3(uint16_t v) {
    static const char *k = "0123456789ABCDEF";
    std::string s;
    s.push_back(k[(v >> 8) & 0xF]);
    s.push_back(k[(v >> 4) & 0xF]);
    s.push_back(k[v & 0xF]);
    return s;
  }

  void enqueue_query_(size_t i) {
    const Query &q = queries_[i];
    if (q.request_id != cur_req_) {
      queue_.push_back({"ATSH" + hex3(q.request_id), -1});
      queue_.push_back({"ATFCSH" + hex3(q.request_id), -1});
      queue_.push_back({"ATFCSD300000", -1});
      queue_.push_back({"ATFCSM1", -1});
      cur_req_ = q.request_id;
    }
    if (q.response_id != cur_resp_) {
      queue_.push_back({"ATCRA" + hex3(q.response_id), -1});
      cur_resp_ = q.response_id;
    }
    queue_.push_back({q.service, static_cast<int>(i)});
  }

  void error_(const std::string &m) {
    if (on_error_)
      on_error_(m);
  }

  // Drops this cycle's remaining queries to one ECU (its header AT commands are harmless).
  void skip_ecu_(uint16_t request_id) {
    size_t removed = queue_.erase_if([this, request_id](const Item &it) {
      return it.query_idx >= 0 && queries_[it.query_idx].request_id == request_id;
    });
    if (removed > 0)
      error_("skipped " + size_to_str(removed) + " queries to 0x" + hex3(request_id) + " (no answer, asleep?)");
  }

  void flush_line_() {
    size_t b = line_.find_first_not_of(' ');
    if (b == std::string::npos) {
      line_.clear();
      return;
    }
    size_t e = line_.find_last_not_of(' ');
    std::string l = line_.substr(b, e - b + 1);
    line_.clear();
    on_line_(l);
  }

  static bool is_known_error(const std::string &l) {
    static const char *k[] = {"NO DATA",  "CAN ERROR",  "BUFFER FULL", "BUS BUSY",          "BUS ERROR",
                              "FB ERROR", "DATA ERROR", "STOPPED",     "UNABLE TO CONNECT", "ERROR"};
    for (const char *s : k) {
      if (l == s)
        return true;
    }
    return false;
  }

  void on_line_(const std::string &l) {
    if (!waiting_)
      return;
    if (cur_query_ >= 0) {
      uint16_t id;
      std::vector<uint8_t> b;
      if (parse_frame_line(l, id, b)) {
        if (id == queries_[cur_query_].response_id) {
          IsoTpMessage m;
          if (asm_.feed(id, b, m) && !have_msg_) {
            msg_ = std::move(m);
            have_msg_ = true;
          }
        }
        return;
      }
    }
    if (l == "?") {
      last_error_ = "adapter rejected '" + cur_cmd_ + "'";
    } else if (is_known_error(l)) {
      last_error_ = l;
    }
  }

  void on_prompt_(uint32_t now) {
    if (!waiting_)
      return;  // stray prompt
    waiting_ = false;
    if (cur_query_ >= 0) {
      const Query &q = queries_[cur_query_];
      bool ok = false;
      if (have_msg_) {
        if (msg_.data.size() >= 3 && msg_.data[0] == 0x7F) {
          error_(q.name + ": negative response, service 0x" + to_hex({msg_.data[1]}) + " code 0x" +
                 to_hex({msg_.data[2]}));
        } else {
          ok = true;
          if (on_result_)
            on_result_(q, msg_.data);
        }
      } else {
        error_(q.name + ": " + (last_error_.empty() ? "no response" : last_error_));
      }
      // Skip the rest of this cycle's queries to this ECU: either it answered CAN ERROR (asleep --
      // on a Nissan Leaf the meter, 0x743, answers CAN ERROR while L2 charging but the VCM still
      // answers, 2026-11-23), or it was the gate query and got no positive reply.
      if (!ok && (last_error_ == "CAN ERROR" || q.gate)) {
        this->skip_ecu_(q.request_id);
      }
    } else if (!last_error_.empty()) {
      error_(last_error_);
    }
    cur_query_ = -1;
    have_msg_ = false;
    last_error_.clear();
    asm_.reset();
    if (queue_.empty()) {
      if (state_ == State::INIT || state_ == State::RUNNING)
        state_ = State::IDLE;
      return;
    }
    send_next_(now);
  }

  void send_next_(uint32_t now) {
    Item it = queue_.front();
    queue_.pop_front();
    cur_cmd_ = it.cmd;
    cur_query_ = it.query_idx;
    have_msg_ = false;
    last_error_.clear();
    asm_.reset();
    sent_at_ = now;
    waiting_ = true;
    if (!send_ || !send_(it.cmd + "\r")) {
      error_("send failed for '" + it.cmd + "'");
      queue_.clear();
      waiting_ = false;
      cur_query_ = -1;
      state_ = state_ == State::INIT ? State::DISCONNECTED : State::IDLE;
    }
  }

  SendFn send_;
  ResultFn on_result_;
  ErrorFn on_error_;
  std::vector<Query> queries_;
  CommandQueue queue_;
  std::string line_, cur_cmd_, last_error_;
  IsoTpAssembler asm_;
  IsoTpMessage msg_;
  State state_{State::DISCONNECTED};
  bool waiting_{false}, have_msg_{false};
  int cur_query_{-1};
  uint16_t cur_req_{0xFFFF}, cur_resp_{0xFFFF};
  uint32_t sent_at_{0}, timeout_ms_{5000};
};

}  // namespace esphome::elm327_ble
