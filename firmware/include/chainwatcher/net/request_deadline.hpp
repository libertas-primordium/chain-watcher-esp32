// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstdint>

namespace chainwatcher::net {

// Arduino-ESP32 2.0.17 can wait up to 16 seconds for the DNS resolver to
// become idle and another 15 seconds for the lookup. hostByName() exposes no
// caller-supplied timeout, so the enclosing request budget must cover that
// blocking ceiling and be checked immediately when DNS returns.
inline constexpr std::uint32_t kArduinoDnsBlockingCeilingMs = 31'000U;
inline constexpr std::uint32_t kDeviceHttpRequestBudgetMs = 45'000U;
static_assert(kDeviceHttpRequestBudgetMs >= kArduinoDnsBlockingCeilingMs,
              "the total HTTP budget must cover the Arduino DNS blocking ceiling");

class RequestDeadline {
public:
  RequestDeadline(std::uint32_t started_ms, std::uint32_t budget_ms)
      : started_ms_(started_ms), budget_ms_(budget_ms) {}

  [[nodiscard]] bool expired(std::uint32_t now_ms) const;
  [[nodiscard]] std::uint32_t remaining_ms(std::uint32_t now_ms) const;
  [[nodiscard]] std::uint32_t stage_budget_ms(std::uint32_t now_ms,
                                              std::uint32_t preferred_ms) const;

private:
  std::uint32_t started_ms_{0U};
  std::uint32_t budget_ms_{0U};
};

struct PollDelayDecision {
  bool total_expired{false};
  bool inactivity_expired{false};
  std::uint32_t delay_ms{0U};
};

struct TlsStageBudgets {
  std::uint32_t connect_timeout_seconds{0U};
  std::uint32_t handshake_timeout_seconds{0U};

  [[nodiscard]] bool feasible() const {
    return connect_timeout_seconds != 0U && handshake_timeout_seconds != 0U;
  }
};

// WiFiClientSecure exposes TCP and handshake limits in whole seconds even
// though one connect call performs both phases. Its handshake timeout is
// checked only after an mbedTLS socket operation, which can itself consume one
// connect/socket timeout. The returned values therefore guarantee
// 2 * connect + handshake <= the remaining whole-second request budget.
[[nodiscard]] TlsStageBudgets
partition_tls_stage_budgets(std::uint32_t remaining_ms,
                            std::uint32_t preferred_connect_seconds = 5U,
                            std::uint32_t preferred_handshake_seconds = 5U);

// Keeps a cooperative polling delay inside both the single request deadline
// and the inactivity window. All arithmetic intentionally uses unsigned
// subtraction so millis() wraparound remains well-defined.
[[nodiscard]] PollDelayDecision bounded_poll_delay(const RequestDeadline& deadline,
                                                   std::uint32_t now_ms,
                                                   std::uint32_t last_progress_ms,
                                                   std::uint32_t inactivity_timeout_ms,
                                                   std::uint32_t preferred_delay_ms = 1U);

} // namespace chainwatcher::net
