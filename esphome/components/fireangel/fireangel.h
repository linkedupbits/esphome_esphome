#pragma once

#include "esphome/core/component.h"

namespace esphome::fireangel {

// Hub for the WiSafe2 mesh protocol (FireAngel smoke/heat/CO alarms). Bus wiring, device
// discovery and entity registration land in later chunks; this is intentionally a stub so the
// protocol-only pieces (wisafe2_protocol.h, wisafe2_framing.h) have a real component to live in.
class FireAngelComponent : public Component {
 public:
  void dump_config() override;
};

}  // namespace esphome::fireangel
