#include <gtest/gtest.h>

#include <algorithm>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "esphome/components/logger/logger.h"
#include "esphome/components/text_sensor/text_sensor.h"
#include "esphome/core/hal.h"
#include "fake_elm327.h"

namespace esphome::elm327::testing {

class Elm327Test : public ::testing::Test {
 protected:
  void SetUp() override {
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
  void reply_(const std::string &line) { this->elm_.rx(line + "\r\r>"); }
  // The component stamps what it sends with millis(), which in tests only delay() moves on
  void tick_(uint32_t advance_ms = 20) {
    delay(advance_ms);
    this->elm_.tick(millis());
  }
  void answer_setup_() {
    for (const char *command : {"ATZ", "ATE0", "ATL0", "ATS0", "ATH1", "ATCAF1", "ATSP6", "ATAT1", "ATST64"}) {
      ASSERT_EQ(this->elm_.sent.back(), command);
      this->reply_("OK");
    }
  }
  // Connects, answers the set-up and starts a poll, answering up to the query.
  void poll_up_to_query_() {
    this->elm_.connect();
    this->answer_setup_();
    ASSERT_TRUE(this->elm_.request_poll());
    this->tick_();
    for (int i = 0; i < 10 && this->elm_.sent.back() != "2101"; i++)
      this->reply_("OK");
    ASSERT_EQ(this->elm_.sent.back(), "2101");
  }
  void on_answer_(const char *reply) { this->answers_.emplace_back(reply == nullptr ? "<none>" : reply); }
  bool send_voltage_command_() { return this->elm_.send_command("ATRV", bind_method<&Elm327Test::on_answer_>(this)); }
  size_t count_sent_(const char *command) const {
    return std::count(this->elm_.sent.begin(), this->elm_.sent.end(), command);
  }

  FakeElm327 elm_;
  text_sensor::TextSensor raw_response_;
  std::vector<std::pair<std::string, std::vector<uint8_t>>> results_;
  std::vector<uint32_t> cycle_ends_;
  int disconnects_{0};
  std::vector<std::string> answers_;
  std::function<void()> in_result_;
  std::function<void()> in_cycle_end_;
};

TEST(Elm327SetUpOrder, QueryRefusedBeforeSetUpIsLogged) {
  FakeElm327 elm;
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
  EXPECT_TRUE(this->cycle_ends_.empty());
  this->tick_();
  EXPECT_EQ(this->cycle_ends_, std::vector<uint32_t>({1}));
}

TEST_F(Elm327Test, DisconnectCallbackOnlyAfterAWorkingLink) {
  this->elm_.disconnect();  // a failed connection attempt
  EXPECT_EQ(this->disconnects_, 0);
  this->elm_.connect();
  this->answer_setup_();
  this->elm_.disconnect();
  EXPECT_EQ(this->disconnects_, 1);
  this->elm_.disconnect();
  EXPECT_EQ(this->disconnects_, 1);
}

TEST_F(Elm327Test, SetUpFailureCallsReconnect) {
  this->elm_.connect();
  for (int i = 0; i < 60; i++)
    this->tick_(1000);
  EXPECT_EQ(this->elm_.reconnects, 1);
  EXPECT_EQ(this->count_sent_("ATZ"), 1u + ElmClient::MAX_INIT_RETRIES);
  EXPECT_FALSE(this->elm_.is_connected());
  EXPECT_EQ(this->disconnects_, 1);
}

TEST_F(Elm327Test, RequestPollFromResultCallbackRunsNextPoll) {
  this->in_result_ = [this]() { EXPECT_TRUE(this->elm_.request_poll()); };
  this->poll_up_to_query_();
  this->reply_("7BB03620102");
  this->tick_();  // ends the first poll
  this->tick_();  // starts the second
  EXPECT_EQ(this->count_sent_("2101"), 2u);
  EXPECT_EQ(this->elm_.sent.back(), "2101");
}

TEST_F(Elm327Test, SendCommandFromCycleEndCallback) {
  this->in_cycle_end_ = [this]() { EXPECT_TRUE(this->send_voltage_command_()); };
  this->poll_up_to_query_();
  this->reply_("7BB03620102");
  this->tick_();  // ends the poll
  this->tick_();  // sends the command
  EXPECT_EQ(this->elm_.sent.back(), "ATRV");
  this->reply_("12.6V");
  EXPECT_EQ(this->answers_, std::vector<std::string>({"12.6V"}));
}

TEST_F(Elm327Test, SetLinkEnabledFalseFromCallbackStopsSending) {
  this->elm_.add_query("more", 0x79B, 0x7BB, "2102", false);  // still queued when the link is dropped
  this->in_result_ = [this]() {
    this->elm_.set_link_enabled(false);
    this->elm_.disconnect();  // as the BLE stack would
  };
  this->poll_up_to_query_();
  const size_t sent = this->elm_.sent.size();
  this->reply_("7BB03620102");
  this->tick_();
  this->tick_(6000);
  EXPECT_EQ(this->elm_.sent.size(), sent);
  EXPECT_FALSE(this->elm_.link_enabled);
  EXPECT_FALSE(this->elm_.is_connected());
  EXPECT_EQ(this->disconnects_, 1);
  EXPECT_TRUE(this->cycle_ends_.empty());
}

}  // namespace esphome::elm327::testing
