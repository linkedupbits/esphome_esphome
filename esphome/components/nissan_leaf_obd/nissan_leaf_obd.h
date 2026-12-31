#pragma once

#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/elm327/elm327.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/text_sensor/text_sensor.h"
#include "esphome/core/component.h"
#include "esphome/core/defines.h"
#include "esphome/core/preferences.h"
#ifdef USE_NISSAN_LEAF_OBD_BLE_CLIENT
#include "esphome/components/ble_client/ble_client.h"
#endif

#include <array>
#include <cmath>
#include <span>

#include "poll_gate.h"

namespace esphome::nissan_leaf_obd {

// Every decoded value; FIELDS in __init__.py names them for the configuration. Those before FIELD_FIRST_MOMENTARY are
// saved to flash: change RESTORE_VERSION when they change.
enum class Field : uint8_t {
  // Text sensors
  FIELD_GEAR,
  FIELD_PLUG,
  FIELD_CHARGE_MODE,
  // Binary sensors
  FIELD_POWER_SWITCH,
  FIELD_AC_ON,
  FIELD_E_PEDAL,
  // Sensors
  FIELD_SOC,
  FIELD_SOH,
  FIELD_CAPACITY,
  FIELD_BAT12_VOLTAGE,
  FIELD_QUICK_CHARGES,
  FIELD_L1_L2_CHARGES,
  FIELD_AMBIENT,
  FIELD_ODOMETER,
  FIELD_TYRE_FR,
  FIELD_TYRE_FL,
  FIELD_TYRE_RR,
  FIELD_TYRE_RL,
  FIELD_FIRST_MOMENTARY,
  FIELD_HV_VOLTAGE = FIELD_FIRST_MOMENTARY,
  FIELD_HV_CURRENT_1,
  FIELD_HV_CURRENT_2,
  FIELD_BAT12_CURRENT,
  FIELD_ESTIMATED_AC_POWER,
  FIELD_ESTIMATED_PTC_POWER,
  FIELD_AUX_POWER,
  FIELD_AC_POWER,
  FIELD_RPM,
  FIELD_OBC_POWER,
  FIELD_MOTOR_POWER,
  FIELD_SPEED,
  FIELD_CELL_MIN,
  FIELD_CELL_MAX,
  FIELD_CELL_AVERAGE,
  FIELD_CELL_SPREAD,
  FIELD_CELL_MIN_NUMBER,
  FIELD_CELL_MAX_NUMBER,
  FIELD_BALANCING,
  FIELD_PACK_TEMP_1,
  FIELD_PACK_TEMP_2,
  FIELD_PACK_TEMP_3,
  FIELD_PACK_TEMP_4,
  FIELD_COUNT
};

constexpr size_t field_index(Field field) { return static_cast<size_t>(field); }

// Decodes the replies of a Nissan Leaf (checked on a 40 kWh ZE1) and decides when to poll it through the ELM327
// adapter. Every update() while the car is in use, and at every connection, it reads the adapter's supply voltage and
// polls the car only if PollGate allows it. Otherwise the car is parked: polling stops, the BLE link is dropped if
// there is one, and the voltage is read again after the parked check interval. Entities keep their last value while the
// car sleeps.
class NissanLeafObd final : public PollingComponent {
 public:
  explicit NissanLeafObd(elm327::Elm327 *elm) : elm_(elm) {}
  void setup() override;
  void loop() override;
  void update() override;
  void dump_config() override;

  // Polls once whatever the voltage, which wakes a parked car. Dropped if the adapter is not reached within 2 minutes.
  void poll_now();
  bool is_parked() const { return this->parked_; }

