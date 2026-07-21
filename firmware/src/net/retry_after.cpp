// SPDX-License-Identifier: Apache-2.0
#include "chainwatcher/net/retry_after.hpp"

#include <limits>

#include "chainwatcher/config/tls_clock.hpp"

namespace chainwatcher::net {
namespace {

std::string_view trim_optional_whitespace(std::string_view value) {
  while (!value.empty() && (value.front() == ' ' || value.front() == '\t')) {
    value.remove_prefix(1U);
  }
  while (!value.empty() && (value.back() == ' ' || value.back() == '\t')) {
    value.remove_suffix(1U);
  }
  return value;
}

} // namespace

RetryAfterResult parse_retry_after(std::string_view value, const std::uint32_t reference_epoch,
                                   const std::uint32_t maximum_delay_seconds) {
  value = trim_optional_whitespace(value);
  if (value.empty())
    return {};

  bool decimal = true;
  std::uint64_t seconds = 0U;
  for (const char byte : value) {
    if (byte < '0' || byte > '9') {
      decimal = false;
      break;
    }
    const std::uint64_t digit = static_cast<std::uint64_t>(byte - '0');
    if (seconds > (std::numeric_limits<std::uint32_t>::max() - digit) / 10U) {
      return {RetryAfterStatus::OverHorizon, 0U};
    }
    seconds = seconds * 10U + digit;
  }
  if (decimal) {
    if (seconds > maximum_delay_seconds) {
      return {RetryAfterStatus::OverHorizon, 0U};
    }
    return {
        RetryAfterStatus::Accepted,
        static_cast<std::uint32_t>(seconds),
    };
  }

  std::uint32_t requested_epoch = 0U;
  if (!config::parse_http_date(value, requested_epoch)) {
    return {RetryAfterStatus::Malformed, 0U};
  }
  if (reference_epoch == 0U) {
    return {RetryAfterStatus::ReferenceTimeRequired, 0U};
  }
  const std::uint32_t delay =
      requested_epoch <= reference_epoch ? 0U : requested_epoch - reference_epoch;
  if (delay > maximum_delay_seconds) {
    return {RetryAfterStatus::OverHorizon, 0U};
  }
  return {RetryAfterStatus::Accepted, delay};
}

} // namespace chainwatcher::net
