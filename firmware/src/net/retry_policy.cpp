// SPDX-License-Identifier: Apache-2.0
#include "chainwatcher/net/retry_policy.hpp"

#include <limits>

#include "chainwatcher/net/retry_after.hpp"

namespace chainwatcher {

RetryClass classify_http_status(const int status) {
  if (status >= 200 && status < 300) {
    return RetryClass::Success;
  }
  if (status == 401 || status == 403) {
    return RetryClass::Authentication;
  }
  if (status == 429 || status == 503) {
    return RetryClass::RateLimited;
  }
  if (status >= 500 || status == 408) {
    return RetryClass::Transient;
  }
  return RetryClass::Incompatible;
}

std::optional<std::uint64_t> parse_retry_after(const std::string_view value,
                                               const std::optional<std::uint64_t> reference_epoch) {
  if (reference_epoch && *reference_epoch > std::numeric_limits<std::uint32_t>::max()) {
    return std::nullopt;
  }
  const auto parsed = net::parse_retry_after(
      value, reference_epoch ? static_cast<std::uint32_t>(*reference_epoch) : 0U);
  return parsed.accepted() ? std::optional<std::uint64_t>{parsed.delay_seconds} : std::nullopt;
}

RetryDecision RetryPolicy::decide(const RetryClass classification,
                                  const std::optional<std::uint64_t> retry_after_seconds) {
  if (classification == RetryClass::Success) {
    return RetryDecision{classification, false, 0U};
  }
  if (classification == RetryClass::Authentication || classification == RetryClass::Incompatible) {
    return RetryDecision{classification, false, 0U};
  }

  constexpr std::uint64_t base_ms = 1'000U;
  constexpr std::uint64_t maximum_backoff_ms = std::uint64_t{15U} * 60U * 1'000U;
  const auto shift = static_cast<std::uint8_t>(attempt_ > 9U ? 9U : attempt_);
  std::uint64_t delay = base_ms << shift;
  if (delay > maximum_backoff_ms) {
    delay = maximum_backoff_ms;
  }
  const auto jitter_bound = static_cast<std::uint32_t>(delay / 5U + 1U);
  delay += random_.uniform(jitter_bound);
  if (delay > maximum_backoff_ms) {
    delay = maximum_backoff_ms;
  }
  if (retry_after_seconds && *retry_after_seconds <= net::kMaximumRetryAfterSeconds) {
    const auto server_delay = *retry_after_seconds * 1'000U;
    if (server_delay > delay) {
      delay = server_delay;
    }
  }
  if (attempt_ < std::numeric_limits<std::uint8_t>::max()) {
    ++attempt_;
  }
  return RetryDecision{classification, true, delay};
}

void RetryPolicy::note_sustained_success() {
  attempt_ = 0U;
}

} // namespace chainwatcher
