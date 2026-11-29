#include "nissan_leaf_obd.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/core/time.h"

#include <algorithm>

#ifdef USE_ESP32

namespace esphome {
namespace nissan_leaf_obd {

static const char *const TAG = "nissan_leaf_obd";

using SavedValues = std::array<float, SAVED_FIELD_COUNT>;

// Momentary readings that change on almost every poll while the car is awake, plus every field
// from CELL_V_MIN on (not in the saved layout at all). They are never
// written to flash (saved as NAN, and ignored in older saves), and a change in them doesn't
// trigger a save, so they show unknown after a reboot until the car answers again.
static bool is_volatile(Field f) {
  if (static_cast<size_t>(f) >= SAVED_FIELD_COUNT) return true;
  switch (f) {
    case Field::HV_VOLTAGE:
    case Field::HV_CURRENT_1:
    case Field::HV_CURRENT_2:
    case Field::BAT12_CURRENT:
    case Field::EST_AC_POWER:
    case Field::EST_PTC_POWER:
    case Field::AUX_POWER:
    case Field::AC_POWER:
    case Field::RPM:
    case Field::OBC_POWER:
    case Field::MOTOR_POWER:
    case Field::SPEED:
      return true;
    default:
      return false;
  }
}

void NissanLeafObd::setup() {
  this->values_.fill(NAN);
  if (this->restore_values_) {
    uint32_t hash = fnv1_hash("nissan_leaf_obd") ^ (RESTORE_VERSION << 24) ^ SAVED_FIELD_COUNT;
    this->pref_ = global_preferences->make_preference<SavedValues>(hash, true);
    SavedValues saved;
    if (this->pref_.load(&saved)) {
      std::copy(saved.begin(), saved.end(), this->values_.begin());
      for (size_t i = 0; i < SAVED_FIELD_COUNT; i++)
        if (is_volatile(static_cast<Field>(i))) this->values_[i] = NAN;
      for (size_t i = 0; i < FIELD_COUNT; i++)
        if (!std::isnan(this->values_[i])) this->publish_(static_cast<Field>(i));
      ESP_LOGD(TAG, "Restored last values from flash");
    }
    this->last_reply_pref_ = global_preferences->make_preference<uint32_t>(fnv1_hash("nissan_leaf_obd_last_reply"), true);
    uint32_t saved_time;
    if (this->last_reply_pref_.load(&saved_time)) {
      this->last_reply_ = this->saved_last_reply_ = saved_time;
      this->publish_last_update_();
    }
  }

  this->elm_->add_on_result_callback(
      [this](const elm327_ble::Query &q, const std::vector<uint8_t> &data) { this->on_result_(q, data); });
  this->elm_->add_on_cycle_end_callback([this](uint32_t replies) { this->on_cycle_end_(replies); });
  this->elm_->add_on_disconnect_callback([this]() { this->end_session_(); });
}

void NissanLeafObd::on_result_(const elm327_ble::Query &q, const std::vector<uint8_t> &data) {
  // Any reply counts as the car providing values. A session's first reply is published at once;
  // later ones just move last_reply_ until end_session_(). Before a time: component has set
  // the clock, time() is near 1970: leave the stamp alone (no session starts either).
  time_t now = ::time(nullptr);
  if (now > 1700000000) {
    this->last_reply_ = static_cast<uint32_t>(now);
    if (!this->session_active_) {
      this->session_active_ = true;
      ESP_LOGD(TAG, "Car answering: Last Update stamped");
      this->commit_last_update_();
    }
  }
  this->decode_(q, data);
}

// After every poll: save the values if one changed (ESPHome's preferences batch the actual
// flash writes), and a poll that nothing answered ends the session.
void NissanLeafObd::on_cycle_end_(uint32_t replies) {
  if (this->values_dirty_) this->save_values_();
  if (replies == 0) this->end_session_();
}

// Replies stopped: publish and save the time of the last one.
void NissanLeafObd::end_session_() {
  if (!this->session_active_) return;
  this->session_active_ = false;
  ESP_LOGD(TAG, "Car stopped answering: Last Update set to its last reply");
  this->commit_last_update_();
}

// Publishes "Last Update" and writes it to flash, unless it is what was last written.
void NissanLeafObd::commit_last_update_() {
  if (this->last_reply_ == this->saved_last_reply_) return;
  this->saved_last_reply_ = this->last_reply_;
  this->publish_last_update_();
  if (this->restore_values_) this->last_reply_pref_.save(&this->last_reply_);
}

// ISO 8601 in local time with its UTC offset (e.g. 2026-01-15T10:12:03+01:00), which the web
// server shows as is and Home Assistant reads for a text sensor with device_class timestamp.
// The zone is the `time:` component's (its timezone option, daylight saving by date);
// ESPHome 2026.11 converts with its own parsed zone, so libc's localtime_r() would give UTC.
void NissanLeafObd::publish_last_update_() {
  if (this->last_update_ == nullptr || this->last_reply_ == 0) return;
  ESPTime local = ESPTime::from_epoch_local(this->last_reply_);
  if (!local.is_valid()) return;
  ESPTime as_utc = local;
  as_utc.recalc_timestamp_utc();  // the local fields read as UTC: minus the real epoch = offset
  int32_t offset = static_cast<int32_t>(as_utc.timestamp) - static_cast<int32_t>(this->last_reply_);
  char sign = offset < 0 ? '-' : '+';
  if (offset < 0) offset = -offset;
  char buf[40];
  size_t n = local.strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%S");
  if (n == 0) return;
  snprintf(buf + n, sizeof(buf) - n, "%c%02d:%02d", sign, (int) (offset / 3600), (int) (offset % 3600 / 60));
  this->last_update_->publish_state(buf);
}

void NissanLeafObd::dump_config() {
  ESP_LOGCONFIG(TAG, "Nissan Leaf OBD (via elm327_ble)");
  ESP_LOGCONFIG(TAG, "  Restore values: %s", YESNO(this->restore_values_));
}

void NissanLeafObd::save_values_() {
  this->values_dirty_ = false;
  if (!this->restore_values_) return;
  SavedValues copy;
  std::copy_n(this->values_.begin(), SAVED_FIELD_COUNT, copy.begin());
  for (size_t i = 0; i < SAVED_FIELD_COUNT; i++)
    if (is_volatile(static_cast<Field>(i))) copy[i] = NAN;
  this->pref_.save(&copy);
}

void NissanLeafObd::set_(Field f, float value) {
  // Publish every reply, but only mark for a flash write when a saved value changed (NAN != x,
  // so a first value counts as a change). Volatile fields are never saved.
  float &slot = this->values_[idx_(f)];
  if (slot != value) {
    slot = value;
    if (!is_volatile(f)) this->values_dirty_ = true;
  }
  this->publish_(f);
}

static const char *gear_text(uint8_t v) {
  switch (v) {
    case 1: return "Park";
    case 2: return "Reverse";
    case 3: return "Neutral";
    case 4: return "Drive";
    case 5: return "Eco";  // from the reference; not seen on the ZE1
    case 7: return "B";    // ZE1, 2026-11-24 (P 1, R 2, D 4 confirmed the same day)
    default: return "Unknown";
  }
}
static const char *plug_text(uint8_t v) {
  switch (v) {
    case 0: return "Not plugged";
    case 1: return "Partial plugged";
    case 2: return "Plugged";
    default: return "Unknown";
  }
}
static const char *charge_mode_text(uint8_t v) {
  switch (v) {
    case 0: return "Not charging";
    case 1: return "L1 charging";
    case 2: return "L2 charging";
    case 3: return "L3 charging";
    default: return "Unknown";
  }
}

void NissanLeafObd::publish_(Field f) {
  size_t i = idx_(f);
  float v = this->values_[i];
  if (std::isnan(v)) return;
  if (this->sensors_[i] != nullptr) this->sensors_[i]->publish_state(v);
  if (this->binaries_[i] != nullptr) this->binaries_[i]->publish_state(v != 0.0f);
  if (this->texts_[i] != nullptr) {
    auto code = static_cast<uint8_t>(v);
    const char *text = f == Field::GEAR ? gear_text(code) : f == Field::PLUG ? plug_text(code) : charge_mode_text(code);
    this->texts_[i]->publish_state(text);
  }
}

// Picks a decoder by what was asked and what came back, so query names stay free-form. Byte 0
// of `data` is the response SID (0x61 / 0x62); PCI bytes are already stripped.
void NissanLeafObd::decode_(const elm327_ble::Query &q, const std::vector<uint8_t> &data) {
  if (data.size() < 2) return;
  if (q.request_id == 0x79B && data[0] == 0x61) {
    switch (data[1]) {
      case 0x01: this->decode_lbc_(data); break;
      case 0x02: this->decode_lbc_cells_(data); break;
      case 0x04: this->decode_lbc_temps_(data); break;
      case 0x06: this->decode_lbc_shunts_(data); break;
      default: break;
    }
    return;
  }
  if (data[0] != 0x62 || data.size() < 4) return;  // 0x50 = VCM session accepted, nothing to decode
  uint16_t pid = (data[1] << 8) | data[2];
  if (q.request_id == 0x797) this->decode_vcm_(pid, data);
  else if (q.request_id == 0x743) this->decode_meter_(pid, data);
}

static uint32_t be(const std::vector<uint8_t> &d, size_t at, size_t n) {
  uint32_t v = 0;
  for (size_t i = 0; i < n; i++) v = (v << 8) | d[at + i];
  return v;
}
static int16_t be16s(const std::vector<uint8_t> &d, size_t at) { return static_cast<int16_t>(be(d, at, 2)); }

// Offsets/scaling for all decoders below: pbutterworth/py-nissan-leaf-obd-ble, decoders.py.
// LBC checked on a 40 kWh ZE1 on 2026-11-23 (parked): SOC, SOH, capacity, pack voltage and
// current all plausible for the car's state.
void NissanLeafObd::decode_lbc_(const std::vector<uint8_t> &d) {
  if (d.size() < 40) {
    ESP_LOGW(TAG, "LBC reply too short (%u bytes)", (unsigned) d.size());
    return;
  }
  // The reference sign-extends with mask 0x8000000 (bit 27); a plain int32 is what was meant.
  auto current = [&d](size_t at) { return static_cast<int32_t>(be(d, at, 4)) / 1024.0f; };
  this->set_(Field::HV_CURRENT_1, current(2));
  this->set_(Field::HV_CURRENT_2, current(8));
  this->set_(Field::HV_VOLTAGE, be(d, 20, 2) / 100.0f);
  this->set_(Field::SOH, be(d, 30, 2) / 102.4f);
  this->set_(Field::SOC, be(d, 33, 3) / 10000.0f);
  this->set_(Field::CAPACITY, be(d, 37, 3) / 10000.0f);
}

// LBC groups 2/4/6 (LeafSpy's layout), checked on the 40 kWh ZE1 on 2026-11-24 (car on, SOC
// 91.8 %). 2102: 96 cell-group voltages, 2 bytes each in mV (cell 1 first), then two pack
// voltages in 10 mV; the first (395.69 V) equalled the sum of the 96 cells exactly. Odd cells
// read ~8 mV below even ones (4.118 vs 4.126 V) all along the pack, and balancing (2106) was
// on only for the higher ones, so the BMS sees the difference too.
void NissanLeafObd::decode_lbc_cells_(const std::vector<uint8_t> &d) {
  constexpr size_t CELLS = MODULE_COUNT * 4;
  if (d.size() < 2 + CELLS * 2) {
    ESP_LOGW(TAG, "LBC cell reply too short (%u bytes)", (unsigned) d.size());
    return;
  }
  uint32_t sum = 0, mn = UINT32_MAX, mx = 0;
  size_t mn_at = 0, mx_at = 0;
  for (size_t i = 0; i < CELLS; i++) {
    uint32_t mv = be(d, 2 + i * 2, 2);
    if (mv == 0 || mv == 0xFFFF) {
      ESP_LOGW(TAG, "LBC cell %u has no reading (0x%04X)", (unsigned) i + 1, (unsigned) mv);
      return;
    }
    sum += mv;
    if (mv < mn) { mn = mv; mn_at = i; }
    if (mv > mx) { mx = mv; mx_at = i; }
  }
  this->set_(Field::CELL_V_MIN, mn / 1000.0f);
  this->set_(Field::CELL_V_MAX, mx / 1000.0f);
  this->set_(Field::CELL_V_AVG, sum / 1000.0f / CELLS);
  this->set_(Field::CELL_V_SPREAD, mx - mn);
  this->set_(Field::CELL_MIN_NUM, mn_at + 1);
  this->set_(Field::CELL_MAX_NUM, mx_at + 1);
  // Assumes the LBC numbers cells module by module, 4 series groups (2p each) per module.
  for (size_t m = 0; m < MODULE_COUNT; m++) {
    uint32_t msum = 0;
    for (size_t k = 0; k < 4; k++) msum += be(d, 2 + (m * 4 + k) * 2, 2);
    this->set_(static_cast<Field>(static_cast<size_t>(Field::MODULE_1) + m), msum / 4000.0f);
  }
}

// 2104: four sensors of 3 bytes (2-byte thermistor reading, then signed degrees C); FFFFFF =
// not fitted. Sample: 02 27 10 | 02 24 11 | FF FF FF | 02 2B 10 -> 16, 17, -, 16 C.
void NissanLeafObd::decode_lbc_temps_(const std::vector<uint8_t> &d) {
  static constexpr Field TEMPS[] = {Field::PACK_TEMP_1, Field::PACK_TEMP_2, Field::PACK_TEMP_3, Field::PACK_TEMP_4};
  for (size_t k = 0; k < 4; k++) {
    size_t at = 2 + k * 3;
    if (d.size() < at + 3) break;
    if (be(d, at, 2) == 0xFFFF) continue;
    this->set_(TEMPS[k], static_cast<int8_t>(d[at + 2]));
  }
}

// 2106: 12 bytes, one bit per cell group (MSB first = cell 1), set while its balancing shunt is
// on. The 40 set bits on 2026-11-24 were all on the higher (even) cells.
void NissanLeafObd::decode_lbc_shunts_(const std::vector<uint8_t> &d) {
  if (d.size() < 2 + 12) return;
  int on = 0;
  for (size_t i = 2; i < 14; i++) on += __builtin_popcount(d[i]);
  this->set_(Field::BALANCING, on);
}

void NissanLeafObd::decode_vcm_(uint16_t pid, const std::vector<uint8_t> &d) {
  const uint8_t b = d[3];
  const bool has16 = d.size() >= 5;
  switch (pid) {
    case 0x1103: this->set_(Field::BAT12_VOLTAGE, b * 0.08f); break;
    case 0x1183: if (has16) this->set_(Field::BAT12_CURRENT, be16s(d, 3) / 256.0f); break;
    case 0x1203: if (has16) this->set_(Field::QUICK_CHARGES, be(d, 3, 2)); break;
    case 0x1205: if (has16) this->set_(Field::L1L2_CHARGES, be(d, 3, 2)); break;
    case 0x115D: this->set_(Field::AMBIENT, b / 2.0f - 40.0f); break;
    case 0x1261: this->set_(Field::EST_AC_POWER, b * 50.0f); break;
    case 0x1262: this->set_(Field::EST_PTC_POWER, b * 250.0f); break;
    case 0x1152: this->set_(Field::AUX_POWER, b * 100.0f); break;
    case 0x1151: this->set_(Field::AC_POWER, b * 250.0f); break;
    case 0x1255: if (has16) this->set_(Field::RPM, be16s(d, 3)); break;  // reference: "todo: fix this parser"
    case 0x1236: if (has16) this->set_(Field::OBC_POWER, be16s(d, 3) * 100.0f); break;
    case 0x1146: if (has16) this->set_(Field::MOTOR_POWER, be16s(d, 3) * 40.0f); break;
    case 0x121A: if (has16) this->set_(Field::SPEED, be16s(d, 3) / 10.0f); break;
    case 0x1156: this->set_(Field::GEAR, b); break;
    case 0x1234: this->set_(Field::PLUG, b); break;
    case 0x114E: this->set_(Field::CHARGE_MODE, b); break;
    case 0x1304: this->set_(Field::POWER_SWITCH, (b & 0x80) ? 1 : 0); break;
    case 0x1106: this->set_(Field::AC_ON, b == 0x01 ? 1 : 0); break;
    // Rear heater: the reference's b == 0xA2 is wrong on a 40 kWh ZE1 (2026-11-23): 0xA3 car on,
    // heater off; 0x00 switching off; 0xA2 while charging, heater off. Needs a heater-on sample.
    case 0x110F: this->set_(Field::REAR_HEATER, b == 0xA2 ? 1 : 0); break;
    case 0x1318: this->set_(Field::ECO, (b == 0x10 || b == 0x11) ? 1 : 0); break;
    case 0x131A: this->set_(Field::E_PEDAL, b == 0x04 ? 1 : 0); break;
    default: break;
  }
}

void NissanLeafObd::decode_meter_(uint16_t pid, const std::vector<uint8_t> &d) {
  const uint8_t b = d[3];
  constexpr float PSI_TO_KPA_HALF = 1.7236894f;  // raw unit is 0.25 psi
  // 0 = no reading (the tyre sensors sleep while parked, 2026-11-23): keep the last pressure.
  const bool tyre_ok = b != 0;
  switch (pid) {
    case 0x0E01: if (d.size() >= 6) this->set_(Field::ODOMETER, be(d, 3, 3)); break;
    // Range: the reference reads bytes 3-4 / 10 ("todo: fix this decoder"), which is wrong on a
    // 40 kWh ZE1. Sample 2026-11-23, parked, SOC 75.5 %, 13.5 C, dash 164 km:
    //   62 0E 24 00 20 00 08 80 02 10 00 00 00 (unchanged for 7 min). No pair fits; bytes 4-5
    //   (0x2000) / 50 = 163.8 was a coincidence: the same bytes came back at dash 205 km
    //   (SOC 91.84 %) on 2026-11-24, so this PID does not carry the dash range.
    case 0x0E24: if (d.size() >= 5) this->set_(Field::RANGE, be16s(d, 3) / 10.0f); break;
    case 0x0E25: if (tyre_ok) this->set_(Field::TP_FR, b * PSI_TO_KPA_HALF); break;
    case 0x0E26: if (tyre_ok) this->set_(Field::TP_FL, b * PSI_TO_KPA_HALF); break;
    case 0x0E27: if (tyre_ok) this->set_(Field::TP_RR, b * PSI_TO_KPA_HALF); break;
    case 0x0E28: if (tyre_ok) this->set_(Field::TP_RL, b * PSI_TO_KPA_HALF); break;
    default: break;
  }
}

}  // namespace nissan_leaf_obd
}  // namespace esphome

#endif  // USE_ESP32
