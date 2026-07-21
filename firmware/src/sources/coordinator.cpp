// SPDX-License-Identifier: Apache-2.0
#include "chainwatcher/sources/coordinator.hpp"

namespace chainwatcher {

Result<void> SourceCoordinator::poll_chain(const std::uint64_t response_order) {
  const auto confirmed = chain_.fetch_tip();
  if (!confirmed) {
    state_engine_.mark_source_failure(false, chain_.health(), confirmed.error().stage);
    return Result<void>::failure(confirmed.error());
  }
  auto published = state_engine_.publish_confirmed(response_order, confirmed.value());
  if (!published) {
    return published;
  }
  if (origin_detector_ != nullptr) {
    const auto assessment = origin_detector_->evaluate(confirmed.value());
    if (assessment.valid) {
      const auto origin_result = state_engine_.publish_origin(assessment);
      if (!origin_result) {
        return origin_result;
      }
    } else if (state_engine_.snapshot().origin.valid &&
               state_engine_.snapshot().origin.evidence ==
                   BlockOriginEvidence::MempoolPoolAttribution) {
      const auto clear_result = state_engine_.clear_origin_for_active_tip(confirmed.value().hash);
      if (!clear_result) {
        return clear_result;
      }
    }
  }
  return Result<void>::success();
}

Result<void> SourceCoordinator::poll_work(const std::uint64_t response_order) {
  const auto& current = state_engine_.snapshot();
  const auto candidate =
      work_.fetch_candidate(current.confirmed.valid ? &current.confirmed : nullptr);
  if (!candidate) {
    state_engine_.mark_source_failure(true, work_.health(), candidate.error().stage);
    return Result<void>::failure(candidate.error());
  }
  return state_engine_.publish_candidate(response_order, candidate.value());
}

Result<void> SourceCoordinator::poll_once(const std::uint64_t chain_response_order,
                                          const std::uint64_t work_response_order) {
  auto chain = poll_chain(chain_response_order);
  // The two sources are independent. A chain failure must not prevent work recovery.
  auto work = poll_work(work_response_order);
  if (!chain) {
    return chain;
  }
  return work;
}

void SourceCoordinator::stop() {
  work_.stop();
  chain_.stop();
}

} // namespace chainwatcher
