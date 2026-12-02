#include "fireangel.h"
#include "esphome/core/log.h"

namespace esphome::fireangel {

ESPHOME_LOG_TAG(TAG, "fireangel");

void FireAngelComponent::dump_config() { ESP_LOGCONFIG(TAG, "FireAngel:"); }

}  // namespace esphome::fireangel
