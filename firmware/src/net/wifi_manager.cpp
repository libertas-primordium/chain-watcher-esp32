#include "chainwatcher/net/wifi_manager.hpp"

#include <Arduino.h>
#include <WiFi.h>

#include <ctime>
#include <sys/time.h>

#include "chainwatcher/config/tls_clock.hpp"

namespace chainwatcher::net {
namespace {

bool seed_clock(const std::uint32_t epoch, const TlsClockSeedPolicy policy) {
  if (epoch < config::kMinimumPlausibleTlsEpoch || epoch > config::kMaximumPlausibleTlsEpoch) {
    return false;
  }
  if (!tls_clock_seed_may_move_backward(policy) &&
      std::time(nullptr) >= static_cast<std::time_t>(epoch)) {
    return true;
  }
  const timeval clock_value{
      static_cast<time_t>(epoch),
      0,
  };
  return settimeofday(&clock_value, nullptr) == 0;
}

} // namespace

void WifiManager::begin(const config::WifiConfig& configuration, std::uint32_t now_ms,
                        std::uint32_t tls_clock_epoch_floor,
                        const TlsClockSeedPolicy clock_seed_policy, std::uint32_t timeout_ms) {
  clock_provisioned_ = seed_clock(tls_clock_epoch_floor, clock_seed_policy);
  tls_clock_epoch_floor_ = clock_provisioned_ ? tls_clock_epoch_floor : 0U;
  const wifi_mode_t mode = WiFi.getMode();
  WiFi.mode((mode == WIFI_MODE_AP || mode == WIFI_MODE_APSTA) ? WIFI_AP_STA : WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.persistent(false);
  WiFi.begin(configuration.ssid, configuration.secret);
  started_ms_ = now_ms;
  connected_since_ms_ = 0U;
  timeout_ms_ = timeout_ms;
  state_ = WifiConnectionState::Connecting;
}

void WifiManager::tick(std::uint32_t now_ms) {
  const wl_status_t status = WiFi.status();
  if (status == WL_CONNECTED) {
    if (state_ != WifiConnectionState::Connected) {
      connected_since_ms_ = now_ms;
    }
    state_ = WifiConnectionState::Connected;
    return;
  }
  if (state_ == WifiConnectionState::Connected) {
    state_ = WifiConnectionState::Disconnected;
    return;
  }
  if (state_ == WifiConnectionState::Connecting &&
      static_cast<std::uint32_t>(now_ms - started_ms_) >= timeout_ms_) {
    state_ = WifiConnectionState::TimedOut;
  }
}

void WifiManager::stop() {
  WiFi.disconnect(false, false);
  state_ = WifiConnectionState::Idle;
  connected_since_ms_ = 0U;
}

bool WifiManager::tls_clock_ready() const {
  return clock_provisioned_ &&
         std::time(nullptr) >= static_cast<std::time_t>(tls_clock_epoch_floor_);
}

bool WifiManager::advance_tls_clock_floor(std::uint32_t epoch) {
  if (epoch <= tls_clock_epoch_floor_)
    return tls_clock_ready();
  if (!seed_clock(epoch, TlsClockSeedPolicy::ForwardOnly))
    return false;
  tls_clock_epoch_floor_ = epoch;
  clock_provisioned_ = true;
  return true;
}

} // namespace chainwatcher::net
