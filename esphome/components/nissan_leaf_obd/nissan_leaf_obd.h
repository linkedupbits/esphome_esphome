#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace esphome::nissan_leaf_obd {

// Every decoded value. Keep in step with FIELDS in __init__.py. Fields before CELL_V_MIN are
// saved to flash: reordering or removing them changes the saved layout (bump RESTORE_VERSION
// then). Fields from CELL_V_MIN on are momentary and never saved; append new ones there.
enum class Field : uint8_t {
  // LBC 2101
  SOC,
  SOH,
  CAPACITY,
  HV_VOLTAGE,
  HV_CURRENT_1,
  HV_CURRENT_2,
  // VCM numeric
  BAT12_VOLTAGE,
  BAT12_CURRENT,
  QUICK_CHARGES,
  L1L2_CHARGES,
  AMBIENT,
  EST_AC_POWER,
  EST_PTC_POWER,
  AUX_POWER,
  AC_POWER,
  RPM,
  OBC_POWER,
  MOTOR_POWER,
  SPEED,
  // VCM text (value = raw code)
  GEAR,
  PLUG,
  CHARGE_MODE,
  // VCM binary (value = 0/1)
  POWER_SWITCH,
  AC_ON,
  REAR_HEATER,
  ECO,
  E_PEDAL,
  // Meter
  ODOMETER,
  RANGE,
  TP_FR,
  TP_FL,
  TP_RR,
  TP_RL,
  // LBC 2102 cell voltages, 2104 temperatures, 2106 balancing shunts (never saved)
  CELL_V_MIN,
  CELL_V_MAX,
  CELL_V_AVG,
  CELL_V_SPREAD,
  CELL_MIN_NUM,
  CELL_MAX_NUM,
  BALANCING,
  PACK_TEMP_1,
  PACK_TEMP_2,
  PACK_TEMP_3,
  PACK_TEMP_4,
  // Average of each module's 4 series cell groups (cells 4m-3..4m)
  MODULE_1,
  MODULE_2,
  MODULE_3,
  MODULE_4,
  MODULE_5,
  MODULE_6,
  MODULE_7,
  MODULE_8,
  MODULE_9,
  MODULE_10,
  MODULE_11,
  MODULE_12,
  MODULE_13,
  MODULE_14,
  MODULE_15,
  MODULE_16,
  MODULE_17,
  MODULE_18,
  MODULE_19,
  MODULE_20,
  MODULE_21,
  MODULE_22,
  MODULE_23,
  MODULE_24,
  COUNT
};
static constexpr size_t FIELD_COUNT = static_cast<size_t>(Field::COUNT);
// Saved to flash: the fields before CELL_V_MIN (33, the same count as before they were added).
static constexpr size_t SAVED_FIELD_COUNT = static_cast<size_t>(Field::CELL_V_MIN);
static constexpr size_t MODULE_COUNT = 24;
static constexpr uint32_t RESTORE_VERSION = 1;

// Pure byte-level decoders (no ESPHome dependency, so they can be unit-tested on a PC); offsets
// and scaling here and in decode_vcm_()/decode_meter_(): pbutterworth/py-nissan-leaf-obd-ble.
inline uint32_t be(const std::vector<uint8_t> &d, size_t at, size_t n) {
  uint32_t v = 0;
  for (size_t i = 0; i < n; i++)
    v = (v << 8) | d[at + i];
  return v;
}
inline int16_t be16s(const std::vector<uint8_t> &d, size_t at) { return static_cast<int16_t>(be(d, at, 2)); }

struct LbcTemps {
  // NAN for a sensor not fitted (0xFFFF) or past the end of a short reply.
  std::array<float, 4> celsius{NAN, NAN, NAN, NAN};
};
// 2104: four sensors of 3 bytes (2-byte thermistor reading, then signed degrees C); FFFFFF = not
// fitted. Sample (40 kWh ZE1, 2026-11-23): 02 27 10 | 02 24 11 | FF FF FF | 02 2B 10
// -> 16, 17, -, 16 C.
inline LbcTemps decode_lbc_temps(const std::vector<uint8_t> &d) {
  LbcTemps out;
  for (size_t k = 0; k < 4; k++) {
    size_t at = 2 + k * 3;
    if (d.size() < at + 3)
      break;
    if (be(d, at, 2) == 0xFFFF)
      continue;
    out.celsius[k] = static_cast<int8_t>(d[at + 2]);
  }
  return out;
}

