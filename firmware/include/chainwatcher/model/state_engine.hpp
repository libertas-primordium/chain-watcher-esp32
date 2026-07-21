// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

#include "chainwatcher/model/types.hpp"

namespace chainwatcher {

class IMonotonicClock {
public:
  [[nodiscard]] virtual MonotonicMillis now() const = 0;
  virtual ~IMonotonicClock() = default;
};

class FakeMonotonicClock final : public IMonotonicClock {
public:
  [[nodiscard]] MonotonicMillis now() const override {
    return MonotonicMillis{now_ms_};
  }
  void set(const std::uint64_t value) {
    now_ms_ = value;
  }
  void advance(const std::uint64_t value) {
    now_ms_ += value;
  }

private:
  std::uint64_t now_ms_{0};
};

struct MiningEvent {
  BoundedText<64> identifier;
  BlockHash block_hash;
  BlockOriginEvidence evidence{BlockOriginEvidence::Unknown};
};

// Replaceable candidate updates coalesce; mining/new-block events never overwrite one another.
class BoundedUpdateMailbox {
public:
  [[nodiscard]] bool push_candidate(const CandidateBlock& candidate);
  [[nodiscard]] std::optional<CandidateBlock> take_candidate();
  [[nodiscard]] bool push_event(const MiningEvent& event);
  [[nodiscard]] std::optional<MiningEvent> take_event();
  [[nodiscard]] std::size_t event_depth() const {
    return event_size_;
  }
  [[nodiscard]] std::uint32_t rejected_event_count() const {
    return rejected_events_;
  }
  [[nodiscard]] std::uint32_t coalesced_candidate_count() const {
    return coalesced_candidates_;
  }

private:
  static constexpr std::size_t kEventCapacity = 8U;
  std::optional<CandidateBlock> candidate_;
  std::array<MiningEvent, kEventCapacity> events_{};
  std::size_t event_head_{0};
  std::size_t event_size_{0};
  std::uint32_t rejected_events_{0};
  std::uint32_t coalesced_candidates_{0};
};

class StateEngine {
public:
  explicit StateEngine(const IMonotonicClock& clock);

  [[nodiscard]] const BlockClockState& snapshot() const {
    return state_;
  }
  [[nodiscard]] Result<void> publish_candidate(std::uint64_t response_order,
                                               const CandidateBlock& candidate);
  [[nodiscard]] Result<void> publish_confirmed(std::uint64_t response_order,
                                               const ConfirmedBlock& confirmed);
  [[nodiscard]] Result<void> publish_origin(const OriginAssessment& assessment);
  [[nodiscard]] Result<void> clear_origin_for_active_tip(const BlockHash& block_hash);
  [[nodiscard]] Result<void> publish_connection(const ConnectionSummary& connection,
                                                const SourceSummary& sources);
  [[nodiscard]] Result<void> set_celebration_threshold(BlockOriginEvidence threshold);
  [[nodiscard]] bool record_event(std::string_view event_identifier);
  void refresh_freshness(std::uint64_t candidate_stale_after_ms,
                         std::uint64_t confirmed_stale_after_ms);
  void mark_source_failure(bool work_source, SourceHealth health, std::string_view category);

private:
  void commit(BlockClockState next);
  [[nodiscard]] bool seen_event(std::string_view identifier) const;

  static constexpr std::size_t kRememberedEvents = 16U;
  const IMonotonicClock& clock_;
  BlockClockState state_{};
  std::uint64_t last_candidate_order_{0};
  std::uint64_t last_confirmed_order_{0};
  bool has_candidate_order_{false};
  bool has_confirmed_order_{false};
  std::array<BoundedText<64>, kRememberedEvents> event_ids_{};
  std::size_t event_count_{0};
  std::size_t next_event_slot_{0};
};

} // namespace chainwatcher
