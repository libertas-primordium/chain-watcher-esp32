// SPDX-License-Identifier: Apache-2.0
#include "chainwatcher/net/device_retry.hpp"

#include <algorithm>
#include <cstdint>

namespace chainwatcher::net {
namespace {

constexpr std::uint32_t kMaximumScheduledRetryMs = 86'400'000U;
constexpr std::uint32_t kPermanentRetryMs = 900'000U;
constexpr std::uint32_t kMinimumTipPollMs = 15'000U;
constexpr std::uint32_t kMinimumProjectionPollMs = 60'000U;

DeviceRetryClass classify(DevicePollError error, std::uint16_t http_status) {
  if (error == DevicePollError::RateLimited) {
    return DeviceRetryClass::RateLimited;
  }
  switch (error) {
  case DevicePollError::InvalidConfiguration:
  case DevicePollError::UrlTooLong:
  case DevicePollError::UntrustedResolvedAddress:
  case DevicePollError::ResponseTooLarge:
  case DevicePollError::InvalidResponseHeader:
  case DevicePollError::InvalidRetryAfter:
  case DevicePollError::MalformedJson:
  case DevicePollError::InvalidSchema:
    return DeviceRetryClass::Permanent;
  case DevicePollError::HttpStatus:
    if (http_status >= 400U && http_status < 500U && http_status != 408U && http_status != 429U) {
      return DeviceRetryClass::Permanent;
    }
    return http_status == 429U || http_status == 503U ? DeviceRetryClass::RateLimited
                                                      : DeviceRetryClass::Transient;
  case DevicePollError::None:
  case DevicePollError::WifiUnavailable:
  case DevicePollError::DnsFailed:
  case DevicePollError::TlsVerificationFailed:
  case DevicePollError::TransportFailed:
  case DevicePollError::ResponseTimedOut:
  case DevicePollError::EmptyArray:
  case DevicePollError::TruncatedJson:
  case DevicePollError::InsufficientMemory:
    return DeviceRetryClass::Transient;
  case DevicePollError::RateLimited:
    return DeviceRetryClass::RateLimited;
  }
  return DeviceRetryClass::Permanent;
}

std::uint32_t bounded_seconds_to_ms(std::uint32_t seconds) {
  return static_cast<std::uint32_t>(std::min<std::uint64_t>(
      static_cast<std::uint64_t>(seconds) * 1000ULL, kMaximumScheduledRetryMs));
}

} // namespace

DeviceRetryDecision
device_retry_decision(DevicePollKind kind, DevicePollError error, std::uint16_t http_status,
                      std::uint8_t consecutive_failures, std::uint32_t retry_after_seconds,
                      std::uint32_t configured_interval_seconds, std::uint32_t jitter_ms) {
  DeviceRetryDecision decision;
  decision.classification = classify(error, http_status);
  const std::uint32_t protocol_minimum =
      kind == DevicePollKind::Projection ? kMinimumProjectionPollMs : kMinimumTipPollMs;
  const std::uint32_t nominal =
      std::max(protocol_minimum, bounded_seconds_to_ms(configured_interval_seconds));

  if (decision.classification == DeviceRetryClass::Permanent) {
    decision.delay_ms = error == DevicePollError::InvalidRetryAfter
                            ? kMaximumScheduledRetryMs
                            : std::max(nominal, kPermanentRetryMs);
    return decision;
  }

  const std::uint8_t exponent =
      static_cast<std::uint8_t>(std::min<unsigned int>(consecutive_failures, 6U));
  const std::uint32_t exponential =
      std::min<std::uint32_t>(static_cast<std::uint32_t>(5000U << exponent), 300'000U);
  std::uint32_t requested = std::max(nominal, exponential);
  if (retry_after_seconds != 0U) {
    requested = std::max(requested, bounded_seconds_to_ms(retry_after_seconds));
  }
  const std::uint64_t with_jitter =
      static_cast<std::uint64_t>(requested) + std::min<std::uint32_t>(jitter_ms, 1000U);
  decision.delay_ms =
      static_cast<std::uint32_t>(std::min<std::uint64_t>(with_jitter, kMaximumScheduledRetryMs));
  return decision;
}

} // namespace chainwatcher::net
