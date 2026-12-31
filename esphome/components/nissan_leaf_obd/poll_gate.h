#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace esphome::nissan_leaf_obd {

// Decides whether the car may be polled. Requests keep a parked car's control units awake, or wake them, which can
// drain its 12 V battery. The supply voltage at the adapter is read without sending anything to the car: while the
// 12 V battery is being charged the car is on or charging; a resting battery reads lower.
class PollGate {
 public:
  void set_active_voltage(float voltage) { this->active_voltage_ = voltage; }
  float active_voltage() const { return this->active_voltage_; }

  // NAN for a voltage that could not be read
  bool should_poll(float voltage) {
    if (this->active_)
      return true;
    if (std::isnan(voltage))
      return false;
    // The adapter reports tenths, so allow for rounding
    if (voltage >= this->active_voltage_ &&
        (std::isnan(this->rest_voltage_) || voltage >= this->rest_voltage_ + RISE - 0.01f))
      return true;
    this->rest_voltage_ = std::fmin(this->rest_voltage_, voltage);  // follows the battery as it settles
    return false;
  }
  // The car said that it is on or charging: poll on, whatever the voltage.
  void car_active() {
    this->active_ = true;
    this->unconfirmed_ = 0;
    this->rest_voltage_ = NAN;
  }
  // The car was polled at `voltage` and said that it is off (confirmed), or did not say. It is not polled again until
  // the voltage has risen, or every check would wake it; one that did not say gets MAX_UNCONFIRMED tries first.
  void car_inactive(float voltage, bool confirmed) {
    this->active_ = false;
    if (!confirmed && ++this->unconfirmed_ < MAX_UNCONFIRMED)
      return;
    this->unconfirmed_ = 0;
    if (!std::isnan(voltage))
      this->rest_voltage_ = std::min(voltage, this->active_voltage_ + RISE);
  }
  // Decide by the voltage again on the next connection.
  void link_lost() { this->active_ = false; }

 protected:
  static constexpr float RISE = 0.2f;
  static constexpr uint8_t MAX_UNCONFIRMED = 3;
  float active_voltage_{12.9f};
  float rest_voltage_{NAN};
  uint8_t unconfirmed_{0};
  bool active_{false};
};

}  // namespace esphome::nissan_leaf_obd
