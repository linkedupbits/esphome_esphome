#pragma once

#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"

#include <array>
#include <atomic>

#include <driver/spi_slave.h>  // NOLINT
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <soc/soc_caps.h>

namespace esphome::spi_peripheral {

/// CPOL/CPHA mode numbering, matching the standard SPI mode convention (not shared with the
/// master-mode spi component's own copy, to avoid depending on an unrelated component).
enum SPIMode : uint8_t {
  MODE0 = 0,
  MODE1 = 1,
  MODE2 = 2,
  MODE3 = 3,
};

/** A device attached to a SPIPeripheralComponent bus.
 *
 * A SPI peripheral only ever has one counterpart (the bus controller), so unlike
 * spi::SPIComponent's device map, a bus has exactly one device.
 */
class SPIPeripheralDevice {
 public:
  /// Called once per completed transaction with newly received bytes. Runs from the bus's
  /// transaction-pump task, not from interrupt context.
  virtual void on_bytes_received(const uint8_t *data, size_t len) = 0;
};

class SPIPeripheralComponent : public Component {
 public:
  SPIPeripheralComponent(InternalGPIOPin *mosi_pin, InternalGPIOPin *miso_pin, InternalGPIOPin *clk_pin,
                         InternalGPIOPin *cs_pin, SPIMode mode, uint8_t transaction_size, uint8_t queue_depth,
                         spi_host_device_t host)
      : mosi_pin_(mosi_pin),
        miso_pin_(miso_pin),
        clk_pin_(clk_pin),
        cs_pin_(cs_pin),
        mode_(mode),
        transaction_size_(transaction_size),
        queue_depth_(queue_depth),
        host_(host) {}

  void setup() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::BUS; }

  /// Only one device is ever possible on a peripheral-mode bus.
  void set_device(SPIPeripheralDevice *device) { this->device_ = device; }

  /// Stage up to transaction_size() bytes of outgoing data for the next free transaction
  /// slot. Safe to call from any task: the pump task picks up the latest staged bytes just
  /// before it requeues a completed slot. Only the most recently staged call before that
  /// point is sent; this is a single pending-frame handoff, not a queue - a protocol layer
  /// that needs its own send queue and pacing (as fireangel does) owns that above this.
  void stage_tx_bytes(const uint8_t *data, size_t len);

  /// A function invoked directly from the ESP-IDF driver's own transaction callbacks -
  /// true interrupt context (IRAM, no logging, no heap, no blocking), same contract as
  /// ac_dimmer's gpio_intr()/timer_intr(). `ctx` is whatever was passed to
  /// set_transaction_hooks().
  using TransactionHook = void (*)(void *ctx);

  /// Registers hooks fired at the real hardware-transaction boundary: `pre` just after the
  /// SPI registers are loaded with the slot about to be clocked out/in (post_setup_cb), and
  /// `post` right after a transaction completes (post_trans_cb). Either may be nullptr. This
  /// is the seam a protocol layer needing per-transaction pacing (e.g. toggling a handshake
  /// GPIO) hooks into without the bus itself knowing what the pin means.
  void set_transaction_hooks(TransactionHook pre, TransactionHook post, void *ctx) {
    this->pre_hook_ = pre;
    this->post_hook_ = post;
    this->hook_ctx_ = ctx;
  }

 protected:
  // ESP-IDF's slave_transaction_cb_t only passes back the transaction pointer, not a  // NOLINT
  // user-data pointer, so each slot's `user` field points at one of these instead of just an
  // index - it's the only way the (necessarily non-capturing, static) ISR trampolines below
  // can recover which SPIPeripheralComponent instance they were called for.
  struct SlotContext {
    SPIPeripheralComponent *self;
    size_t index;
  };

  static void pump_task_(void *param);
  void requeue_(spi_slave_transaction_t *trans);                           // NOLINT
  static void IRAM_ATTR s_post_setup_cb_(spi_slave_transaction_t *trans);  // NOLINT
  static void IRAM_ATTR s_post_trans_cb_(spi_slave_transaction_t *trans);  // NOLINT

  InternalGPIOPin *mosi_pin_;
  InternalGPIOPin *miso_pin_;
  InternalGPIOPin *clk_pin_;
  InternalGPIOPin *cs_pin_;
  SPIMode mode_;
  uint8_t transaction_size_;
  uint8_t queue_depth_;
  spi_host_device_t host_;
  SPIPeripheralDevice *device_{nullptr};

  // Sized from transaction_size_/queue_depth_ (runtime config, can differ per instance under
  // MULTI_CONF) once in setup() and never resized - no heap allocation after that.
  FixedVector<spi_slave_transaction_t> transactions_;  // NOLINT
  FixedVector<SlotContext> slot_contexts_;
  FixedVector<uint8_t> rx_pool_;
  FixedVector<uint8_t> tx_pool_;

  TransactionHook pre_hook_{nullptr};
  TransactionHook post_hook_{nullptr};
  void *hook_ctx_{nullptr};

  // SOC_SPI_MAXIMUM_BUFFER_SIZE (not the configured transaction_size_) bounds this: it's the
  // real per-chip hardware limit (64 bytes on most variants, 72 on ESP32-S2, confirmed against
  // the vendor soc_caps.h), so the staging buffer is always large enough regardless of what a
  // future schema change might allow transaction_size to grow to.
  std::array<uint8_t, SOC_SPI_MAXIMUM_BUFFER_SIZE> next_tx_data_{};
  std::atomic<size_t> next_tx_len_{0};

  TaskHandle_t pump_task_handle_{nullptr};
};

}  // namespace esphome::spi_peripheral
