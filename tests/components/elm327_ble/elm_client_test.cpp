#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "esphome/components/elm327_ble/elm_client.h"

namespace esphome::elm327_ble::testing {

TEST(ParseFrameLine, SingleFrame) {
  uint16_t id;
  std::vector<uint8_t> bytes;
  ASSERT_TRUE(parse_frame_line("7BB037F2111", id, bytes));
  EXPECT_EQ(id, 0x7BB);
  EXPECT_EQ(bytes, std::vector<uint8_t>({0x03, 0x7F, 0x21, 0x11}));
}

TEST(ParseFrameLine, TolerantOfSpaces) {
  uint16_t id;
  std::vector<uint8_t> bytes;
  ASSERT_TRUE(parse_frame_line("7BB 03 7F 21 11", id, bytes));
  EXPECT_EQ(id, 0x7BB);
  EXPECT_EQ(bytes, std::vector<uint8_t>({0x03, 0x7F, 0x21, 0x11}));
}

TEST(ParseFrameLine, RejectsNonFrameText) {
  uint16_t id;
  std::vector<uint8_t> bytes;
  EXPECT_FALSE(parse_frame_line("NO DATA", id, bytes));
  EXPECT_FALSE(parse_frame_line("OK", id, bytes));
  EXPECT_FALSE(parse_frame_line("", id, bytes));
  EXPECT_FALSE(parse_frame_line("7BB0", id, bytes));  // odd-length data
}

TEST(IsoTpAssemblerTest, SingleFrame) {
  IsoTpAssembler asm_;
  IsoTpMessage out;
  // PCI 0x03 = single frame, 3 data bytes.
  EXPECT_TRUE(asm_.feed(0x7BB, {0x03, 0x62, 0x01, 0x02}, out));
  EXPECT_EQ(out.id, 0x7BB);
  EXPECT_EQ(out.data, std::vector<uint8_t>({0x62, 0x01, 0x02}));
}

TEST(IsoTpAssemblerTest, MultiFrame) {
  IsoTpAssembler asm_;
  IsoTpMessage out;
  // First frame: PCI 0x10, length 0x0A (10 bytes total), 6 bytes here.
  EXPECT_FALSE(asm_.feed(0x7BB, {0x10, 0x0A, 0x61, 0x01, 0x02, 0x03, 0x04, 0x05}, out));
  // Consecutive frame: PCI 0x21, remaining 4 bytes.
  EXPECT_TRUE(asm_.feed(0x7BB, {0x21, 0x06, 0x07, 0x08, 0x09}, out));
  EXPECT_EQ(out.id, 0x7BB);
  EXPECT_EQ(out.data, std::vector<uint8_t>({0x61, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09}));
}

TEST(IsoTpAssemblerTest, WrongEcuBreaksSequence) {
  IsoTpAssembler asm_;
  IsoTpMessage out;
  EXPECT_FALSE(asm_.feed(0x7BB, {0x10, 0x0A, 0x61, 0x01, 0x02, 0x03, 0x04, 0x05}, out));
  // A consecutive frame from a different id is ignored rather than corrupting the assembly.
  EXPECT_FALSE(asm_.feed(0x743, {0x21, 0x99}, out));
  EXPECT_TRUE(asm_.feed(0x7BB, {0x21, 0x06, 0x07, 0x08, 0x09}, out));
}

TEST(AddQueryTest, GroupsByEcuAndPutsGateFirst) {
  ElmClient client;
  EXPECT_TRUE(client.add_query({"b", 0x79B, 0x7BB, "2102"}));
  EXPECT_TRUE(client.add_query({"other", 0x797, 0x79A, "2103"}));
  Query gate{"gate", 0x79B, 0x7BB, "2101"};
  gate.gate = true;
  EXPECT_TRUE(client.add_query(gate));

  std::vector<std::string> order;
  for (const auto &q : client.queries())
    order.push_back(q.name);
  // The two 0x79B queries stay adjacent, with the gate query moved to the front of that group.
  EXPECT_EQ(order, std::vector<std::string>({"gate", "b", "other"}));
}

TEST(AddQueryTest, IgnoresDuplicateRequestAndService) {
  ElmClient client;
  EXPECT_TRUE(client.add_query({"a", 0x79B, 0x7BB, "2101"}));
  EXPECT_FALSE(client.add_query({"a_again", 0x79B, 0x7BB, "2101"}));
  EXPECT_EQ(client.queries().size(), 1u);
}

// Drives a full ELM327 session: init handshake, then one poll cycle with a positive reply.
class ElmClientCycleTest : public ::testing::Test {
 protected:
  void SetUp() override {
    client_.set_send([this](const std::string &s) {
      sent_.push_back(s);
      return true;
    });
    client_.set_on_result(
        [this](const Query &q, const std::vector<uint8_t> &data) { results_.emplace_back(q.name, data); });
    client_.set_on_error([this](const std::string &e) { errors_.push_back(e); });
  }

