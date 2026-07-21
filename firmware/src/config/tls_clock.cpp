// SPDX-License-Identifier: Apache-2.0
#include "chainwatcher/config/tls_clock.hpp"

#include <array>
#include <cctype>
#include <cstdint>

namespace chainwatcher::config {
namespace {

bool is_leap_year(int year) {
  return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
}

unsigned int days_in_month(int year, unsigned int month) {
  static constexpr std::array<unsigned int, 12> kMonthLengths{31U, 28U, 31U, 30U, 31U, 30U,
                                                              31U, 31U, 30U, 31U, 30U, 31U};
  if (month == 0U || month > kMonthLengths.size())
    return 0U;
  if (month == 2U && is_leap_year(year))
    return 29U;
  return kMonthLengths[month - 1U];
}

std::int64_t days_since_unix_epoch(int year, unsigned int month, unsigned int day) {
  year -= month <= 2U ? 1 : 0;
  const int era = (year >= 0 ? year : year - 399) / 400;
  const auto year_of_era = static_cast<unsigned int>(year - era * 400);
  const int shifted_month = static_cast<int>(month) + (month > 2U ? -3 : 9);
  const auto day_of_year = (153U * static_cast<unsigned int>(shifted_month) + 2U) / 5U + day - 1U;
  const auto day_of_era = year_of_era * 365U + year_of_era / 4U - year_of_era / 100U + day_of_year;
  return static_cast<std::int64_t>(era) * 146097LL + static_cast<std::int64_t>(day_of_era) -
         719468LL;
}

bool decimal(std::string_view value, std::size_t offset, std::size_t count, unsigned int& output) {
  if (offset + count > value.size() || count == 0U)
    return false;
  output = 0U;
  for (std::size_t index = 0U; index < count; ++index) {
    const char byte = value[offset + index];
    if (byte < '0' || byte > '9')
      return false;
    output = output * 10U + static_cast<unsigned int>(byte - '0');
  }
  return true;
}

bool to_epoch(int year, unsigned int month, unsigned int day, unsigned int hour,
              unsigned int minute, unsigned int second, std::uint32_t& output) {
  if (year < 1970 || year > 2100 || day == 0U || day > days_in_month(year, month) || hour > 23U ||
      minute > 59U || second > 59U) {
    return false;
  }
  const std::int64_t epoch =
      days_since_unix_epoch(year, month, day) * 86400LL + static_cast<std::int64_t>(hour) * 3600LL +
      static_cast<std::int64_t>(minute) * 60LL + static_cast<std::int64_t>(second);
  if (epoch < 0LL || epoch > static_cast<std::int64_t>(kMaximumPlausibleTlsEpoch)) {
    return false;
  }
  output = static_cast<std::uint32_t>(epoch);
  return true;
}

unsigned int month_number(std::string_view abbreviation) {
  static constexpr std::array<std::string_view, 12> kMonths{
      "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
  for (std::size_t index = 0U; index < kMonths.size(); ++index) {
    if (abbreviation == kMonths[index]) {
      return static_cast<unsigned int>(index + 1U);
    }
  }
  return 0U;
}

} // namespace

bool parse_iso8601_utc(std::string_view value, std::uint32_t& output) {
  if (value.size() != 20U || value[4] != '-' || value[7] != '-' || value[10] != 'T' ||
      value[13] != ':' || value[16] != ':' || value[19] != 'Z') {
    return false;
  }
  unsigned int year = 0U;
  unsigned int month = 0U;
  unsigned int day = 0U;
  unsigned int hour = 0U;
  unsigned int minute = 0U;
  unsigned int second = 0U;
  if (!decimal(value, 0U, 4U, year) || !decimal(value, 5U, 2U, month) ||
      !decimal(value, 8U, 2U, day) || !decimal(value, 11U, 2U, hour) ||
      !decimal(value, 14U, 2U, minute) || !decimal(value, 17U, 2U, second)) {
    return false;
  }
  return to_epoch(static_cast<int>(year), month, day, hour, minute, second, output);
}

bool parse_http_date(std::string_view value, std::uint32_t& output) {
  // IMF-fixdate from RFC 9110, for example:
  // Sun, 20 Jul 2026 21:05:01 GMT
  if (value.size() != 29U || value[3] != ',' || value[4] != ' ' || value[7] != ' ' ||
      value[11] != ' ' || value[16] != ' ' || value[19] != ':' || value[22] != ':' ||
      value[25] != ' ' || value.substr(26U) != "GMT") {
    return false;
  }
  unsigned int day = 0U;
  unsigned int year = 0U;
  unsigned int hour = 0U;
  unsigned int minute = 0U;
  unsigned int second = 0U;
  const unsigned int month = month_number(value.substr(8U, 3U));
  if (month == 0U || !decimal(value, 5U, 2U, day) || !decimal(value, 12U, 4U, year) ||
      !decimal(value, 17U, 2U, hour) || !decimal(value, 20U, 2U, minute) ||
      !decimal(value, 23U, 2U, second)) {
    return false;
  }
  return to_epoch(static_cast<int>(year), month, day, hour, minute, second, output);
}

bool is_valid_provisioned_tls_epoch(std::uint32_t proposed, std::uint32_t build_epoch) {
  return build_epoch >= kMinimumPlausibleTlsEpoch && proposed >= build_epoch &&
         proposed <= kMaximumPlausibleTlsEpoch;
}

void TlsClockReference::reset(const std::uint32_t epoch, const std::uint32_t monotonic_ms) {
  anchor_epoch_ = epoch;
  last_monotonic_ms_ = monotonic_ms;
  elapsed_ms_ = 0U;
  initialized_ = epoch >= kMinimumPlausibleTlsEpoch && epoch <= kMaximumPlausibleTlsEpoch;
}

void TlsClockReference::advance(const std::uint32_t monotonic_ms) {
  if (!initialized_)
    return;
  elapsed_ms_ += static_cast<std::uint32_t>(monotonic_ms - last_monotonic_ms_);
  last_monotonic_ms_ = monotonic_ms;
}

std::uint32_t TlsClockReference::epoch() const {
  if (!initialized_)
    return 0U;
  const std::uint64_t expected = static_cast<std::uint64_t>(anchor_epoch_) + elapsed_ms_ / 1000U;
  return expected > kMaximumPlausibleTlsEpoch ? kMaximumPlausibleTlsEpoch
                                              : static_cast<std::uint32_t>(expected);
}

TlsClockUpdatePlan
plan_tls_clock_update(std::uint32_t authenticated_epoch, std::uint32_t trusted_reference_epoch,
                      std::uint32_t runtime_epoch_floor, std::uint32_t persisted_epoch_floor,
                      std::uint32_t checkpoint_epoch, TlsClockPersistenceMode persistence_mode) {
  TlsClockUpdatePlan plan{};
  if (authenticated_epoch < kMinimumPlausibleTlsEpoch ||
      authenticated_epoch > kMaximumPlausibleTlsEpoch) {
    return plan;
  }
  if (trusted_reference_epoch < kMinimumPlausibleTlsEpoch ||
      trusted_reference_epoch > kMaximumPlausibleTlsEpoch ||
      (authenticated_epoch > trusted_reference_epoch &&
       authenticated_epoch - trusted_reference_epoch > kMaximumAuthenticatedTlsClockLeadSeconds)) {
    plan.excessive_forward_advance = trusted_reference_epoch >= kMinimumPlausibleTlsEpoch &&
                                     trusted_reference_epoch <= kMaximumPlausibleTlsEpoch &&
                                     authenticated_epoch > trusted_reference_epoch;
    return plan;
  }

  plan.accepted = true;
  plan.advance_runtime = authenticated_epoch > runtime_epoch_floor;
  if (authenticated_epoch <= persisted_epoch_floor)
    return plan;

  if (persistence_mode == TlsClockPersistenceMode::ImmediateProvisioning) {
    plan.persist = true;
    return plan;
  }

  const std::uint32_t checkpoint_floor =
      checkpoint_epoch > persisted_epoch_floor ? checkpoint_epoch : persisted_epoch_floor;
  plan.persist = authenticated_epoch > checkpoint_floor &&
                 authenticated_epoch - checkpoint_floor >= kTlsClockCheckpointSeconds;
  return plan;
}

} // namespace chainwatcher::config
