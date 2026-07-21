#pragma once

#include <cstdint>

#include "chainwatcher/config/device_config.hpp"

namespace chainwatcher::net {

enum class WifiConnectionState : std::uint8_t {
  Idle,
  Connecting,
  Connected,
  TimedOut,
  Disconnected,
};

enum class TlsClockSeedPolicy : std::uint8_t {
  ForwardOnly,
  ExplicitProvisioningRecovery,
};

constexpr bool tls_clock_seed_may_move_backward(const TlsClockSeedPolicy policy) {
  return policy == TlsClockSeedPolicy::ExplicitProvisioningRecovery;
}

class WifiManager {
public:
  void begin(const config::WifiConfig& configuration, std::uint32_t now_ms,
             std::uint32_t tls_clock_epoch_floor,
             TlsClockSeedPolicy clock_seed_policy = TlsClockSeedPolicy::ForwardOnly,
             std::uint32_t timeout_ms = 30000U);
  void tick(std::uint32_t now_ms);
  void stop();

  WifiConnectionState state() const {
    return state_;
  }
  bool connected() const {
    return state_ == WifiConnectionState::Connected;
  }
  bool tls_clock_ready() const;
  bool advance_tls_clock_floor(std::uint32_t epoch);
  std::uint32_t tls_clock_epoch_floor() const {
    return tls_clock_epoch_floor_;
  }
  std::uint32_t connected_since_ms() const {
    return connected_since_ms_;
  }

private:
  WifiConnectionState state_{WifiConnectionState::Idle};
  std::uint32_t started_ms_{0U};
  std::uint32_t connected_since_ms_{0U};
  std::uint32_t timeout_ms_{30000U};
  std::uint32_t tls_clock_epoch_floor_{0U};
  bool clock_provisioned_{false};
};

} // namespace chainwatcher::net
