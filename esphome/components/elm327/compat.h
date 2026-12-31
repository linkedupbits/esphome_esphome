#pragma once

// Helpers that the ESPHome PR branches use and ESPHome 2026.12 does not have yet
#include "esphome/core/version.h"

#if ESPHOME_VERSION_CODE < VERSION_CODE(2027, 1, 0)

#include <type_traits>
#include <utility>

namespace esphome {

template<typename X> struct InstanceCallback;

template<typename R, typename... Ts> struct InstanceCallback<R(Ts...)> {
  void *instance;
  R (*fn)(void *instance, Ts...);

  bool is_set() const { return this->fn != nullptr; }
  R invoke(Ts... args) const { return this->fn(this->instance, std::forward<Ts>(args)...); }
};

template<auto Method, typename T> struct BoundMethod {
  T *self;
  template<typename... Args>
    requires std::is_invocable_v<decltype(Method), T *, Args...>
  decltype(auto) operator()(Args &&...args) const {
    return (this->self->*Method)(std::forward<Args>(args)...);
  }
  template<typename R, typename... Ts>
    requires std::is_invocable_r_v<R, decltype(Method), T *, Ts...>
  operator InstanceCallback<R(Ts...)>() const {
    return {this->self,
            [](void *self, Ts... args) -> R { return (static_cast<T *>(self)->*Method)(std::forward<Ts>(args)...); }};
  }
};

template<auto Method, typename T> constexpr BoundMethod<Method, T> bind_method(T *self) { return {self}; }

// The gateway is an ESP32, which reads flash like RAM
template<typename T> inline const T &progmem_load(const T *src) { return *src; }

}  // namespace esphome

#endif
