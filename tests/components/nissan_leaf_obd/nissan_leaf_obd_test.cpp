#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <string>
#include <vector>

#include "esphome/components/nissan_leaf_obd/nissan_leaf_obd.h"
#include "esphome/components/uart/uart_virtual.h"
#include "esphome/core/application.h"

namespace esphome::nissan_leaf_obd::testing {

static constexpr uint32_t MINUTE = 60000;

// An adapter in a car: answers every command at once
class FakeCar final : public uart::VirtualUARTComponent<1024> {
 public:
  void write_array(const uint8_t *data, size_t len) override {
    const std::string command(reinterpret_cast<const char *>(data), len - 1);
    this->sent.push_back(command);
    if (!this->answers)
      return;
    std::string reply = "OK";
    if (command == "ATRV") {
      reply = this->voltage;
    } else if (!command.starts_with("AT")) {
      auto it = this->replies.find(command);
      reply = it == this->replies.end() ? "NO DATA" : it->second;
    }
    reply += "\r\r>";
    this->inject_rx(reinterpret_cast<const uint8_t *>(reply.data()), reply.size());
  }
  uart::UARTFlushResult flush() override { return uart::UARTFlushResult::UART_FLUSH_RESULT_SUCCESS; }
  bool is_connected() override { return this->connected; }

  void set_state(bool on, char charge_mode) {
    this->replies["10C0"] = "79A0250C0";
    this->replies["221304"] = on ? "79A0462130480" : "79A0462130400";
    this->replies["22114E"] = std::string("79A0462114E0") + charge_mode;
  }
  // Requests that reach the car itself
  size_t car_requests() const {
    return std::count_if(this->sent.begin(), this->sent.end(),
                         [](const std::string &command) { return !command.starts_with("AT"); });
  }

  std::map<std::string, std::string> replies;
  std::vector<std::string> sent;
  std::string voltage{"12.5V"};
  bool connected{true};
  bool answers{true};
};

class NissanLeafObdTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->elm_.set_uart_parent(&this->car_);
    this->leaf_.add_query("session", 0x797, 0x79A, "10C0", true);
    this->leaf_.add_query("power", 0x797, 0x79A, "221304", false);
    this->leaf_.add_query("charge", 0x797, 0x79A, "22114E", false);
    this->leaf_.set_active_voltage(12.9f);
    this->leaf_.set_parked_check_interval(10 * MINUTE);
    this->leaf_.set_return_after(15 * MINUTE);
    this->leaf_.set_adapter_voltage_sensor(&this->adapter_voltage_);
    this->elm_.setup();
    this->leaf_.setup();
  }
  void loop_(uint32_t advance_ms) {
    LoopBlockingGuard clock{nullptr, nullptr, App.get_loop_component_start_time() + advance_ms};
    this->elm_.loop();
    this->leaf_.loop();
  }
  // Enough passes to finish whatever was started
  void run_() {
    for (int i = 0; i < 100; i++)
      this->loop_(20);
  }
  void wait_(uint32_t ms) {
    for (uint32_t waited = 0; waited < ms; waited += MINUTE)
      this->loop_(MINUTE);
    this->run_();
  }
  void update_() {
    this->leaf_.update();
    this->run_();
  }
  // Whether the car was sent anything while `action` ran
  template<typename F> bool polls_(F &&action) {
    const size_t before = this->car_.car_requests();
    action();
    return this->car_.car_requests() > before;
  }

  FakeCar car_;
  elm327::Elm327 elm_{8};
  NissanLeafObd leaf_{&this->elm_};
  sensor::Sensor adapter_voltage_;
};

TEST_F(NissanLeafObdTest, ParkedCarIsSentNothing) {
  this->car_.set_state(false, '0');
  this->run_();
  EXPECT_TRUE(this->leaf_.is_parked());
  EXPECT_FLOAT_EQ(this->adapter_voltage_.state, 12.5f);
  for (int i = 0; i < 6; i++) {
    this->update_();
    this->wait_(10 * MINUTE);
  }
  EXPECT_EQ(this->car_.car_requests(), 0);
  // Set-up aside, one voltage reading at first and one for each parked check
  EXPECT_EQ(std::count(this->car_.sent.begin(), this->car_.sent.end(), "ATRV"), 7);
}

