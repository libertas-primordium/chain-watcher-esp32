// SPDX-License-Identifier: Apache-2.0
#include "chainwatcher/model/state_engine.hpp"

#include <algorithm>

namespace chainwatcher {
namespace {

[[nodiscard]] Error stale_response(const char* component) {
  return Error::make(ErrorCode::StaleResponse, component,
                     "an older or duplicate asynchronous response was rejected");
}

[[nodiscard]] std::uint8_t evidence_strength(const BlockOriginEvidence evidence) {
  return static_cast<std::uint8_t>(evidence);
}

} // namespace

bool BoundedUpdateMailbox::push_candidate(const CandidateBlock& candidate) {
  if (candidate_) {
    ++coalesced_candidates_;
  }
  candidate_ = candidate;
  return true;
}

std::optional<CandidateBlock> BoundedUpdateMailbox::take_candidate() {
  auto result = candidate_;
  candidate_.reset();
  return result;
}

bool BoundedUpdateMailbox::push_event(const MiningEvent& event) {
  if (event_size_ == events_.size()) {
    ++rejected_events_;
    return false;
  }
  events_[(event_head_ + event_size_) % events_.size()] = event;
  ++event_size_;
  return true;
}

std::optional<MiningEvent> BoundedUpdateMailbox::take_event() {
  if (event_size_ == 0U) {
    return std::nullopt;
  }
  MiningEvent result = events_[event_head_];
  event_head_ = (event_head_ + 1U) % events_.size();
  --event_size_;
  return result;
}

StateEngine::StateEngine(const IMonotonicClock& clock) : clock_(clock) {
  state_.generated_at = clock_.now();
}

Result<void> StateEngine::publish_candidate(const std::uint64_t response_order,
                                            const CandidateBlock& candidate) {
  if (has_candidate_order_ && response_order <= last_candidate_order_) {
    return Result<void>::failure(stale_response("candidate"));
  }
  auto validation = validate_candidate(candidate);
  if (!validation) {
    return validation;
  }
  if (state_.confirmed.valid && candidate.height &&
      candidate.height->value <= state_.confirmed.height.value) {
    return Result<void>::failure(
        Error::make(ErrorCode::InvalidArgument, "candidate",
                    "candidate height is not ahead of the active confirmed tip"));
  }
  BlockClockState next = state_;
  next.candidate = candidate;
  next.candidate.received_at = clock_.now();
  next.candidate.freshness =
      candidate.kind == CandidateKind::None ? Freshness::Missing : Freshness::Fresh;
  commit(next);
  has_candidate_order_ = true;
  last_candidate_order_ = response_order;
  return Result<void>::success();
}

Result<void> StateEngine::publish_confirmed(const std::uint64_t response_order,
                                            const ConfirmedBlock& confirmed) {
  if (has_confirmed_order_ && response_order <= last_confirmed_order_) {
    return Result<void>::failure(stale_response("confirmed"));
  }
  auto validation = validate_confirmed(confirmed);
  if (!validation) {
    return validation;
  }
  if (state_.confirmed.valid && confirmed.valid &&
      confirmed.height.value < state_.confirmed.height.value) {
    return Result<void>::failure(
        Error::make(ErrorCode::StaleResponse, "confirmed",
                    "a lower-height response cannot rewind the active tip"));
  }
  BlockClockState next = state_;
  const bool replaced_at_same_height = next.confirmed.valid && confirmed.valid &&
                                       next.confirmed.height.value == confirmed.height.value &&
                                       next.confirmed.hash != confirmed.hash;
  const bool tip_hash_changed =
      next.confirmed.valid && confirmed.valid && next.confirmed.hash != confirmed.hash;
  const bool parent_discontinuity = next.confirmed.valid && confirmed.valid &&
                                    confirmed.height.value == next.confirmed.height.value + 1U &&
                                    confirmed.parent_hash &&
                                    *confirmed.parent_hash != next.confirmed.hash;
  const bool chain_replacement = next.confirmed.valid && confirmed.valid &&
                                 ((confirmed.height.value < next.confirmed.height.value) ||
                                  replaced_at_same_height || parent_discontinuity);

  next.confirmed = confirmed;
  next.confirmed.received_at = clock_.now();
  next.confirmed.freshness = confirmed.valid ? Freshness::Fresh : Freshness::Missing;
  next.reorg_correction = chain_replacement;

  if (!confirmed.valid) {
    // A hash-bound assessment cannot outlive the confirmed block it describes.
    next.origin = {};
  }
  if (confirmed.valid && next.candidate.height &&
      next.candidate.height->value <= confirmed.height.value) {
    // Preserve last-known-good data but make the delayed candidate visibly stale.
    next.candidate.freshness = Freshness::Stale;
  }
  if (tip_hash_changed && next.origin.valid) {
    if (chain_replacement) {
      next.origin.removed_by_reorg = true;
      next.origin.valid = false;
      next.origin.evidence = BlockOriginEvidence::Unknown;
    } else {
      // Attribution is hash-bound and must never leak onto a newly confirmed tip.
      next.origin = {};
    }
  }
  commit(next);
  has_confirmed_order_ = true;
  last_confirmed_order_ = response_order;
  return Result<void>::success();
}

Result<void> StateEngine::publish_origin(const OriginAssessment& assessment) {
  if (!assessment.valid) {
    return Result<void>::failure(
        Error::make(ErrorCode::InvalidArgument, "origin",
                    "origin assessment must be complete before publication"));
  }
  if (!state_.confirmed.valid || assessment.block_hash != state_.confirmed.hash) {
    return Result<void>::failure(Error::make(
        ErrorCode::StaleResponse, "origin", "origin assessment does not belong to the active tip"));
  }
  if (state_.origin.valid && state_.origin.block_hash == assessment.block_hash &&
      evidence_strength(assessment.evidence) < evidence_strength(state_.origin.evidence)) {
    return Result<void>::failure(Error::make(ErrorCode::StaleResponse, "origin",
                                             "weaker evidence cannot replace stronger evidence"));
  }
  BlockClockState next = state_;
  next.origin = assessment;
  commit(next);
  return Result<void>::success();
}

Result<void> StateEngine::clear_origin_for_active_tip(const BlockHash& block_hash) {
  if (!state_.confirmed.valid || state_.confirmed.hash != block_hash) {
    return Result<void>::failure(Error::make(ErrorCode::StaleResponse, "origin",
                                             "origin removal does not belong to the active tip"));
  }
  if (state_.origin.valid && state_.origin.block_hash == block_hash) {
    BlockClockState next = state_;
    next.origin = {};
    commit(next);
  }
  return Result<void>::success();
}

Result<void> StateEngine::publish_connection(const ConnectionSummary& connection,
                                             const SourceSummary& sources) {
  BlockClockState next = state_;
  next.connection = connection;
  next.sources = sources;
  commit(next);
  return Result<void>::success();
}

Result<void> StateEngine::set_celebration_threshold(const BlockOriginEvidence threshold) {
  if (evidence_strength(threshold) > evidence_strength(BlockOriginEvidence::LocalSubmitAccepted)) {
    return Result<void>::failure(
        Error::make(ErrorCode::InvalidArgument, "origin",
                    "celebration threshold is outside the evidence policy"));
  }
  if (state_.celebration_threshold == threshold) {
    return Result<void>::success();
  }
  BlockClockState next = state_;
  next.celebration_threshold = threshold;
  commit(next);
  return Result<void>::success();
}

bool StateEngine::seen_event(const std::string_view identifier) const {
  for (std::size_t index = 0; index < event_count_; ++index) {
    if (event_ids_[index].view() == identifier) {
      return true;
    }
  }
  return false;
}

bool StateEngine::record_event(const std::string_view event_identifier) {
  if (event_identifier.empty() || event_identifier.size() > 64U || seen_event(event_identifier)) {
    return false;
  }
  (void)event_ids_[next_event_slot_].set(event_identifier);
  next_event_slot_ = (next_event_slot_ + 1U) % event_ids_.size();
  event_count_ = std::min(event_count_ + 1U, event_ids_.size());
  return true;
}

void StateEngine::refresh_freshness(const std::uint64_t candidate_stale_after_ms,
                                    const std::uint64_t confirmed_stale_after_ms) {
  const auto now = clock_.now();
  BlockClockState next = state_;
  if (next.candidate.kind != CandidateKind::None && now.value >= next.candidate.received_at.value &&
      now.value - next.candidate.received_at.value > candidate_stale_after_ms) {
    next.candidate.freshness = Freshness::Stale;
  }
  if (next.confirmed.valid && now.value >= next.confirmed.received_at.value &&
      now.value - next.confirmed.received_at.value > confirmed_stale_after_ms) {
    next.confirmed.freshness = Freshness::Stale;
  }
  if (next.candidate.freshness != state_.candidate.freshness ||
      next.confirmed.freshness != state_.confirmed.freshness) {
    commit(next);
  }
}

void StateEngine::mark_source_failure(const bool work_source, const SourceHealth health,
                                      const std::string_view category) {
  BlockClockState next = state_;
  if (work_source) {
    next.sources.work = health;
    if (next.candidate.kind != CandidateKind::None) {
      next.candidate.freshness = Freshness::Stale;
    }
  } else {
    next.sources.chain = health;
    if (next.confirmed.valid) {
      next.confirmed.freshness = Freshness::Stale;
    }
  }
  (void)next.connection.error_category.set(category);
  commit(next);
}

void StateEngine::commit(BlockClockState next) {
  next.sequence = state_.sequence + 1U;
  next.generated_at = clock_.now();
  state_ = next;
}

} // namespace chainwatcher