  // `name` and `service` must be string literals
  void add_query(const char *name, uint16_t request_id, uint16_t response_id, const char *service, bool gate) {
    this->elm_->add_query(name, request_id, response_id, service, gate);
  }
  void set_active_voltage(float voltage) { this->gate_.set_active_voltage(voltage); }
  void set_parked_check_interval(uint32_t ms) { this->parked_check_interval_ = ms; }
  void set_return_after(uint32_t ms) { this->return_after_ = ms; }
#ifdef USE_NISSAN_LEAF_OBD_BLE_CLIENT
  void set_ble_client(ble_client::BLEClient *client) { this->ble_client_ = client; }
#endif
  void set_text_sensor(Field field, text_sensor::TextSensor *s) { this->text_sensors_[field_index(field)] = s; }
  void set_binary_sensor(Field field, binary_sensor::BinarySensor *s) {
    this->binary_sensors_[field_index(field) - FIRST_BINARY_SENSOR] = s;
  }
  void set_sensor(Field field, sensor::Sensor *s) { this->sensors_[field_index(field) - FIRST_SENSOR] = s; }
  void set_module_voltage_sensor(size_t module, sensor::Sensor *s) { this->module_sensors_[module] = s; }
  SUB_SENSOR(adapter_voltage)
  SUB_TEXT_SENSOR(last_update)

 protected:
  static constexpr size_t FIRST_BINARY_SENSOR = field_index(Field::FIELD_POWER_SWITCH);
  static constexpr size_t FIRST_SENSOR = field_index(Field::FIELD_SOC);
  static constexpr size_t SAVED_COUNT = field_index(Field::FIELD_FIRST_MOMENTARY);
  static constexpr size_t CELLS_PER_MODULE = 4;
  static constexpr size_t MODULE_COUNT = 24;

  struct Saved {
    uint32_t last_reply;  // epoch seconds, 0 for none
    std::array<float, SAVED_COUNT> values;
  };

  void want_check_(uint32_t now);
  void on_voltage_(const char *reply);
  void on_result_(const elm327::Query &query, std::span<const uint8_t> data);
  void on_cycle_end_(uint32_t replies);
  void on_disconnect_();
  void on_reached_(uint32_t now);
  void park_(const LogString *reason);
  void unpark_(uint32_t now);
  void end_session_();
  void publish_last_update_();
  void set_(Field field, float value);
  void publish_(Field field, float value);
  void decode_battery_(std::span<const uint8_t> data);
  void decode_cells_(std::span<const uint8_t> data);
  void decode_value_(uint16_t id, std::span<const uint8_t> data);

  elm327::Elm327 *elm_;
#ifdef USE_NISSAN_LEAF_OBD_BLE_CLIENT
  ble_client::BLEClient *ble_client_{nullptr};
#endif
#ifdef USE_NISSAN_LEAF_OBD_PREFERENCES
  ESPPreferenceObject pref_;
#endif
  std::array<text_sensor::TextSensor *, FIRST_BINARY_SENSOR> text_sensors_{};
  std::array<binary_sensor::BinarySensor *, FIRST_SENSOR - FIRST_BINARY_SENSOR> binary_sensors_{};
  std::array<sensor::Sensor *, field_index(Field::FIELD_COUNT) - FIRST_SENSOR> sensors_{};
  std::array<sensor::Sensor *, MODULE_COUNT> module_sensors_{};
  Saved saved_{};
  PollGate gate_;
  float voltage_{NAN};       // of the last check
  float polled_power_{NAN};  // what this poll said, NAN for nothing
  float polled_charge_{NAN};
  uint32_t parked_check_interval_{600000};
  uint32_t return_after_{900000};
  uint32_t parked_at_{0};
  uint32_t forced_at_{0};
  uint32_t check_since_{0};
  uint32_t unreached_since_{0};
  uint32_t returned_at_{0};
  bool parked_{false};
  bool forced_{false};
  bool check_wanted_{false};
  bool polling_{false};
  bool reached_{false};
  bool was_reached_{false};  // since boot, as a restart is no return
  bool return_polled_{false};
  bool session_active_{false};  // the car is answering
};

}  // namespace esphome::nissan_leaf_obd
