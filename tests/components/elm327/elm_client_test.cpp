#include <gtest/gtest.h>

#include <cstring>
#include <string>
#include <vector>

#include "esphome/components/elm327/elm_client.h"

namespace esphome::elm327::testing {

static std::vector<uint8_t> frame(const char *line, uint16_t &id) {
  std::array<uint8_t, 8> bytes{};
  size_t count = 0;
  EXPECT_TRUE(parse_frame_line(line, strlen(line), id, bytes, count)) << line;
  return {bytes.begin(), bytes.begin() + count};
}

TEST(ParseFrameLine, SingleFrame) {
  uint16_t id;
  EXPECT_EQ(frame("7BB037F2111", id), std::vector<uint8_t>({0x03, 0x7F, 0x21, 0x11}));
  EXPECT_EQ(id, 0x7BB);
}

TEST(ParseFrameLine, TolerantOfSpaces) {
  uint16_t id;
  EXPECT_EQ(frame("7BB 03 7F 21 11", id), std::vector<uint8_t>({0x03, 0x7F, 0x21, 0x11}));
  EXPECT_EQ(id, 0x7BB);
}

TEST(ParseFrameLine, RejectsNonFrameText) {
  uint16_t id;
  std::array<uint8_t, 8> bytes;
  size_t count;
  for (const char *line : {"NO DATA", "OK", "", "7BB0", "7BB", "8BB0102", "7BB000102030405060708"})
    EXPECT_FALSE(parse_frame_line(line, strlen(line), id, bytes, count)) << line;
}

static IsoTpAssembler::Result feed(IsoTpAssembler &a, uint16_t id, std::vector<uint8_t> data) {
  return a.feed(id, {data.data(), data.size()});
}

static std::vector<uint8_t> message(const IsoTpAssembler &a) { return {a.message().begin(), a.message().end()}; }

TEST(IsoTpAssemblerTest, SingleFrame) {
  IsoTpAssembler a;
  EXPECT_EQ(feed(a, 0x7BB, {0x03, 0x62, 0x01, 0x02}), IsoTpAssembler::Result::COMPLETE);
  EXPECT_EQ(message(a), std::vector<uint8_t>({0x62, 0x01, 0x02}));
}

TEST(IsoTpAssemblerTest, MultiFrame) {
  IsoTpAssembler a;
  // First frame: 10 bytes in all, 6 here; then a consecutive frame with the other 4.
  EXPECT_EQ(feed(a, 0x7BB, {0x10, 0x0A, 0x61, 0x01, 0x02, 0x03, 0x04, 0x05}), IsoTpAssembler::Result::PENDING);
  EXPECT_EQ(feed(a, 0x7BB, {0x21, 0x06, 0x07, 0x08, 0x09}), IsoTpAssembler::Result::COMPLETE);
  EXPECT_EQ(message(a), std::vector<uint8_t>({0x61, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09}));
}

TEST(IsoTpAssemblerTest, WrongEcuOrSequenceIsIgnored) {
  IsoTpAssembler a;
  EXPECT_EQ(feed(a, 0x7BB, {0x10, 0x0A, 0x61, 0x01, 0x02, 0x03, 0x04, 0x05}), IsoTpAssembler::Result::PENDING);
  EXPECT_EQ(feed(a, 0x743, {0x21, 0x99}), IsoTpAssembler::Result::PENDING);
  EXPECT_EQ(feed(a, 0x7BB, {0x21, 0x06, 0x07, 0x08, 0x09}), IsoTpAssembler::Result::COMPLETE);
  // A sequence gap drops the message.
  EXPECT_EQ(feed(a, 0x7BB, {0x10, 0x0A, 0x61, 0x01, 0x02, 0x03, 0x04, 0x05}), IsoTpAssembler::Result::PENDING);
  EXPECT_EQ(feed(a, 0x7BB, {0x22, 0x06, 0x07, 0x08, 0x09}), IsoTpAssembler::Result::PENDING);
  EXPECT_EQ(feed(a, 0x7BB, {0x21, 0x06, 0x07, 0x08, 0x09}), IsoTpAssembler::Result::PENDING);
}

TEST(IsoTpAssemblerTest, TooLongIsReported) {
  IsoTpAssembler a;
  EXPECT_EQ(feed(a, 0x7BB, {0x13, 0x00, 0x61, 0x01, 0x02, 0x03, 0x04, 0x05}), IsoTpAssembler::Result::TOO_LONG);
  EXPECT_EQ(feed(a, 0x7BB, {0x21, 0x06}), IsoTpAssembler::Result::PENDING);
}

static std::vector<std::string> names(const ElmClient &client) {
  std::vector<std::string> out;
  for (const auto &q : client.queries())
    out.emplace_back(q.name);
  return out;
}

TEST(AddQueryTest, GroupsByEcuAndPutsGateFirst) {
  ElmClient client;
  client.init(8);
  EXPECT_TRUE(client.add_query({"b", 0x79B, 0x7BB, "2102"}));
  EXPECT_TRUE(client.add_query({"other", 0x797, 0x79A, "2103"}));
  EXPECT_TRUE(client.add_query({"c", 0x79B, 0x7BB, "2104"}));
  EXPECT_TRUE(client.add_query({"gate", 0x79B, 0x7BB, "2101", true}));
  EXPECT_EQ(names(client), std::vector<std::string>({"gate", "b", "c", "other"}));
}

TEST(AddQueryTest, IgnoresDuplicateRequestAndService) {
  ElmClient client;
  client.init(8);
  EXPECT_TRUE(client.add_query({"a", 0x79B, 0x7BB, "2101"}));
  EXPECT_FALSE(client.add_query({"a_again", 0x79B, 0x7BB, "2101"}));
  EXPECT_EQ(client.queries().size(), 1u);
}

TEST(AddQueryTest, RejectsLongName) {
  ElmClient client;
  client.init(8);
  // 33 characters: one more than Query::MAX_NAME_LEN
  EXPECT_FALSE(client.add_query({"abcdefghijklmnopqrstuvwxyz0123456", 0x79B, 0x7BB, "2101"}));
  EXPECT_EQ(client.queries().size(), 0u);
  // 32 characters is still accepted
  EXPECT_TRUE(client.add_query({"abcdefghijklmnopqrstuvwxyz012345", 0x79B, 0x7BB, "2101"}));
  EXPECT_EQ(client.queries().size(), 1u);
}

TEST(AddQueryTest, RefusesWhenFull) {
  ElmClient client;
  client.init(1);
  EXPECT_TRUE(client.add_query({"a", 0x79B, 0x7BB, "2101"}));
  EXPECT_FALSE(client.add_query({"b", 0x79B, 0x7BB, "2102"}));
  EXPECT_EQ(names(client), std::vector<std::string>({"a"}));
}

// Drives a session the way the hub does; each callback can be told to disconnect the client.
class ElmClientTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->client_.init(8);
    this->client_.set_send(bind_method<&ElmClientTest::send_>(this));
    this->client_.set_on_result(bind_method<&ElmClientTest::on_result_>(this));
    this->client_.set_on_error(bind_method<&ElmClientTest::on_error_>(this));
    this->client_.set_on_cycle_end(bind_method<&ElmClientTest::on_cycle_end_>(this));
  }

  bool send_(const char *text, size_t len) {
    EXPECT_EQ(text[len - 1], '\r');
    this->sent_.emplace_back(text, len - 1);
    return true;
  }
  void on_result_(const Query &q, std::span<const uint8_t> data) {
    this->results_.emplace_back(q.name, std::vector<uint8_t>(data.begin(), data.end()));
    if (this->disconnect_in_ == "result")
      this->client_.on_disconnected();
  }
  void on_error_(bool /*routine*/, const char *message) { this->errors_.emplace_back(message); }
  void on_reply_(const char *reply) {
    this->replies_.emplace_back(reply == nullptr ? "<none>" : reply);
    if (this->disconnect_in_ == "reply")
      this->client_.on_disconnected();
  }
  bool command_(const char *command) {
    return this->client_.send_command(command, bind_method<&ElmClientTest::on_reply_>(this));
  }
  void on_cycle_end_(uint32_t replies) {
    this->cycle_ends_.push_back(replies);
    if (this->disconnect_in_ == "cycle_end")
      this->client_.on_disconnected();
  }

  // One line and the '>' prompt, as the adapter sends them.
  void reply_(const std::string &line) {
    std::string text = line + "\r\r>";
    this->client_.on_rx(reinterpret_cast<const uint8_t *>(text.data()), text.size(), this->now_);
  }
  void reply_ok_until_(const std::string &cmd) {
    for (int i = 0; i < 20 && this->sent_.back() != cmd; i++)
      this->reply_("OK");
    ASSERT_EQ(this->sent_.back(), cmd);
  }
  // Connects and answers the set-up, then starts the first poll.
  void connect_() {
    this->client_.on_connected(this->now_);
    this->reply_ok_until_("ATST64");
    this->reply_("OK");
    ASSERT_EQ(this->client_.state(), ElmClient::State::IDLE);
    this->client_.request_poll();
    this->loop_();
  }
  void loop_(uint32_t advance_ms = 20) {
    this->now_ += advance_ms;
    this->client_.loop(this->now_);
  }
  bool saw_error_(const char *text) const {
    for (const auto &e : this->errors_) {
      if (e.find(text) != std::string::npos)
        return true;
    }
    return false;
  }

  ElmClient client_;
  uint32_t now_{1000};
  std::vector<std::string> sent_;
  std::vector<std::pair<std::string, std::vector<uint8_t>>> results_;
  std::vector<std::string> errors_;
  std::vector<uint32_t> cycle_ends_;
  std::vector<std::string> replies_;
  std::string disconnect_in_;
};

