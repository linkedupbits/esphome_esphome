#include <gtest/gtest.h>

#include <algorithm>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "esphome/components/logger/logger.h"
#include "esphome/components/text_sensor/text_sensor.h"
#include "esphome/components/elm327/elm327.h"
#include "esphome/core/application.h"
#include "fake_adapter.h"

namespace esphome::elm327::testing {

class Elm327Test : public ::testing::Test {
 protected:
  void SetUp() override {
    this->elm_.set_uart_parent(&this->adapter_);
    this->elm_.set_raw_response_text_sensor(&this->raw_response_);  // before setup(), which sizes its buffer
    this->elm_.setup();
    this->elm_.add_query("ecu", 0x79B, 0x7BB, "2101", false);
    this->elm_.add_result_callback([this](const Query &q, std::span<const uint8_t> data) {
      this->results_.emplace_back(q.name, std::vector<uint8_t>(data.begin(), data.end()));
      if (this->in_result_)
        this->in_result_();
    });
    this->elm_.add_cycle_end_callback([this](uint32_t replies) {
      this->cycle_ends_.push_back(replies);
      if (this->in_cycle_end_)
        this->in_cycle_end_();
    });
    this->elm_.add_disconnect_callback([this]() { this->disconnects_++; });
  }

  // One line and the '>' prompt, as the adapter sends them.
  void reply_(const std::string &line) {
    this->adapter_.rx(line + "\r\r>");
    this->loop_();
  }
  void loop_(uint32_t advance_ms = 20) {
    // Moves the loop clock on, which the component reads
    LoopBlockingGuard clock{nullptr, nullptr, App.get_loop_component_start_time() + advance_ms};
    this->elm_.loop();
  }
  void connect_(bool connected) {
    this->adapter_.connected = connected;
    this->loop_();
  }
  void answer_setup_() {
    for (const char *command : {"ATZ", "ATE0", "ATL0", "ATS0", "ATH1", "ATCAF1", "ATSP6", "ATAT1", "ATST64"}) {
      ASSERT_EQ(this->adapter_.sent.back(), command);
      this->reply_("OK");
    }
  }
  // Connects, answers the set-up and starts a poll, answering up to the query.
  void poll_up_to_query_() {
    this->connect_(true);
    this->answer_setup_();
    ASSERT_TRUE(this->elm_.request_poll());
    this->loop_();
    for (int i = 0; i < 10 && this->adapter_.sent.back() != "2101"; i++)
      this->reply_("OK");
    ASSERT_EQ(this->adapter_.sent.back(), "2101");
  }
  void on_answer_(const char *reply) { this->answers_.emplace_back(reply == nullptr ? "<none>" : reply); }
  bool send_voltage_command_() { return this->elm_.send_command("ATRV", bind_method<&Elm327Test::on_answer_>(this)); }
  size_t count_sent_(const char *command) const {
    return std::count(this->adapter_.sent.begin(), this->adapter_.sent.end(), command);
  }

  FakeAdapter adapter_;
  Elm327 elm_{8};
  text_sensor::TextSensor raw_response_;
  std::vector<std::pair<std::string, std::vector<uint8_t>>> results_;
  std::vector<uint32_t> cycle_ends_;
  int disconnects_{0};
  std::vector<std::string> answers_;
  std::function<void()> in_result_;
  std::function<void()> in_cycle_end_;
};

TEST(Elm327SetUpOrder, QueryRefusedBeforeSetUpIsLogged) {
  Elm327 elm{8};
  // The test logger only prints while it has a baud rate
  const uint32_t baud_rate = logger::global_logger->get_baud_rate();
  logger::global_logger->set_baud_rate(115200);
  ::testing::internal::CaptureStdout();
  elm.add_query("abcdefghijklmnopqrstuvwxyz0123456", 0x79B, 0x7BB, "2101", false);  // 33 characters
  const std::string log = ::testing::internal::GetCapturedStdout();
  logger::global_logger->set_baud_rate(baud_rate);
  EXPECT_NE(log.find("Query name longer than 32 characters"), std::string::npos) << log;
}

TEST_F(Elm327Test, ResultReachesCallbacksAndTextSensor) {
  this->poll_up_to_query_();
  this->reply_("7BB03620102");
  ASSERT_EQ(this->results_.size(), 1u);
  EXPECT_EQ(this->results_[0].first, "ecu");
  EXPECT_EQ(this->results_[0].second, std::vector<uint8_t>({0x62, 0x01, 0x02}));
  EXPECT_EQ(this->raw_response_.state, "ecu=620102");
  EXPECT_EQ(this->cycle_ends_, std::vector<uint32_t>({1}));
}

TEST_F(Elm327Test, DisconnectCallbackOnlyAfterAWorkingLink) {
  this->connect_(false);  // a failed connection attempt
  EXPECT_EQ(this->disconnects_, 0);
  this->connect_(true);
  this->answer_setup_();
  this->connect_(false);
  EXPECT_EQ(this->disconnects_, 1);
  this->connect_(false);
  EXPECT_EQ(this->disconnects_, 1);
}

TEST_F(Elm327Test, BytesFromBeforeTheConnectionAreDropped) {
  this->adapter_.rx("ELM327 v1.5\r\r>");
  this->connect_(true);
  this->loop_();
  EXPECT_EQ(this->adapter_.sent, std::vector<std::string>({"ATZ"}));  // still waiting for its answer
}

TEST_F(Elm327Test, RequestPollFromResultCallbackRunsNextPoll) {
  this->in_result_ = [this]() { EXPECT_TRUE(this->elm_.request_poll()); };
  this->poll_up_to_query_();
  this->reply_("7BB03620102");
  this->loop_();  // starts the second poll
  EXPECT_EQ(this->count_sent_("2101"), 2u);
  EXPECT_EQ(this->adapter_.sent.back(), "2101");
}

TEST_F(Elm327Test, SendCommandFromCycleEndCallback) {
  this->in_cycle_end_ = [this]() { EXPECT_TRUE(this->send_voltage_command_()); };
  this->poll_up_to_query_();
  this->reply_("7BB03620102");
  this->loop_();  // sends the command
  EXPECT_EQ(this->adapter_.sent.back(), "ATRV");
  this->reply_("12.6V");
  EXPECT_EQ(this->answers_, std::vector<std::string>({"12.6V"}));
}

TEST_F(Elm327Test, LinkDroppedInACallbackEndsThePoll) {
  this->elm_.add_query("more", 0x79B, 0x7BB, "2102", false);  // still queued when the link is dropped
  this->in_result_ = [this]() { this->adapter_.connected = false; };
  this->poll_up_to_query_();
  const size_t sent = this->adapter_.sent.size();
  this->reply_("7BB03620102");
  this->loop_();
  this->loop_(6000);
  EXPECT_EQ(this->adapter_.sent.size(), sent);
  EXPECT_FALSE(this->elm_.is_connected());
  EXPECT_FALSE(this->elm_.request_poll());
  EXPECT_EQ(this->disconnects_, 1);
}

TEST_F(Elm327Test, RestartDuringPollEndsItAndSetsUpAgain) {
  this->poll_up_to_query_();
  this->reply_("ELM327 v1.5");
  EXPECT_EQ(this->cycle_ends_, std::vector<uint32_t>({0}));
  EXPECT_EQ(this->disconnects_, 0);
  this->answer_setup_();
  EXPECT_TRUE(this->elm_.is_ready());
}

}  // namespace esphome::elm327::testing