TEST_F(NissanLeafObdTest, CarInUseIsPolledUntilItIsOff) {
  this->car_.set_state(true, '0');
  this->car_.voltage = "14.1V";
  EXPECT_TRUE(this->polls_([this]() { this->run_(); }));
  this->car_.voltage = "12.6V";
  EXPECT_TRUE(this->polls_([this]() { this->update_(); }));
  this->car_.set_state(false, '2');
  EXPECT_TRUE(this->polls_([this]() { this->update_(); }));
  EXPECT_FALSE(this->leaf_.is_parked());
  this->car_.set_state(false, '0');
  EXPECT_TRUE(this->polls_([this]() { this->update_(); }));
  EXPECT_TRUE(this->leaf_.is_parked());
  EXPECT_FALSE(this->polls_([this]() { this->wait_(10 * MINUTE); }));
}

TEST_F(NissanLeafObdTest, CarThatIsOffAtAHighVoltageIsPolledOnce) {
  this->car_.set_state(false, '0');
  this->car_.voltage = "13.0V";
  EXPECT_TRUE(this->polls_([this]() { this->run_(); }));
  for (int i = 0; i < 6; i++)
    EXPECT_FALSE(this->polls_([this]() { this->wait_(10 * MINUTE); }));
  this->car_.voltage = "14.2V";
  EXPECT_TRUE(this->polls_([this]() { this->wait_(10 * MINUTE); }));
}

TEST_F(NissanLeafObdTest, SleepingCarIsPolledThreeTimes) {
  this->car_.voltage = "13.0V";
  EXPECT_TRUE(this->polls_([this]() { this->run_(); }));
  EXPECT_TRUE(this->leaf_.is_parked());
  EXPECT_TRUE(this->polls_([this]() { this->wait_(10 * MINUTE); }));
  EXPECT_TRUE(this->polls_([this]() { this->wait_(10 * MINUTE); }));
  EXPECT_FALSE(this->polls_([this]() { this->wait_(10 * MINUTE); }));
}

TEST_F(NissanLeafObdTest, UnusableVoltageIsNotPolled) {
  this->car_.set_state(true, '0');
  for (const char *voltage : {"?", "0.0V", "", "39.9V"}) {
    SCOPED_TRACE(voltage);
    this->car_.voltage = voltage;
    EXPECT_FALSE(this->polls_([this]() { this->wait_(10 * MINUTE); }));
  }
}

TEST_F(NissanLeafObdTest, RequestedPollWakesAParkedCarOnce) {
  this->car_.set_state(false, '0');
  this->run_();
  ASSERT_TRUE(this->leaf_.is_parked());
  EXPECT_TRUE(this->polls_([this]() {
    this->leaf_.poll_now();
    this->run_();
  }));
  EXPECT_TRUE(this->leaf_.is_parked());
  EXPECT_FALSE(this->polls_([this]() { this->wait_(10 * MINUTE); }));
}

TEST_F(NissanLeafObdTest, RequestedPollIsDroppedOutOfReach) {
  this->car_.set_state(false, '0');
  this->car_.connected = false;
  this->run_();
  this->leaf_.poll_now();
  this->wait_(3 * MINUTE);
  this->car_.connected = true;
  EXPECT_FALSE(this->polls_([this]() { this->run_(); }));
}

TEST_F(NissanLeafObdTest, CarThatCameBackIsPolledOnce) {
  this->car_.set_state(false, '0');
  EXPECT_FALSE(this->polls_([this]() { this->run_(); }));  // the first contact is no return
  auto leave_for = [this](uint32_t ms) {
    this->wait_(10 * MINUTE);  // a check while the adapter is still there
    this->car_.connected = false;
    this->run_();
    this->wait_(ms);
    this->car_.connected = true;
    this->run_();
  };
  EXPECT_FALSE(this->polls_([&]() { leave_for(5 * MINUTE); }));
  EXPECT_TRUE(this->polls_([&]() { leave_for(40 * MINUTE); }));
  EXPECT_FALSE(this->polls_([&]() { leave_for(30 * MINUTE); }));  // at most once an hour
}

TEST_F(NissanLeafObdTest, LinkLostWhileInUseChecksTheVoltageAgain) {
  this->car_.set_state(true, '0');
  this->car_.voltage = "14.1V";
  this->run_();
  this->car_.connected = false;
  this->run_();
  this->car_.voltage = "12.4V";
  this->car_.connected = true;
  EXPECT_FALSE(this->polls_([this]() { this->run_(); }));
  EXPECT_TRUE(this->leaf_.is_parked());
}