TEST_F(ElmClientTest, PollSendsQueriesThenEndsCycle) {
  ASSERT_TRUE(this->client_.add_query({"ecu", 0x79B, 0x7BB, "2101"}));
  this->connect_();
  size_t first = this->sent_.size() - 1;
  this->reply_ok_until_("2101");
  EXPECT_EQ(std::vector<std::string>(this->sent_.begin() + first, this->sent_.end()),
            std::vector<std::string>({"ATSH79B", "ATFCSH79B", "ATFCSD300000", "ATFCSM1", "ATCRA7BB", "2101"}));
  this->reply_("7BB03620102");
  ASSERT_EQ(this->results_.size(), 1u);
  EXPECT_EQ(this->results_[0].first, "ecu");
  EXPECT_EQ(this->results_[0].second, std::vector<uint8_t>({0x62, 0x01, 0x02}));
  EXPECT_TRUE(this->cycle_ends_.empty());  // reported from loop(), not inside on_rx()
  this->loop_();
  EXPECT_EQ(this->cycle_ends_, std::vector<uint32_t>({1}));

  // The next poll keeps the headers the adapter already holds.
  this->client_.request_poll();
  this->loop_();
  EXPECT_EQ(this->sent_.back(), "2101");
}

TEST_F(ElmClientTest, PollWithoutQueriesEndsAtOnce) {
  this->connect_();
  this->loop_();
  EXPECT_EQ(this->cycle_ends_, std::vector<uint32_t>({0}));
}

