#include <gtest/gtest.h>

#include <cmath>
#include <vector>

#include "esphome/components/nissan_leaf_obd/nissan_leaf_obd.h"

namespace esphome::nissan_leaf_obd::testing {

TEST(DecodeLbcTemps, ReadsFourSensorsWithOneNotFitted) {
  // Sample from the comment above decode_lbc_temps(): 02 27 10 | 02 24 11 | FF FF FF | 02 2B 10.
  const std::vector<uint8_t> d = {0x61, 0x04, 0x02, 0x27, 0x10, 0x02, 0x24, 0x11, 0xFF, 0xFF, 0xFF, 0x02, 0x2B, 0x10};
  LbcTemps r = decode_lbc_temps(d);
  EXPECT_FLOAT_EQ(r.celsius[0], 16.0f);
  EXPECT_FLOAT_EQ(r.celsius[1], 17.0f);
  EXPECT_TRUE(std::isnan(r.celsius[2]));  // FFFFFF = not fitted
  EXPECT_FLOAT_EQ(r.celsius[3], 16.0f);
}

TEST(DecodeLbcTemps, StopsAtATruncatedGroupButKeepsEarlierOnes) {
  // Only the first group is complete; the reply was cut short.
  const std::vector<uint8_t> d = {0x61, 0x04, 0x02, 0x27, 0x10, 0x02, 0x24};
  LbcTemps r = decode_lbc_temps(d);
  EXPECT_FLOAT_EQ(r.celsius[0], 16.0f);
  EXPECT_TRUE(std::isnan(r.celsius[1]));
  EXPECT_TRUE(std::isnan(r.celsius[2]));
  EXPECT_TRUE(std::isnan(r.celsius[3]));
}

TEST(DecodeLbcShuntCount, CountsSetBitsAcrossAllTwelveBytes) {
  std::vector<uint8_t> d(14, 0);
  d[2] = 0xFF;   // 8 bits for cells 1-8
  d[3] = 0x0F;   // 4 bits for cells 9-16
  d[13] = 0x01;  // 1 bit for the last group
  EXPECT_FLOAT_EQ(decode_lbc_shunt_count(d), 13.0f);
}

TEST(DecodeLbcShuntCount, TooShortYieldsNan) {
  std::vector<uint8_t> d(13, 0);
  EXPECT_TRUE(std::isnan(decode_lbc_shunt_count(d)));
}

}  // namespace esphome::nissan_leaf_obd::testing