  // Feeds one line followed by the '>' prompt, as the real adapter would.
  void feed_line_(const std::string &line) {
    std::string with_prompt = line + "\r>";
    client_.on_rx(reinterpret_cast<const uint8_t *>(with_prompt.data()), with_prompt.size(), now_);
  }

  void finish_init_() {
    client_.on_connected(now_);
    for (size_t i = 0; i < sent_.size(); i++)
      feed_line_("OK");
  }

  ElmClient client_;
  uint32_t now_{1000};
  std::vector<std::string> sent_;
  std::vector<std::pair<std::string, std::vector<uint8_t>>> results_;
  std::vector<std::string> errors_;
};

TEST_F(ElmClientCycleTest, PositiveReplyReachesResultCallback) {
  ASSERT_TRUE(client_.add_query({"lbc", 0x79B, 0x7BB, "2101"}));
  finish_init_();
  ASSERT_EQ(client_.state(), ElmClient::State::IDLE);

  sent_.clear();
  client_.start_cycle(now_);
  ASSERT_EQ(sent_.size(), 1u);
  EXPECT_EQ(sent_[0], "ATSH79B\r");

  // Each 'OK' advances the setup commands (ATSH, ATFCSH, ATFCSD300000, ATFCSM1, ATCRA) until the
  // service query itself is sent.
  while (sent_.back() != "2101\r")
    feed_line_("OK");
  ASSERT_EQ(sent_.size(), 6u);

  feed_line_("7BB03620102");  // single frame (PCI 0x03), reply to the service query
  ASSERT_EQ(results_.size(), 1u);
  EXPECT_EQ(results_[0].first, "lbc");
  EXPECT_EQ(results_[0].second, std::vector<uint8_t>({0x62, 0x01, 0x02}));
  EXPECT_EQ(client_.state(), ElmClient::State::IDLE);
}

// A query registered after the BLE link is already up needs queue_ to grow to fit it; it must
// not be silently dropped.
TEST_F(ElmClientCycleTest, QueryAddedAfterConnectStillPolls) {
  ASSERT_TRUE(client_.add_query({"a", 0x79B, 0x7BB, "2101"}));
  finish_init_();
  ASSERT_EQ(client_.state(), ElmClient::State::IDLE);

  ASSERT_TRUE(client_.add_query({"b", 0x797, 0x79A, "2201"}));

  sent_.clear();
  client_.start_cycle(now_);
  while (sent_.size() < 12)
    feed_line_("OK");
  EXPECT_EQ(sent_[5], "2101\r");
  EXPECT_EQ(sent_[11], "2201\r");

  for (const auto &e : errors_)
    EXPECT_EQ(e.find("dropped"), std::string::npos) << e;
}

TEST_F(ElmClientCycleTest, CanErrorSkipsRestOfThatEcu) {
  ASSERT_TRUE(client_.add_query({"a", 0x79B, 0x7BB, "2101"}));
  ASSERT_TRUE(client_.add_query({"b", 0x79B, 0x7BB, "2102"}));
  finish_init_();
  sent_.clear();

  client_.start_cycle(now_);
  while (sent_.back() != "2101\r")
    feed_line_("OK");       // headers, up to the first query
  feed_line_("CAN ERROR");  // reply to the first query ("a")

  // The queued "2102" command for the same ECU is dropped; the cycle ends without sending it.
  EXPECT_EQ(client_.state(), ElmClient::State::IDLE);
  EXPECT_TRUE(results_.empty());
  bool saw_skip_notice = false;
  for (const auto &e : errors_)
    saw_skip_notice |= e.find("skipped") != std::string::npos;
  EXPECT_TRUE(saw_skip_notice);
}

}  // namespace esphome::elm327_ble::testing