TEST_F(ElmClientTest, PositiveReplyIsCountedNegativeIsNot) {
  ASSERT_TRUE(this->client_.add_query({"a", 0x79B, 0x7BB, "2101"}));
  ASSERT_TRUE(this->client_.add_query({"b", 0x797, 0x79A, "2201"}));
  this->connect_();
  this->reply_ok_until_("2101");
  this->reply_("7BB037F2111");
  EXPECT_TRUE(this->saw_error_("a: negative response, service 0x21 code 0x11"));
  this->reply_ok_until_("2201");
  this->reply_("79A03620102");
  this->loop_();
  EXPECT_EQ(this->cycle_ends_, std::vector<uint32_t>({1}));
  ASSERT_EQ(this->results_.size(), 1u);
  EXPECT_EQ(this->results_[0].first, "b");
}

TEST_F(ElmClientTest, QueryAddedWhileIdleStillPolls) {
  ASSERT_TRUE(this->client_.add_query({"a", 0x79B, 0x7BB, "2101"}));
  this->connect_();
  this->reply_ok_until_("2101");
  this->reply_("NO DATA");
  this->loop_();
  ASSERT_TRUE(this->client_.add_query({"b", 0x797, 0x79A, "2201"}));
  this->client_.request_poll();
  this->loop_();
  this->reply_ok_until_("2101");
  this->reply_ok_until_("2201");
}

TEST_F(ElmClientTest, CanErrorSkipsRestOfThatEcu) {
  ASSERT_TRUE(this->client_.add_query({"a", 0x79B, 0x7BB, "2101"}));
  ASSERT_TRUE(this->client_.add_query({"b", 0x79B, 0x7BB, "2102"}));
  this->connect_();
  this->reply_ok_until_("2101");
  this->reply_("CAN ERROR");
  EXPECT_EQ(this->client_.state(), ElmClient::State::IDLE);
  EXPECT_EQ(this->sent_.back(), "2101");
  EXPECT_TRUE(this->saw_error_("Skipped 1 queries to 0x79B"));
  this->loop_();
  EXPECT_EQ(this->cycle_ends_, std::vector<uint32_t>({0}));
}

