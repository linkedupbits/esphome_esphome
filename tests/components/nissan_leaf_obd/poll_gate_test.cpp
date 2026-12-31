#include <gtest/gtest.h>

#include "esphome/components/nissan_leaf_obd/poll_gate.h"

namespace esphome::nissan_leaf_obd::testing {

TEST(PollGateTest, PollsFromTheActiveVoltage) {
  PollGate gate;
  EXPECT_FALSE(gate.should_poll(NAN));
  EXPECT_FALSE(gate.should_poll(12.5f));
  EXPECT_TRUE(gate.should_poll(12.9f));
}

TEST(PollGateTest, CarInUseIsPolledWhateverTheVoltage) {
  PollGate gate;
  gate.car_active();
  EXPECT_TRUE(gate.should_poll(12.0f));
  EXPECT_TRUE(gate.should_poll(NAN));
  gate.link_lost();
  EXPECT_FALSE(gate.should_poll(12.0f));
}

TEST(PollGateTest, CarThatIsOffIsPolledAgainOnlyAfterTheVoltageRose) {
  PollGate gate;
  gate.car_inactive(13.0f, true);
  EXPECT_FALSE(gate.should_poll(13.0f));
  EXPECT_FALSE(gate.should_poll(13.1f));
  EXPECT_TRUE(gate.should_poll(13.2f));
  EXPECT_FALSE(gate.should_poll(12.8f));  // settles, so the bar follows down
  EXPECT_TRUE(gate.should_poll(13.0f));
}

TEST(PollGateTest, HighReadingWhenSwitchedOffDoesNotBlockLaterCharging) {
  PollGate gate;
  gate.car_inactive(14.4f, true);
  EXPECT_FALSE(gate.should_poll(13.2f));
  EXPECT_TRUE(gate.should_poll(14.4f));
}

TEST(PollGateTest, SilentCarGetsThreeTries) {
  PollGate gate;
  for (int i = 0; i < 2; i++) {
    gate.car_inactive(13.0f, false);
    EXPECT_TRUE(gate.should_poll(13.0f));
  }
  gate.car_inactive(13.0f, false);
  EXPECT_FALSE(gate.should_poll(13.0f));
}

}  // namespace esphome::nissan_leaf_obd::testing