// 2106: 12 bytes, one bit per cell group (MSB first = cell 1), set while its balancing shunt is
// on; consistent with cell_voltage_spread on a 40 kWh ZE1, 2026-11-24. Returns the count of set
// bits, or NAN if `d` was too short.
inline float decode_lbc_shunt_count(const std::vector<uint8_t> &d) {
  if (d.size() < 2 + 12)
    return NAN;
  int on = 0;
  for (size_t i = 2; i < 14; i++)
    on += __builtin_popcount(d[i]);
  return on;
}

}  // namespace esphome::nissan_leaf_obd

#ifdef USE_ESP32

#include <ctime>

#include "esphome/core/component.h"
#include "esphome/core/preferences.h"
#include "esphome/components/elm327_ble/elm327_ble.h"
#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/text_sensor/text_sensor.h"

namespace esphome::nissan_leaf_obd {

// Talks to a LELink2 (BLE ELM327, service 0xFFE0 / characteristic 0xFFE1) and polls UDS queries.
// Nissan Leaf (40 kWh ZE1) decoder on top of an elm327_ble adapter: registers the UDS queries
// its entities need with the adapter and decodes the replies. Values are only published from
// successful replies: a disconnect, a sleeping car or NO DATA publishes nothing, so every
// entity keeps its last value. With restore_values the last values are also saved to flash
// and published again at boot.
class NissanLeafObd : public Component {
 public:
  explicit NissanLeafObd(elm327_ble::Elm327Ble *elm) : elm_(elm) {}
  void setup() override;
  void dump_config() override;
  // After the adapter (DATA), so its query list is complete when it is dumped.
  float get_setup_priority() const override { return setup_priority::DATA - 1.0f; }

  void add_query(const std::string &name, uint16_t request_id, uint16_t response_id, const std::string &service,
                 bool gate) {
    this->elm_->add_query(name, request_id, response_id, service, gate);
  }
  void set_restore_values(bool restore) { this->restore_values_ = restore; }
  void set_last_update_text_sensor(text_sensor::TextSensor *s) { this->last_update_ = s; }
  void set_sensor(Field f, sensor::Sensor *s) { this->sensors_[idx(f)] = s; }
  void set_text_sensor(Field f, text_sensor::TextSensor *s) { this->texts_[idx(f)] = s; }
  void set_binary_sensor(Field f, binary_sensor::BinarySensor *s) { this->binaries_[idx(f)] = s; }

 protected:
  static size_t idx(Field f) { return static_cast<size_t>(f); }
  void on_result_(const elm327_ble::Query &q, const std::vector<uint8_t> &data);
  void on_cycle_end_(uint32_t replies);
  void decode_(const elm327_ble::Query &q, const std::vector<uint8_t> &data);
  void decode_lbc_(const std::vector<uint8_t> &d);
  void decode_lbc_cells_(const std::vector<uint8_t> &d);
  void decode_lbc_temps_(const std::vector<uint8_t> &d);
  void decode_lbc_shunts_(const std::vector<uint8_t> &d);
  void decode_vcm_(uint16_t pid, const std::vector<uint8_t> &d);
  void decode_meter_(uint16_t pid, const std::vector<uint8_t> &d);
  void set_(Field f, float value);
  void publish_(Field f);
  void save_values_();
  void end_session_();
  void commit_last_update_();
  void publish_last_update_();

  elm327_ble::Elm327Ble *elm_;
  // Time of the car's replies (any module), from the system clock that a `time:` component
  // sets; replies before the clock is set are not stamped. "Last Update" is published and saved
  // only twice per session of replies: at its first reply, and when replies stop (a poll cycle
  // with none, or the adapter disconnecting) with the time of the last one. 0 = none yet.
  text_sensor::TextSensor *last_update_{nullptr};
  uint32_t last_reply_{0};        // latest reply, kept in RAM during a session
  uint32_t saved_last_reply_{0};  // what was last published and written to flash
  bool session_active_{false};
  ESPPreferenceObject last_reply_pref_;
  std::array<sensor::Sensor *, FIELD_COUNT> sensors_{};
  std::array<text_sensor::TextSensor *, FIELD_COUNT> texts_{};
  std::array<binary_sensor::BinarySensor *, FIELD_COUNT> binaries_{};
  std::array<float, FIELD_COUNT> values_{};  // NAN = never received
  bool restore_values_{true};
  bool values_dirty_{false};
  ESPPreferenceObject pref_;
};

}  // namespace esphome::nissan_leaf_obd

#endif  // USE_ESP32