TEST_F(ElmClientTest, GateWithoutReplySkipsItsEcu) {
  ASSERT_TRUE(this->client_.add_query({"b", 0x79B, 0x7BB, "2102"}));
  ASSERT_TRUE(this->client_.add_query({"gate", 0x79B, 0x7BB, "1003", true}));
  ASSERT_TRUE(this->client_.add_query({"other", 0x797, 0x79A, "2201"}));
  this->connect_();
  this->reply_ok_until_("1003");
  this->reply_("NO DATA");
  this->reply_ok_until_("2201");
  EXPECT_TRUE(this->saw_error_("Skipped 1 queries to 0x79B"));
}

TEST_F(ElmClientTest, TooLongReplyIsReportedAndDropped) {
  ASSERT_TRUE(this->client_.add_query({"big", 0x79B, 0x7BB, "2101"}));
  this->connect_();
  this->reply_ok_until_("2101");
  this->reply_("7BB1300610102030405");
  EXPECT_TRUE(this->saw_error_("big: reply longer than 512 bytes"));
  EXPECT_TRUE(this->results_.empty());
}

TEST_F(ElmClientTest, OverlongLineIsDropped) {
  ASSERT_TRUE(this->client_.add_query({"a", 0x79B, 0x7BB, "2101"}));
  this->connect_();
  this->reply_ok_until_("2101");
  this->reply_(std::string(60, 'A') + "\r 7BB03620102 ");
  ASSERT_EQ(this->results_.size(), 1u);
  EXPECT_EQ(this->results_[0].second, std::vector<uint8_t>({0x62, 0x01, 0x02}));
}

TEST_F(ElmClientTest, TimeoutEndsTheCycle) {
  ASSERT_TRUE(this->client_.add_query({"a", 0x79B, 0x7BB, "2101"}));
  this->connect_();
  this->loop_(5001);
  EXPECT_TRUE(this->saw_error_("Timeout waiting for the prompt after 'ATSH79B'"));
  EXPECT_EQ(this->client_.state(), ElmClient::State::IDLE);
  this->loop_();
  EXPECT_EQ(this->cycle_ends_, std::vector<uint32_t>({0}));
}

TEST_F(ElmClientTest, FailedSetUpIsRetried) {
  this->client_.on_connected(this->now_);
  EXPECT_EQ(this->sent_.back(), "ATZ");
  this->loop_(5001);  // no answer
  EXPECT_EQ(this->client_.state(), ElmClient::State::DISCONNECTED);
  this->loop_(5001);
  EXPECT_EQ(this->sent_, std::vector<std::string>({"ATZ", "ATZ"}));
  this->reply_ok_until_("ATST64");
  this->reply_("OK");
  EXPECT_EQ(this->client_.state(), ElmClient::State::IDLE);
}

TEST_F(ElmClientTest, DisconnectFromInsideCallbacksIsSafe) {
  for (const char *where : {"result", "cycle_end"}) {
    SCOPED_TRACE(where);
    this->disconnect_in_ = where;
    this->cycle_ends_.clear();
    ElmClient fresh;
    this->client_ = std::move(fresh);
    this->SetUp();
    ASSERT_TRUE(this->client_.add_query({"a", 0x79B, 0x7BB, "2101"}));
    ASSERT_TRUE(this->client_.add_query({"b", 0x79B, 0x7BB, "2102"}));
    this->connect_();
    this->reply_ok_until_("2101");
    this->reply_("7BB03620102");
    if (std::string(where) == "cycle_end") {
      this->reply_("7BB03620102");
      this->loop_();
      EXPECT_EQ(this->cycle_ends_.size(), 1u);
    }
    size_t sent = this->sent_.size();
    this->reply_("OK");
    this->loop_();
    this->loop_(6000);
    EXPECT_EQ(this->client_.state(), ElmClient::State::DISCONNECTED);
    EXPECT_EQ(this->sent_.size(), sent);
    if (std::string(where) != "cycle_end")
      EXPECT_TRUE(this->cycle_ends_.empty());
  }
}

TEST_F(ElmClientTest, CommandRunsBeforeThePollAndHeadersAreSetAgain) {
  ASSERT_TRUE(this->client_.add_query({"ecu", 0x79B, 0x7BB, "2101"}));
  this->connect_();
  this->reply_ok_until_("2101");
  this->reply_("NO DATA");
  this->loop_();
  this->client_.request_poll();
  EXPECT_TRUE(this->command_("ATRV"));
  EXPECT_FALSE(this->command_("ATI"));  // one at a time
  this->loop_();
  EXPECT_EQ(this->sent_.back(), "ATRV");
  this->reply_("12.6V");
  EXPECT_EQ(this->replies_, std::vector<std::string>({"12.6V"}));
  this->loop_();
  EXPECT_EQ(this->sent_.back(), "ATSH79B");
}

