#pragma once

#include "esphome/core/component.h"
#include "esphome/core/defines.h"
#include "esphome/core/helpers.h"
#ifdef USE_TEXT_SENSOR
#include "esphome/components/text_sensor/text_sensor.h"
#endif

#include <cstddef>
#include <memory>
#include <span>

#include "elm_client.h"

namespace esphome::elm327 {

// An ELM327 OBD adapter, however it is connected; a subclass carries the bytes. Sets the adapter up once connected,
// then on each request_poll() sends every registered UDS query in turn. The replies (PCI stripped, the response SID
// first) go to the result callbacks. Vehicle components register the queries, decode the replies and decide when to
// poll and when to hold the link; this component knows nothing about any vehicle.
class Elm327 : public Component {
 public:
  // max_queries is the size of the query table: one for each add_query() call
  explicit Elm327(size_t max_queries);
  void setup() override;
  void loop() override;
  void dump_config() override;

  // Adds a query to every poll; call before the first connection. `name` and `service` must be string literals.
  // Duplicates (same request_id and service) are ignored, so several entities can ask for the same reply. A gate
  // query goes first for its request_id, and without a positive reply the rest of that poll's queries to the ECU
  // are skipped. Code generation reserves the room with request_query_slots().
  void add_query(const char *name, uint16_t request_id, uint16_t response_id, const char *service, bool gate) {
    this->client_.add_query({name, request_id, response_id, service, gate});
  }

#ifdef ELM327_RESULT_CALLBACK_COUNT
  // Every positive reply, in the order received. The data is only valid during the call.
  template<typename F> void add_result_callback(F &&cb) { this->result_callbacks_.add(std::forward<F>(cb)); }
#endif
#ifdef ELM327_CYCLE_END_CALLBACK_COUNT
  // A poll ended (all queries done, or cut short by a timeout), with its number of positive replies; 0 means
  // nothing answered (asleep, out of range...).
  template<typename F> void add_cycle_end_callback(F &&cb) { this->cycle_end_callbacks_.add(std::forward<F>(cb)); }
#endif
#ifdef ELM327_DISCONNECT_CALLBACK_COUNT
  // The link to a connected adapter ended, lost or dropped by set_link_enabled(false).
  template<typename F> void add_disconnect_callback(F &&cb) { this->disconnect_callbacks_.add(std::forward<F>(cb)); }
#endif
  // Polls as soon as the adapter is idle. A request made while disconnected is refused (returns false): ask again
  // when is_connected(). One still waiting when the link drops is forgotten.
  bool request_poll();
  // Sends an AT command (e.g. "ATRV"); see ElmClient::send_command().
  bool send_command(const char *command, ElmClient::ReplyFn done) { return this->client_.send_command(command, done); }
  // Connects to the adapter, or disconnects and stays away; a connection with nothing to drop ignores it. Safe to
  // call from any of the callbacks above.
  virtual void set_link_enabled(bool enabled) {}
  // The link is up, though the set-up may still be running; is_ready() also needs it done and the adapter idle.
  bool is_connected() const { return this->link_up_; }
  // Connected, set up, and not polling.
  bool is_ready() const { return this->link_up_ && this->client_.state() == ElmClient::State::IDLE; }

  void set_command_timeout(uint32_t ms) { this->client_.set_command_timeout_ms(ms); }

#ifdef USE_TEXT_SENSOR
  // The setter must be called before setup(), which sizes its buffer; generated code does so.
  SUB_TEXT_SENSOR(raw_response)
#endif

 protected:
  // Writes `len` bytes to the adapter; false when that was not possible.
  virtual bool write_bytes(const char *text, size_t len) = 0;
  // Set-up keeps failing while the link is up: a subclass that can reconnect does so here.
  virtual void reconnect() {}

  // For the subclass: the adapter can now be written to; the link ended (also a failed attempt); bytes arrived.
  void connected_();
  void disconnected_();
  void receive_(const uint8_t *data, size_t len);
  // Drops whatever is running ahead of a deliberate disconnection, which disconnected_() then reports.
  void stop_client_() { this->client_.on_disconnected(); }

  void on_result_(const Query &query, std::span<const uint8_t> data);
  void on_error_(bool routine, const char *message);
  void on_cycle_end_(uint32_t replies);
  void on_setup_failed_();

  ElmClient client_;
#ifdef ELM327_RESULT_CALLBACK_COUNT
  StaticCallbackManager<ELM327_RESULT_CALLBACK_COUNT, void(const Query &, std::span<const uint8_t>)> result_callbacks_;
#endif
#ifdef ELM327_CYCLE_END_CALLBACK_COUNT
  StaticCallbackManager<ELM327_CYCLE_END_CALLBACK_COUNT, void(uint32_t)> cycle_end_callbacks_;
#endif
#ifdef ELM327_DISCONNECT_CALLBACK_COUNT
  StaticCallbackManager<ELM327_DISCONNECT_CALLBACK_COUNT, void()> disconnect_callbacks_;
#endif
#ifdef USE_TEXT_SENSOR
  std::unique_ptr<char[]> raw_buf_;  // "<name>=<hex>", allocated in setup() when raw_response is configured
#endif
  bool link_up_{false};
};

}  // namespace esphome::elm327
