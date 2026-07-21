// SPDX-License-Identifier: Apache-2.0
#include "chainwatcher/net/request_deadline.hpp"

#include <algorithm>

namespace chainwatcher::net {

bool RequestDeadline::expired(const std::uint32_t now_ms) const {
  return static_cast<std::uint32_t>(now_ms - started_ms_) >= budget_ms_;
}

std::uint32_t RequestDeadline::remaining_ms(const std::uint32_t now_ms) const {
  const std::uint32_t elapsed = static_cast<std::uint32_t>(now_ms - started_ms_);
  return elapsed >= budget_ms_ ? 0U : budget_ms_ - elapsed;
}

std::uint32_t RequestDeadline::stage_budget_ms(const std::uint32_t now_ms,
                                               const std::uint32_t preferred_ms) const {
  return std::min(remaining_ms(now_ms), preferred_ms);
}

TlsStageBudgets partition_tls_stage_budgets(const std::uint32_t remaining_ms,
                                            const std::uint32_t preferred_connect_seconds,
                                            const std::uint32_t preferred_handshake_seconds) {
  const std::uint32_t available_seconds = remaining_ms / 1000U;
  if (available_seconds < 3U || preferred_connect_seconds == 0U ||
      preferred_handshake_seconds == 0U) {
    return {};
  }
  const std::uint32_t connect_seconds =
      std::min(preferred_connect_seconds, std::max<std::uint32_t>(1U, available_seconds / 3U));
  const std::uint32_t handshake_seconds =
      std::min(preferred_handshake_seconds, available_seconds - (2U * connect_seconds));
  if (handshake_seconds == 0U)
    return {};
  return {connect_seconds, handshake_seconds};
}

PollDelayDecision bounded_poll_delay(const RequestDeadline& deadline, const std::uint32_t now_ms,
                                     const std::uint32_t last_progress_ms,
                                     const std::uint32_t inactivity_timeout_ms,
                                     const std::uint32_t preferred_delay_ms) {
  PollDelayDecision decision;
  const std::uint32_t total_remaining = deadline.remaining_ms(now_ms);
  if (total_remaining == 0U) {
    decision.total_expired = true;
    return decision;
  }
  const std::uint32_t inactive_for = static_cast<std::uint32_t>(now_ms - last_progress_ms);
  if (inactive_for >= inactivity_timeout_ms) {
    decision.inactivity_expired = true;
    return decision;
  }
  const std::uint32_t inactivity_remaining = inactivity_timeout_ms - inactive_for;
  decision.delay_ms = std::min(std::min(total_remaining, inactivity_remaining), preferred_delay_ms);
  return decision;
}

} // namespace chainwatcher::net
