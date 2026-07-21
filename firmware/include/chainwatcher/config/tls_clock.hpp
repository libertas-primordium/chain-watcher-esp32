// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstdint>
#include <string_view>

namespace chainwatcher::config {

inline constexpr std::uint32_t kMinimumPlausibleTlsEpoch = 1700000000U;
inline constexpr std::uint32_t kMaximumPlausibleTlsEpoch = 4102444800U;
inline constexpr std::uint32_t kTlsClockCheckpointSeconds = 6U * 60U * 60U;
inline constexpr std::uint32_t kMaximumAuthenticatedTlsClockLeadSeconds = 7U * 24U * 60U * 60U;

enum class TlsClockPersistenceMode : std::uint8_t {
  RuntimeCheckpoint,
  ImmediateProvisioning,
};

struct TlsClockUpdatePlan {
  bool accepted{false};
  bool advance_runtime{false};
  bool persist{false};
  bool excessive_forward_advance{false};
};

// Tracks an expected wall-clock epoch from one user/provisioning-controlled
// anchor plus monotonic elapsed time. Authenticated source observations never
// mutate this reference, preventing a malicious endpoint from ratcheting its
// own accepted Date value forward on every poll.
class TlsClockReference {
public:
  void reset(std::uint32_t epoch, std::uint32_t monotonic_ms);
  void advance(std::uint32_t monotonic_ms);
  [[nodiscard]] std::uint32_t epoch() const;

private:
  std::uint32_t anchor_epoch_{0U};
  std::uint32_t last_monotonic_ms_{0U};
  std::uint64_t elapsed_ms_{0U};
  bool initialized_{false};
};

bool parse_iso8601_utc(std::string_view value, std::uint32_t& output);
bool parse_http_date(std::string_view value, std::uint32_t& output);
bool is_valid_provisioned_tls_epoch(std::uint32_t proposed, std::uint32_t build_epoch);

// Plans a forward-only update without performing clock or storage I/O.
// Runtime observations advance the live trust floor immediately, while active
// NVS writes are limited to coarse checkpoints. Provisioning must durably
// capture its authenticated probe time before the staged record is promoted.
TlsClockUpdatePlan
plan_tls_clock_update(std::uint32_t authenticated_epoch, std::uint32_t trusted_reference_epoch,
                      std::uint32_t runtime_epoch_floor, std::uint32_t persisted_epoch_floor,
                      std::uint32_t checkpoint_epoch, TlsClockPersistenceMode persistence_mode);

// Never make a proposed trust floor durable when the corresponding live-clock
// advance failed. A floor already present in live time may still be
// checkpointed without repeating that advance.
constexpr bool tls_clock_persistence_allowed(const TlsClockUpdatePlan& plan,
                                             const bool runtime_advance_succeeded) {
  return plan.persist && (!plan.advance_runtime || runtime_advance_succeeded);
}

} // namespace chainwatcher::config