class NissanLeafObdDecodeTest : public NissanLeafObdTest {
 protected:
  void SetUp() override {
    NissanLeafObdTest::SetUp();
    this->car_.set_state(true, '0');
    this->car_.voltage = "14.1V";
  }
  // The reply to a request, split into frames as the adapter prints them
  void answer_(const char *service, const char *id, const std::vector<uint8_t> &data) {
    std::string out;
    char buf[8];
    auto add = [&](size_t from, size_t count) {
      for (size_t i = from; i < std::min(from + count, data.size()); i++) {
        snprintf(buf, sizeof(buf), "%02X", data[i]);
        out += buf;
      }
    };
    if (data.size() <= 7) {
      snprintf(buf, sizeof(buf), "%02X", static_cast<unsigned>(data.size()));
      out = std::string(id) + buf;
      add(0, 7);
    } else {
      snprintf(buf, sizeof(buf), "1%03X", static_cast<unsigned>(data.size()));
      out = std::string(id) + buf;
      add(0, 6);
      for (size_t at = 6, seq = 1; at < data.size(); at += 7, seq++) {
        snprintf(buf, sizeof(buf), "2%X", static_cast<unsigned>(seq & 0x0F));
        out += std::string("\r") + id + buf;
        add(at, 7);
      }
    }
    this->car_.replies[service] = out;
  }
  sensor::Sensor *sensor_(Field field) {
    auto &s = this->sensors_[field];
    this->leaf_.set_sensor(field, &s);
    return &s;
  }
  std::map<Field, sensor::Sensor> sensors_;
};

TEST_F(NissanLeafObdDecodeTest, Battery) {
  std::vector<uint8_t> data(41, 0);
  data[0] = 0x61;
  data[1] = 0x01;
  const std::vector<std::pair<size_t, std::vector<uint8_t>>> parts = {
      {2, {0xFF, 0xFF, 0xFC, 0x00}},  // -1 A
      {20, {0x8C, 0xA0}},             // 360 V
      {30, {0x24, 0x00}},             // 90 %
      {33, {0x0B, 0x71, 0xB0}},       // 75 %
      {37, {0x0F, 0x42, 0x40}},       // 100 Ah
  };
  for (const auto &[at, bytes] : parts)
    std::copy(bytes.begin(), bytes.end(), data.begin() + at);
  this->leaf_.add_query("battery", 0x79B, 0x7BB, "2101", false);
  this->answer_("2101", "7BB", data);
  auto *current = this->sensor_(Field::FIELD_HV_CURRENT_1);
  auto *voltage = this->sensor_(Field::FIELD_HV_VOLTAGE);
  auto *health = this->sensor_(Field::FIELD_SOH);
  auto *charge = this->sensor_(Field::FIELD_SOC);
  auto *capacity = this->sensor_(Field::FIELD_CAPACITY);
  this->run_();
  EXPECT_FLOAT_EQ(current->state, -1.0f);
  EXPECT_FLOAT_EQ(voltage->state, 360.0f);
  EXPECT_FLOAT_EQ(health->state, 90.0f);
  EXPECT_FLOAT_EQ(charge->state, 75.0f);
  EXPECT_FLOAT_EQ(capacity->state, 100.0f);
}

TEST_F(NissanLeafObdDecodeTest, Cells) {
  std::vector<uint8_t> data = {0x61, 0x02};
  for (int i = 0; i < 96; i++) {
    const uint16_t mv = i == 4 ? 3900 : i == 95 ? 4100 : 4000;
    data.push_back(mv >> 8);
    data.push_back(mv & 0xFF);
  }
  this->leaf_.add_query("cells", 0x79B, 0x7BB, "2102", false);
  this->answer_("2102", "7BB", data);
  sensor::Sensor modules[3];
  this->leaf_.set_module_voltage_sensor(0, &modules[0]);
  this->leaf_.set_module_voltage_sensor(1, &modules[1]);
  this->leaf_.set_module_voltage_sensor(23, &modules[2]);
  auto *spread = this->sensor_(Field::FIELD_CELL_SPREAD);
  auto *average = this->sensor_(Field::FIELD_CELL_AVERAGE);
  auto *lowest = this->sensor_(Field::FIELD_CELL_MIN_NUMBER);
  auto *highest = this->sensor_(Field::FIELD_CELL_MAX_NUMBER);
  this->run_();
  EXPECT_FLOAT_EQ(spread->state, 200.0f);
  EXPECT_FLOAT_EQ(average->state, 4.0f);
  EXPECT_FLOAT_EQ(lowest->state, 5.0f);
  EXPECT_FLOAT_EQ(highest->state, 96.0f);
  EXPECT_FLOAT_EQ(modules[0].state, 4.0f);
  EXPECT_FLOAT_EQ(modules[1].state, 3.975f);
  EXPECT_FLOAT_EQ(modules[2].state, 4.025f);
}

