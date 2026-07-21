// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

#include "chainwatcher/model/types.hpp"
#include "chainwatcher/origin/policy.hpp"
#include "chainwatcher/render/canvas.hpp"
#include "chainwatcher/render/layout.hpp"

namespace chainwatcher {

struct MetricLine {
  std::string text;
  bool populated{false};
};

struct MetricSelection {
  MetricLine primary;
  MetricLine secondary;
  MetricLine tertiary;
};

[[nodiscard]] MetricSelection select_candidate_metrics(const CandidateBlock& candidate);
[[nodiscard]] MetricSelection select_confirmed_metrics(const ConfirmedBlock& confirmed);
[[nodiscard]] std::string serial_two_block_summary(const BlockClockState& state);

class AnimationController {
public:
  void request_new_block(
      const BlockHash& hash, BlockOriginEvidence evidence, std::string_view identity,
      std::uint64_t start_ms,
      BlockOriginEvidence configured_threshold = BlockOriginEvidence::MempoolPoolAttribution);
  void request_reorg(std::uint64_t start_ms);
  void set_reduced_motion(bool reduced) {
    reduced_motion_ = reduced;
  }
  void tick(std::uint64_t now_ms);
  [[nodiscard]] bool active() const {
    return active_;
  }
  [[nodiscard]] CelebrationStyle style() const {
    return style_;
  }
  [[nodiscard]] std::string_view overlay_text() const {
    return overlay_text_;
  }
  [[nodiscard]] std::uint8_t phase() const {
    return phase_;
  }

private:
  BlockHash last_hash_;
  bool has_last_hash_{false};
  BlockOriginEvidence last_evidence_{BlockOriginEvidence::Unknown};
  bool active_{false};
  bool reduced_motion_{false};
  CelebrationStyle style_{CelebrationStyle::OrdinaryNewBlock};
  std::string overlay_text_;
  std::uint64_t start_ms_{0};
  std::uint8_t phase_{0};
};

// Converts immutable state transitions into presentation-only animation
// requests. It never writes back to BlockClockState.
class PresentationStateObserver {
public:
  void observe(const BlockClockState& state, std::uint64_t now_ms, bool reduced_motion,
               AnimationController& animation);
  void reset();

private:
  BlockHash tip_hash_{};
  bool has_tip_{false};
  BlockOriginEvidence tip_evidence_{BlockOriginEvidence::Unknown};
};

class BlockClockRenderer {
public:
  void render(ICanvas& canvas, const BlockClockState& state,
              const AnimationController* animation = nullptr) const;

private:
  void render_header(ICanvas& canvas, const Rect& rectangle, const BlockClockState& state) const;
  void render_candidate(ICanvas& canvas, const Rect& rectangle,
                        const CandidateBlock& candidate) const;
  void render_confirmed(ICanvas& canvas, const Rect& rectangle, const ConfirmedBlock& confirmed,
                        const OriginAssessment& origin,
                        BlockOriginEvidence celebration_threshold) const;
  void render_footer(ICanvas& canvas, const Rect& rectangle, const BlockClockState& state) const;
  void render_raster(ICanvas& canvas, const Rect& rectangle, const LogicalRaster& raster) const;
};

} // namespace chainwatcher
