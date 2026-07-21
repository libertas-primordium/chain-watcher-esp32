// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstdint>

#include "chainwatcher/net/device_mempool_client.hpp"

namespace chainwatcher::net {

enum class DeviceRetryClass : std::uint8_t {
  Transient,
  RateLimited,
  Permanent,
};

struct DeviceRetryDecision {
  DeviceRetryClass classification{DeviceRetryClass::Transient};
  std::uint32_t delay_ms{0U};
};

// Calculates a deterministic retry decision. jitter_ms is supplied by the
// caller so the policy can be tested without device randomness.
[[nodiscard]] DeviceRetryDecision
device_retry_decision(DevicePollKind kind, DevicePollError error, std::uint16_t http_status,
                      std::uint8_t consecutive_failures, std::uint32_t retry_after_seconds,
                      std::uint32_t configured_interval_seconds, std::uint32_t jitter_ms);

} // namespace chainwatcher::net