TEST_F(NissanLeafObdDecodeTest, TemperaturesAndBalancing) {
  // A reply of a 40 kWh ZE1, which has no third sensor
  this->leaf_.add_query("temperatures", 0x79B, 0x7BB, "2104", false);
  this->answer_("2104", "7BB", {0x61, 0x04, 0x02, 0x27, 0x10, 0x02, 0x24, 0x11, 0xFF, 0xFF, 0xFF, 0x02, 0x2B, 0xF6});
  this->leaf_.add_query("shunts", 0x79B, 0x7BB, "2106", false);
  this->answer_("2106", "7BB", {0x61, 0x06, 0xFF, 0x0F, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x01});
  auto *first = this->sensor_(Field::FIELD_PACK_TEMP_1);
  auto *third = this->sensor_(Field::FIELD_PACK_TEMP_3);
  auto *fourth = this->sensor_(Field::FIELD_PACK_TEMP_4);
  auto *balancing = this->sensor_(Field::FIELD_BALANCING);
  this->run_();
  EXPECT_FLOAT_EQ(first->state, 16.0f);
  EXPECT_FALSE(third->has_state());
  EXPECT_FLOAT_EQ(fourth->state, -10.0f);
  EXPECT_FLOAT_EQ(balancing->state, 13.0f);
}

TEST_F(NissanLeafObdDecodeTest, ValuesAndStates) {
  struct Case {
    const char *service;
    Field field;
    bool meter;
    std::vector<uint8_t> value;
    float expected;
  };
  const Case cases[] = {
      {"221103", Field::FIELD_BAT12_VOLTAGE, false, {0xA0}, 12.8f},
      {"22115D", Field::FIELD_AMBIENT, false, {0x6E}, 15.0f},
      {"221255", Field::FIELD_RPM, false, {0xFF, 0x9C}, -100.0f},
      {"220E01", Field::FIELD_ODOMETER, true, {0x01, 0x86, 0xA0}, 100000.0f},
      {"220E25", Field::FIELD_TYRE_FR, true, {0x91}, 249.93532f},
  };
  for (const auto &c : cases) {
    SCOPED_TRACE(c.service);
    this->leaf_.add_query(c.service, c.meter ? 0x743 : 0x797, c.meter ? 0x763 : 0x79A, c.service, false);
    std::vector<uint8_t> data = {
        0x62, static_cast<uint8_t>(parse_hex_char(c.service[2]) << 4 | parse_hex_char(c.service[3])),
        static_cast<uint8_t>(parse_hex_char(c.service[4]) << 4 | parse_hex_char(c.service[5]))};
    data.insert(data.end(), c.value.begin(), c.value.end());
    this->answer_(c.service, c.meter ? "763" : "79A", data);
    this->sensor_(c.field);
  }
  binary_sensor::BinarySensor power;
  text_sensor::TextSensor charge_mode;
  this->leaf_.set_binary_sensor(Field::FIELD_POWER_SWITCH, &power);
  this->leaf_.set_text_sensor(Field::FIELD_CHARGE_MODE, &charge_mode);
  this->car_.set_state(true, '2');
  this->run_();
  for (const auto &c : cases) {
    SCOPED_TRACE(c.service);
    EXPECT_NEAR(this->sensors_[c.field].state, c.expected, 0.01f);
  }
  EXPECT_TRUE(power.state);
  EXPECT_EQ(charge_mode.state, "L2 charging");
  // A sleeping tyre sensor reads 0, which is no pressure
  this->answer_("220E25", "763", {0x62, 0x0E, 0x25, 0x00});
  this->update_();
  EXPECT_NEAR(this->sensors_[Field::FIELD_TYRE_FR].state, 249.93532f, 0.01f);
}

}  // namespace esphome::nissan_leaf_obd::testing
