#pragma once

// Copies of core helpers added after ESPHome 2026.12 (#23908, #23953), so this branch builds on 2026.12.x.
// They sit in this namespace, so the component uses them in place of the core ones.

#include <cstdint>
#include <type_traits>
#include <utility>

namespace esphome::spi_peripheral {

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
    return {const_cast<std::remove_cv_t<T> *>(this->self), [](void *self, Ts... args) -> R {
              if constexpr (std::is_void_v<R>) {
                (static_cast<T *>(self)->*Method)(std::forward<Ts>(args)...);
              } else {
                return (static_cast<T *>(self)->*Method)(std::forward<Ts>(args)...);
              }
            }};
  }
};

template<auto Method, typename T> constexpr BoundMethod<Method, T> bind_method(T *self) { return {self}; }

template<uint32_t INTERVAL_MS> class RateLimiter {
  static_assert(INTERVAL_MS > 0, "RateLimiter interval must be non-zero");

 public:
  bool allow(uint32_t now) {
    if (!this->ready(now))
      return false;
    this->last_ = now;
    return true;
  }
  bool ready(uint32_t now) const { return now - this->last_ >= INTERVAL_MS; }
  void mark(uint32_t now) { this->last_ = now; }
  void reset() { this->last_ = 0u - INTERVAL_MS; }

 protected:
  uint32_t last_{0u - INTERVAL_MS};
};

}  // namespace esphome::spi_peripheral
