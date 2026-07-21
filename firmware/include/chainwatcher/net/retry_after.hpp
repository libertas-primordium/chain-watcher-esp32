// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstdint>
#include <string_view>

namespace chainwatcher::net {

// A millis()-scheduled device delay must remain below the signed half-range.
// The prototype intentionally accepts and honors Retry-After only through a
// documented 24-hour horizon; larger valid values are rejected explicitly and
// are never silently shortened.
inline constexpr std::uint32_t kMaximumRetryAfterSeconds = 86'400U;

enum class RetryAfterStatus : std::uint8_t {
  Missing,
  Accepted,
  Malformed,
  ReferenceTimeRequired,
  OverHorizon,
};

struct RetryAfterResult {
  RetryAfterStatus status{RetryAfterStatus::Missing};
  std::uint32_t delay_seconds{0U};

  [[nodiscard]] bool accepted() const {
    return status == RetryAfterStatus::Accepted;
  }
};

// reference_epoch is required only for the IMF-fixdate form and must come from
// an authenticated HTTP Date or the device's current verified clock floor.
[[nodiscard]] RetryAfterResult
parse_retry_after(std::string_view value, std::uint32_t reference_epoch,
                  std::uint32_t maximum_delay_seconds = kMaximumRetryAfterSeconds);

} // namespace chainwatcher::net