TEST_F(ElmClientTest, CommandWhileDisconnectedIsRefused) {
  EXPECT_FALSE(this->command_("ATRV"));
  this->client_.on_connected(this->now_);
  EXPECT_FALSE(this->command_("AT THIS IS FAR TOO LONG TO SEND"));
  this->reply_ok_until_("ATST64");
  this->reply_("OK");
  this->loop_();
  EXPECT_EQ(this->sent_.back(), "ATST64");
  EXPECT_TRUE(this->replies_.empty());
}

TEST_F(ElmClientTest, PollRequestedBeforeDisconnectIsDropped) {
  ASSERT_TRUE(this->client_.add_query({"ecu", 0x79B, 0x7BB, "2101"}));
  this->connect_();
  this->reply_ok_until_("2101");
  this->reply_("NO DATA");
  this->loop_();
  EXPECT_TRUE(this->client_.request_poll());
  this->client_.on_disconnected();
  EXPECT_FALSE(this->client_.request_poll());
  this->client_.on_connected(this->now_);
  this->reply_ok_until_("ATST64");
  this->reply_("OK");
  size_t sent = this->sent_.size();
  this->loop_();
  this->loop_();
  EXPECT_EQ(this->sent_.size(), sent);
}

TEST_F(ElmClientTest, UnansweredCommandIsReportedOnce) {
  for (const char *how : {"timeout", "disconnect"}) {
    SCOPED_TRACE(how);
    this->replies_.clear();
    this->client_.on_connected(this->now_);
    this->reply_ok_until_("ATST64");
    this->reply_("OK");
    ASSERT_TRUE(this->command_("ATRV"));
    this->loop_();
    if (std::string(how) == "timeout") {
      this->loop_(5001);
    } else {
      this->client_.on_disconnected();
    }
    this->loop_();
    EXPECT_EQ(this->replies_, std::vector<std::string>({"<none>"}));
  }
}

TEST_F(ElmClientTest, DisconnectFromTheReplyCallbackIsSafe) {
  this->disconnect_in_ = "reply";
  this->client_.on_connected(this->now_);
  ASSERT_TRUE(this->command_("ATRV"));
  this->reply_ok_until_("ATST64");
  this->reply_("OK");
  this->loop_();
  this->reply_("12.6V");
  size_t sent = this->sent_.size();
  this->loop_(6000);
  EXPECT_EQ(this->client_.state(), ElmClient::State::DISCONNECTED);
  EXPECT_EQ(this->sent_.size(), sent);
}

TEST_F(ElmClientTest, RestartedAdapterIsSetUpAgain) {
  ASSERT_TRUE(this->client_.add_query({"ecu", 0x79B, 0x7BB, "2101"}));
  this->connect_();
  this->reply_ok_until_("2101");
  this->reply_("NO DATA");
  this->loop_();
  this->reply_("ELM327 v1.5");
  EXPECT_EQ(this->sent_.back(), "ATZ");
  this->reply_("ELM327 v1.5");  // the answer to ATZ is no restart
  EXPECT_EQ(this->sent_.back(), "ATE0");
  EXPECT_TRUE(this->client_.request_poll());
  this->reply_ok_until_("ATST64");
  this->reply_("OK");
  this->loop_();
  EXPECT_EQ(this->sent_.back(), "ATSH79B");  // the header is sent again
}

TEST_F(ElmClientTest, RestartDuringCommandReportsNoAnswer) {
  this->client_.on_connected(this->now_);
  this->reply_ok_until_("ATST64");
  this->reply_("OK");
  ASSERT_TRUE(this->command_("ATRV"));
  this->loop_();
  this->reply_("ELM327 v1.5");
  EXPECT_EQ(this->replies_, std::vector<std::string>({"<none>"}));
  EXPECT_EQ(this->sent_.back(), "ATZ");
}

TEST_F(ElmClientTest, BannerInAnswerToATIIsNoRestart) {
  this->client_.on_connected(this->now_);
  this->reply_ok_until_("ATST64");
  this->reply_("OK");
  ASSERT_TRUE(this->command_("ATI"));
  this->loop_();
  this->reply_("ELM327 v1.5");
  EXPECT_EQ(this->replies_, std::vector<std::string>({"ELM327 v1.5"}));
  EXPECT_EQ(this->sent_.back(), "ATI");
}

}  // namespace esphome::elm327::testing
