#include "nissan_leaf_obd.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/core/progmem.h"
#include "esphome/core/time.h"

#include <cinttypes>
#include <cstdlib>
#include <ctime>

namespace esphome::nissan_leaf_obd {

ESPHOME_LOG_TAG(TAG, "nissan_leaf_obd");

#ifdef USE_NISSAN_LEAF_OBD_PREFERENCES
static constexpr uint32_t RESTORE_VERSION = 1;
#endif
static constexpr uint32_t FORCED_POLL_TIMEOUT_MS = 120000;
// A weak link looks like a car that left and came back, so this is the most often it may poll the car.
static constexpr uint32_t RETURN_POLL_MIN_INTERVAL_MS = 3600000;
#ifdef USE_NISSAN_LEAF_OBD_BLE_CLIENT
static constexpr uint32_t SET_UP_TIMEOUT_MS = 60000;
#endif
// The clock has been set if it is past this (November 2023)
static constexpr time_t MIN_VALID_TIME = 1700000000;
// Outside this range the adapter does not measure its supply
static constexpr float MIN_SUPPLY_VOLTAGE = 5.0f;
static constexpr float MAX_SUPPLY_VOLTAGE = 20.0f;

// Control units, by the CAN id requests go to
static constexpr uint16_t BATTERY_CONTROLLER = 0x79B;
static constexpr uint16_t VEHICLE_CONTROL_MODULE = 0x797;
static constexpr uint16_t INSTRUMENT_CLUSTER = 0x743;

static constexpr uint8_t SID_READ_GROUP_REPLY = 0x61;
static constexpr uint8_t SID_READ_ID_REPLY = 0x62;

PROGMEM_STRING_TABLE(GearStrings, "Unknown", "Park", "Reverse", "Neutral", "Drive", "Eco", "Unknown", "B");
PROGMEM_STRING_TABLE(PlugStrings, "Not plugged", "Partial plugged", "Plugged", "Unknown");
PROGMEM_STRING_TABLE(ChargeModeStrings, "Not charging", "L1 charging", "L2 charging", "L3 charging", "Unknown");

// A big-endian number after the identifier: value * scale + offset
struct Value {
  float scale;
  float offset;
  uint16_t id;
  Field field;
  int8_t size;  // in bytes, negative for a signed number
};
static constexpr float QUARTER_PSI_IN_KPA = 1.7236894f;
static constexpr Value VALUES[] PROGMEM = {
    {0.08f, 0, 0x1103, Field::FIELD_BAT12_VOLTAGE, 1},
    {1 / 256.0f, 0, 0x1183, Field::FIELD_BAT12_CURRENT, -2},
    {1, 0, 0x1203, Field::FIELD_QUICK_CHARGES, 2},
    {1, 0, 0x1205, Field::FIELD_L1_L2_CHARGES, 2},
    {0.5f, -40, 0x115D, Field::FIELD_AMBIENT, 1},
    {50, 0, 0x1261, Field::FIELD_ESTIMATED_AC_POWER, 1},
    {250, 0, 0x1262, Field::FIELD_ESTIMATED_PTC_POWER, 1},
    {100, 0, 0x1152, Field::FIELD_AUX_POWER, 1},
    {250, 0, 0x1151, Field::FIELD_AC_POWER, 1},
    {1, 0, 0x1255, Field::FIELD_RPM, -2},
    {100, 0, 0x1236, Field::FIELD_OBC_POWER, -2},
    {40, 0, 0x1146, Field::FIELD_MOTOR_POWER, -2},
    {0.1f, 0, 0x121A, Field::FIELD_SPEED, -2},
    {1, 0, 0x1156, Field::FIELD_GEAR, 1},
    {1, 0, 0x1234, Field::FIELD_PLUG, 1},
    {1, 0, 0x114E, Field::FIELD_CHARGE_MODE, 1},
    {1, 0, 0x0E01, Field::FIELD_ODOMETER, 3},
    {QUARTER_PSI_IN_KPA, 0, 0x0E25, Field::FIELD_TYRE_FR, 1},
    {QUARTER_PSI_IN_KPA, 0, 0x0E26, Field::FIELD_TYRE_FL, 1},
    {QUARTER_PSI_IN_KPA, 0, 0x0E27, Field::FIELD_TYRE_RR, 1},
    {QUARTER_PSI_IN_KPA, 0, 0x0E28, Field::FIELD_TYRE_RL, 1},
};

static uint32_t read_be(std::span<const uint8_t> data, size_t at, size_t size) {
  uint32_t value = 0;
  for (size_t i = 0; i < size; i++)
    value = (value << 8) | data[at + i];
  return value;
}

// The answer to ATRV, such as "12.6V"; NAN for anything else
static float parse_voltage(const char *reply) {
  if (reply == nullptr)
    return NAN;
  char *end = nullptr;
  const float voltage = strtof(reply, &end);
  if (end == reply || *end != 'V' || voltage < MIN_SUPPLY_VOLTAGE || voltage > MAX_SUPPLY_VOLTAGE)
    return NAN;
  return voltage;
}

void NissanLeafObd::setup() {
  this->saved_.values.fill(NAN);
#ifdef USE_NISSAN_LEAF_OBD_PREFERENCES
  this->pref_ = global_preferences->make_preference<Saved>(fnv1_hash("nissan_leaf_obd") ^ RESTORE_VERSION, true);
  Saved saved;
  if (this->pref_.load(&saved)) {
    this->saved_ = saved;
    for (size_t i = 0; i < SAVED_COUNT; i++) {
      if (!std::isnan(saved.values[i]))
        this->publish_(static_cast<Field>(i), saved.values[i]);
    }
    this->publish_last_update_();
  }
#endif
  this->elm_->add_result_callback(bind_method<&NissanLeafObd::on_result_>(this));
  this->elm_->add_cycle_end_callback(bind_method<&NissanLeafObd::on_cycle_end_>(this));
  this->elm_->add_disconnect_callback(bind_method<&NissanLeafObd::on_disconnect_>(this));
}

void NissanLeafObd::loop() {
  const uint32_t now = App.get_loop_component_start_time();
  if (this->forced_ && now - this->forced_at_ > FORCED_POLL_TIMEOUT_MS) {
    ESP_LOGW(TAG, "Requested poll dropped, adapter not reached");
    this->forced_ = false;
  }
  if (this->parked_) {
    if (now - this->parked_at_ < this->parked_check_interval_)
      return;
    this->unpark_(now);
  }
  if (!this->reached_ && this->elm_->is_connected())
    this->on_reached_(now);
  if (!this->check_wanted_ || !this->reached_)
    return;
  if (this->elm_->is_ready()) {
    this->check_wanted_ =
        !this->elm_->send_command("ATRV", bind_method<&NissanLeafObd::on_voltage_>(this));  // sends the car nothing
    return;
  }
#ifdef USE_NISSAN_LEAF_OBD_BLE_CLIENT
  // Connecting again may help an adapter that hangs
  if (this->ble_client_ != nullptr && !this->polling_ && now - this->check_since_ > SET_UP_TIMEOUT_MS)
    this->park_(LOG_STR("the adapter does not finish its set-up"));
#endif
}

void NissanLeafObd::update() {
  if (!this->parked_)
    this->want_check_(App.get_loop_component_start_time());
}

void NissanLeafObd::want_check_(uint32_t now) {
  if (this->check_wanted_)
    return;
  this->check_wanted_ = true;
  this->check_since_ = now;
}

void NissanLeafObd::poll_now() {
  const uint32_t now = App.get_loop_component_start_time();
  this->forced_ = true;
  this->forced_at_ = now;
  if (this->parked_)
    this->unpark_(now);
  this->want_check_(now);
}

void NissanLeafObd::on_reached_(uint32_t now) {
  this->reached_ = true;
  if (this->return_after_ != 0 && this->was_reached_ && now - this->unreached_since_ >= this->return_after_ &&
      (!this->return_polled_ || now - this->returned_at_ >= RETURN_POLL_MIN_INTERVAL_MS)) {
    // Just driven, so probably still awake
    ESP_LOGD(TAG, "The car is back after %" PRIu32 " min", (now - this->unreached_since_) / 60000);
    this->return_polled_ = true;
    this->returned_at_ = now;
    this->forced_ = true;
    this->forced_at_ = now;
  }
  this->was_reached_ = true;
  this->check_wanted_ = true;
  this->check_since_ = now;
}

void NissanLeafObd::on_disconnect_() {
  this->reached_ = false;
  this->polling_ = false;
  this->unreached_since_ = App.get_loop_component_start_time();
  this->gate_.link_lost();
  this->end_session_();
}

void NissanLeafObd::on_voltage_(const char *reply) {
  if (!this->elm_->is_connected())
    return;  // checked again at the next connection
  this->voltage_ = parse_voltage(reply);
  if (std::isnan(this->voltage_)) {
    ESP_LOGW(TAG, "The adapter gave no supply voltage");
  } else {
    PUBLISH_STATE(this->adapter_voltage_sensor_, this->voltage_);
  }
  const bool poll = this->gate_.should_poll(this->voltage_) || this->forced_;
  this->forced_ = false;
  if (!poll) {
    this->park_(LOG_STR("the supply voltage does not show it on or charging"));
    return;
  }
  this->polled_power_ = this->polled_charge_ = NAN;
  this->polling_ = this->elm_->request_poll();
}

void NissanLeafObd::on_result_(const elm327::Query &query, std::span<const uint8_t> data) {
  const time_t now = ::time(nullptr);
  if (now > MIN_VALID_TIME)
    this->saved_.last_reply = static_cast<uint32_t>(now);
  if (!this->session_active_) {
    this->session_active_ = true;
    this->publish_last_update_();
  }
  if (data.size() < 2)
    return;
  if (query.request_id == BATTERY_CONTROLLER && data[0] == SID_READ_GROUP_REPLY) {
    this->decode_battery_(data);
  } else if ((query.request_id == VEHICLE_CONTROL_MODULE || query.request_id == INSTRUMENT_CLUSTER) &&
             data[0] == SID_READ_ID_REPLY && data.size() >= 4) {
    this->decode_value_(encode_uint16(data[1], data[2]), data);
  }
}

void NissanLeafObd::on_cycle_end_(uint32_t replies) {
  if (replies == 0)
    this->end_session_();
  const bool on = this->polled_power_ == 1.0f;
  const bool charging = this->polled_charge_ >= 1.0f && this->polled_charge_ <= 3.0f;
  const bool off = this->polled_power_ == 0.0f && this->polled_charge_ == 0.0f;
  this->polled_power_ = this->polled_charge_ = NAN;
  const bool own_poll = this->polling_;
  this->polling_ = false;
  if (on || charging) {
    this->gate_.car_active();
    if (this->parked_)
      this->unpark_(App.get_loop_component_start_time());
  } else if (own_poll) {
    this->gate_.car_inactive(this->voltage_, off);
    this->park_(off ? LOG_STR("it is off and not charging") : LOG_STR("it did not say whether it is on"));
  }
}

void NissanLeafObd::park_(const LogString *reason) {
  ESP_LOGD(TAG, "Car parked: %s; next voltage check in %" PRIu32 " s", LOG_STR_ARG(reason),
           this->parked_check_interval_ / 1000);
  this->parked_ = true;
  this->parked_at_ = App.get_loop_component_start_time();
  this->check_wanted_ = false;
  this->end_session_();
#ifdef USE_NISSAN_LEAF_OBD_BLE_CLIENT
  if (this->ble_client_ != nullptr)
    this->ble_client_->set_enabled(false);
#endif
}

void NissanLeafObd::unpark_(uint32_t now) {
  this->parked_ = false;
  this->unreached_since_ = now;  // the time disconnected on purpose does not count
  this->want_check_(now);
#ifdef USE_NISSAN_LEAF_OBD_BLE_CLIENT
  if (this->ble_client_ != nullptr)
    this->ble_client_->set_enabled(true);
#endif
}

// The car stopped answering. Saving only now keeps the flash writes to one for each drive or charge.
void NissanLeafObd::end_session_() {
  if (!this->session_active_)
    return;
  this->session_active_ = false;
  this->publish_last_update_();
#ifdef USE_NISSAN_LEAF_OBD_PREFERENCES
  this->pref_.save(&this->saved_);
#endif
}

// ISO 8601 in local time with the UTC offset, e.g. 2026-01-15T10:12:03+01:00, as the timestamp device class needs
void NissanLeafObd::publish_last_update_() {
  if (this->last_update_text_sensor_ == nullptr || this->saved_.last_reply == 0)
    return;
  ESPTime local = ESPTime::from_epoch_local(this->saved_.last_reply);
  if (!local.is_valid())
    return;
  ESPTime as_utc = local;
  as_utc.recalc_timestamp_utc();
  const int offset_min = static_cast<int>(as_utc.timestamp - static_cast<time_t>(this->saved_.last_reply)) / 60;
  char buf[32];
  const size_t len = local.strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%S");
  snprintf(buf + len, sizeof(buf) - len, "%c%02d:%02d", offset_min < 0 ? '-' : '+', std::abs(offset_min) / 60,
           std::abs(offset_min) % 60);
  this->last_update_text_sensor_->publish_state(buf);
}

void NissanLeafObd::set_(Field field, float value) {
  if (field == Field::FIELD_POWER_SWITCH)
    this->polled_power_ = value;
  if (field == Field::FIELD_CHARGE_MODE)
    this->polled_charge_ = value;
  if (field_index(field) < SAVED_COUNT)
    this->saved_.values[field_index(field)] = value;
  this->publish_(field, value);
}

void NissanLeafObd::publish_(Field field, float value) {
  const size_t i = field_index(field);
  if (i >= FIRST_SENSOR) {
    PUBLISH_STATE(this->sensors_[i - FIRST_SENSOR], value);
    return;
  }
  if (i >= FIRST_BINARY_SENSOR) {
    PUBLISH_STATE(this->binary_sensors_[i - FIRST_BINARY_SENSOR], value != 0.0f);
    return;
  }
  const auto code = static_cast<uint8_t>(value);
  ProgmemStr text = field == Field::FIELD_GEAR   ? GearStrings::get_progmem_str(code, 0)
                    : field == Field::FIELD_PLUG ? PlugStrings::get_progmem_str(code)
                                                 : ChargeModeStrings::get_progmem_str(code);
  PUBLISH_STATE(this->text_sensors_[i], text);
}

void NissanLeafObd::decode_battery_(std::span<const uint8_t> data) {
  switch (data[1]) {
    case 0x01:
      if (data.size() < 40)
        break;
      this->set_(Field::FIELD_HV_CURRENT_1, static_cast<int32_t>(read_be(data, 2, 4)) / 1024.0f);
      this->set_(Field::FIELD_HV_CURRENT_2, static_cast<int32_t>(read_be(data, 8, 4)) / 1024.0f);
      this->set_(Field::FIELD_HV_VOLTAGE, read_be(data, 20, 2) / 100.0f);
      this->set_(Field::FIELD_SOH, read_be(data, 30, 2) / 102.4f);
      this->set_(Field::FIELD_SOC, read_be(data, 33, 3) / 10000.0f);
      this->set_(Field::FIELD_CAPACITY, read_be(data, 37, 3) / 10000.0f);
      return;
    case 0x02:
      if (data.size() < 2 + MODULE_COUNT * CELLS_PER_MODULE * 2)
        break;
      this->decode_cells_(data.subspan(2));
      return;
    case 0x04:
      // Four sensors: a 2-byte raw reading (0xFFFF if not fitted), then signed degrees
      if (data.size() < 2 + 4 * 3)
        break;
      for (size_t i = 0; i < 4; i++) {
        if (read_be(data, 2 + i * 3, 2) != 0xFFFF) {
          this->set_(static_cast<Field>(field_index(Field::FIELD_PACK_TEMP_1) + i),
                     static_cast<int8_t>(data[4 + i * 3]));
        }
      }
      return;
    case 0x06: {
      // One bit for each cell whose balancing shunt is on
      if (data.size() < 2 + 12)
        break;
      int balancing = 0;
      for (uint8_t bits : data.subspan(2, 12))
        balancing += __builtin_popcount(bits);
      this->set_(Field::FIELD_BALANCING, balancing);
      return;
    }
    default:
      return;
  }
  ESP_LOGW(TAG, "Battery reply 0x%02X too short (%zu bytes)", data[1], data.size());
}

// 96 cells of 2 bytes in mV, module by module
void NissanLeafObd::decode_cells_(std::span<const uint8_t> data) {
  static constexpr size_t CELL_COUNT = MODULE_COUNT * CELLS_PER_MODULE;
  std::array<uint32_t, MODULE_COUNT> module_sums{};
  uint32_t sum = 0;
  uint32_t min = UINT32_MAX;
  uint32_t max = 0;
  size_t min_cell = 0;
  size_t max_cell = 0;
  for (size_t i = 0; i < CELL_COUNT; i++) {
    const uint32_t mv = read_be(data, i * 2, 2);
    if (mv == 0 || mv == 0xFFFF) {
      ESP_LOGW(TAG, "Cell %zu has no reading", i + 1);
      return;
    }
    sum += mv;
    module_sums[i / CELLS_PER_MODULE] += mv;
    if (mv < min) {
      min = mv;
      min_cell = i + 1;
    }
    if (mv > max) {
      max = mv;
      max_cell = i + 1;
    }
  }
  this->set_(Field::FIELD_CELL_MIN, min / 1000.0f);
  this->set_(Field::FIELD_CELL_MAX, max / 1000.0f);
  this->set_(Field::FIELD_CELL_AVERAGE, sum / (1000.0f * CELL_COUNT));
  this->set_(Field::FIELD_CELL_SPREAD, max - min);
  this->set_(Field::FIELD_CELL_MIN_NUMBER, min_cell);
  this->set_(Field::FIELD_CELL_MAX_NUMBER, max_cell);
  for (size_t i = 0; i < MODULE_COUNT; i++)
    PUBLISH_STATE(this->module_sensors_[i], module_sums[i] / (1000.0f * CELLS_PER_MODULE));
}

void NissanLeafObd::decode_value_(uint16_t id, std::span<const uint8_t> data) {
  const uint8_t first = data[3];
  switch (id) {
    case 0x1304:
      this->set_(Field::FIELD_POWER_SWITCH, (first & 0x80) != 0);
      return;
    case 0x1106:
      this->set_(Field::FIELD_AC_ON, first == 0x01);
      return;
    case 0x131A:
      this->set_(Field::FIELD_E_PEDAL, first == 0x04);
      return;
    default:
      break;
  }
  for (const Value &entry : VALUES) {
    const auto &value = progmem_load(&entry);
    if (value.id != id)
      continue;
    const size_t size = std::abs(value.size);
    if (data.size() < 3 + size)
      return;
    // The tyre sensors sleep while the car is parked and then read 0
    if (value.field >= Field::FIELD_TYRE_FR && value.field <= Field::FIELD_TYRE_RL && first == 0)
      return;
    const uint32_t raw = read_be(data, 3, size);
    const float number = value.size == -2 ? static_cast<int16_t>(raw) : static_cast<float>(raw);
    this->set_(value.field, number * value.scale + value.offset);
    return;
  }
}

void NissanLeafObd::dump_config() {
  ESP_LOGCONFIG(TAG,
                "Nissan Leaf OBD:\n"
                "  Polled from: %.1f V\n"
                "  Parked check interval: %" PRIu32 " s\n"
                "  Polled on return after: %" PRIu32 " s",
                this->gate_.active_voltage(), this->parked_check_interval_ / 1000, this->return_after_ / 1000);
  LOG_UPDATE_INTERVAL(this);
}

}  // namespace esphome::nissan_leaf_obd
