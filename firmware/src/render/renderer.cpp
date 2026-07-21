// SPDX-License-Identifier: Apache-2.0
#include "chainwatcher/render/renderer.hpp"

#include <algorithm>
#include <iomanip>
#include <sstream>

namespace chainwatcher {
namespace {

constexpr Color kBackground{10, 14, 21};
constexpr Color kPanel{20, 28, 39};
constexpr Color kBorder{63, 78, 96};
constexpr Color kPrimary{239, 185, 52};
constexpr Color kConfirmed{79, 191, 137};
constexpr Color kText{235, 240, 246};
constexpr Color kMuted{150, 164, 181};
constexpr Color kStale{226, 100, 84};
constexpr Color kOverlay{43, 57, 76};
constexpr std::array<Color, 8> kBandColors = {
    Color{43, 89, 121},  Color{42, 111, 136}, Color{48, 133, 141}, Color{75, 153, 126},
    Color{119, 169, 99}, Color{171, 177, 77}, Color{213, 165, 62}, Color{239, 132, 55},
};

[[nodiscard]] std::string format_percent(const std::uint64_t numerator,
                                         const std::uint64_t denominator) {
  if (denominator == 0U) {
    return {};
  }
  const auto tenths = std::min<std::uint64_t>(1000U, numerator * 1000U / denominator);
  return std::to_string(tenths / 10U) + "." + std::to_string(tenths % 10U) + "% FULL";
}

[[nodiscard]] std::string truncate(const std::string_view value, const std::size_t maximum) {
  if (value.size() <= maximum) {
    return std::string(value);
  }
  if (maximum < 2U) {
    return std::string(value.substr(0U, maximum));
  }
  return std::string(value.substr(0U, maximum - 1U)) + "~";
}

void draw_centered(ICanvas& canvas, const Rect& rectangle, const std::string_view text,
                   const int size, const Color color, const int baseline_offset) {
  const auto measured = canvas.measure_text(text, size);
  const int x = rectangle.x + std::max(0, (rectangle.width - measured.width) / 2);
  canvas.draw_text(x, rectangle.y + baseline_offset, text, size, color);
}

[[nodiscard]] std::string health_label(const SourceHealth health) {
  switch (health) {
  case SourceHealth::Disabled:
    return "OFF";
  case SourceHealth::Connecting:
    return "CONNECTING";
  case SourceHealth::Healthy:
    return "ONLINE";
  case SourceHealth::Stale:
    return "STALE";
  case SourceHealth::RateLimited:
    return "RATE LIMITED";
  case SourceHealth::Failed:
    return "ERROR";
  case SourceHealth::Unsupported:
    return "UNSUPPORTED";
  }
  return "OFF";
}

[[nodiscard]] std::string freshness_label(const Freshness freshness) {
  switch (freshness) {
  case Freshness::Missing:
    return "missing";
  case Freshness::Fresh:
    return "fresh";
  case Freshness::Stale:
    return "stale";
  }
  return "missing";
}

} // namespace

MetricSelection select_candidate_metrics(const CandidateBlock& candidate) {
  MetricSelection selection;
  if (candidate.capabilities.has(Capability::Fullness) && candidate.virtual_size) {
    selection.primary = {format_percent(candidate.virtual_size->value, kMaximumBlockVBytes), true};
  } else if (candidate.capabilities.has(Capability::TotalFees) && candidate.total_fees) {
    selection.primary = {std::to_string(candidate.total_fees->value) + " SAT FEES", true};
  } else if (candidate.kind == CandidateKind::StratumJob) {
    selection.primary = {"PASSIVE WORK", true};
  }
  if (candidate.capabilities.has(Capability::TransactionCount) && candidate.transaction_count) {
    selection.secondary = {std::to_string(candidate.transaction_count->value) + " TX", true};
  }
  if (candidate.capabilities.has(Capability::MedianFeeRate) && candidate.median_fee_rate) {
    selection.tertiary = {candidate.median_fee_rate->format_one_decimal() + " sat/vB median", true};
  } else if (candidate.capabilities.has(Capability::JobAge)) {
    selection.tertiary = {"POOL JOB AGE", true};
  }
  return selection;
}

MetricSelection select_confirmed_metrics(const ConfirmedBlock& confirmed) {
  MetricSelection selection;
  if (confirmed.capabilities.has(Capability::Weight) && confirmed.weight) {
    selection.primary = {format_percent(confirmed.weight->value, kMaximumBlockWeight), true};
  }
  if (confirmed.capabilities.has(Capability::TransactionCount) && confirmed.transaction_count) {
    selection.secondary = {std::to_string(confirmed.transaction_count->value) + " TX", true};
  }
  if (confirmed.capabilities.has(Capability::MedianFeeRate) && confirmed.median_fee_rate) {
    selection.tertiary = {confirmed.median_fee_rate->format_one_decimal() + " sat/vB median", true};
  } else if (confirmed.capabilities.has(Capability::TotalFees) && confirmed.total_fees) {
    selection.tertiary = {std::to_string(confirmed.total_fees->value) + " SAT FEES", true};
  }
  return selection;
}

std::string serial_two_block_summary(const BlockClockState& state) {
  std::ostringstream output;
  output << "seq=" << state.sequence << " candidate=" << candidate_source_label(state.candidate);
  if (state.candidate.height) {
    output << "#" << state.candidate.height->value;
  }
  output << "[" << freshness_label(state.candidate.freshness) << "] confirmed=";
  if (state.confirmed.valid) {
    output << "#" << state.confirmed.height.value << ":"
           << state.confirmed.hash.to_hex().substr(0U, 12U);
  } else {
    output << "missing";
  }
  output << "[" << freshness_label(state.confirmed.freshness)
         << "] source=" << health_label(state.sources.chain);
  if (state.origin.valid) {
    output << " origin="
           << origin_presentation(state.origin.evidence, state.origin.identity.view(),
                                  state.celebration_threshold)
                  .badge;
  }
  return output.str();
}

void AnimationController::request_new_block(const BlockHash& hash,
                                            const BlockOriginEvidence evidence,
                                            const std::string_view identity,
                                            const std::uint64_t start_ms,
                                            const BlockOriginEvidence configured_threshold) {
  if (has_last_hash_ && last_hash_ == hash &&
      static_cast<std::uint8_t>(evidence) <= static_cast<std::uint8_t>(last_evidence_)) {
    return;
  }
  last_hash_ = hash;
  has_last_hash_ = true;
  last_evidence_ = evidence;
  const auto presentation = origin_presentation(evidence, identity, configured_threshold);
  style_ = presentation.style;
  overlay_text_ = presentation.badge.empty() ? "NEW BLOCK" : presentation.badge;
  start_ms_ = start_ms;
  phase_ = 0U;
  active_ = true;
}

void AnimationController::request_reorg(const std::uint64_t start_ms) {
  style_ = CelebrationStyle::ReorgCorrection;
  overlay_text_ = "CHAIN REORGANIZED";
  start_ms_ = start_ms;
  phase_ = 0U;
  active_ = true;
}

void AnimationController::tick(const std::uint64_t now_ms) {
  if (!active_ || now_ms < start_ms_) {
    return;
  }
  const auto elapsed = now_ms - start_ms_;
  const std::uint64_t phase_duration = reduced_motion_ ? 100U : 350U;
  const std::uint64_t total_duration = reduced_motion_ ? 300U : 1'400U;
  phase_ = static_cast<std::uint8_t>(std::min<std::uint64_t>(3U, elapsed / phase_duration));
  if (elapsed >= total_duration) {
    active_ = false;
  }
}

void PresentationStateObserver::observe(const BlockClockState& state, const std::uint64_t now_ms,
                                        const bool reduced_motion, AnimationController& animation) {
  animation.set_reduced_motion(reduced_motion);
  if (!state.confirmed.valid) {
    return;
  }
  const bool origin_matches = state.origin.valid && state.origin.block_hash == state.confirmed.hash;
  const BlockOriginEvidence evidence =
      origin_matches ? state.origin.evidence : BlockOriginEvidence::Unknown;
  const std::string_view identity =
      origin_matches ? state.origin.identity.view() : std::string_view{};
  if (!has_tip_) {
    tip_hash_ = state.confirmed.hash;
    tip_evidence_ = evidence;
    has_tip_ = true;
    return;
  }
  if (tip_hash_ != state.confirmed.hash) {
    tip_hash_ = state.confirmed.hash;
    tip_evidence_ = evidence;
    if (state.reorg_correction) {
      animation.request_reorg(now_ms);
    } else {
      animation.request_new_block(state.confirmed.hash, evidence, identity, now_ms,
                                  state.celebration_threshold);
    }
    return;
  }
  if (static_cast<std::uint8_t>(evidence) > static_cast<std::uint8_t>(tip_evidence_)) {
    animation.request_new_block(state.confirmed.hash, evidence, identity, now_ms,
                                state.celebration_threshold);
  }
  tip_evidence_ = evidence;
}

void PresentationStateObserver::reset() {
  tip_hash_ = {};
  has_tip_ = false;
  tip_evidence_ = BlockOriginEvidence::Unknown;
}

void BlockClockRenderer::render(ICanvas& canvas, const BlockClockState& state,
                                const AnimationController* animation) const {
  canvas.fill_rect(Rect{0, 0, canvas.width(), canvas.height()}, kBackground);
  const auto layout = calculate_layout(canvas.width(), canvas.height());
  render_header(canvas, layout.header, state);
  render_candidate(canvas, layout.candidate, state.candidate);
  render_confirmed(canvas, layout.confirmed, state.confirmed, state.origin,
                   state.celebration_threshold);
  render_footer(canvas, layout.footer, state);
  if (animation != nullptr && animation->active()) {
    Color accent = kPrimary;
    Color background = kOverlay;
    int stroke_width = 2;
    switch (animation->style()) {
    case CelebrationStyle::OrdinaryNewBlock:
      break;
    case CelebrationStyle::SubtleAttribution:
      accent = kConfirmed;
      background = Color{25, 65, 55};
      break;
    case CelebrationStyle::ProvisionalAnnouncement:
      accent = Color{244, 151, 58};
      background = Color{73, 48, 27};
      stroke_width = 3;
      break;
    case CelebrationStyle::FullVerified:
      accent = Color{116, 224, 153};
      background = Color{25, 82, 58};
      stroke_width = 5;
      break;
    case CelebrationStyle::ReorgCorrection:
      accent = kStale;
      background = Color{74, 36, 37};
      stroke_width = 4;
      break;
    }
    const int inset = 6 + animation->phase() * 2;
    Rect overlay{layout.overlay.x + inset, layout.overlay.y + inset,
                 layout.overlay.width - inset * 2, layout.overlay.height - inset * 2};
    if (animation->style() == CelebrationStyle::SubtleAttribution) {
      const int banner_height = std::max(28, std::min(40, layout.confirmed.height / 4));
      overlay = Rect{layout.confirmed.x + inset,
                     layout.confirmed.y + layout.confirmed.height - banner_height - inset,
                     layout.confirmed.width - inset * 2, banner_height};
    }
    canvas.fill_rect(overlay, background);
    canvas.stroke_rect(overlay, accent, stroke_width);
    const int text_size = animation->style() == CelebrationStyle::SubtleAttribution
                              ? std::max(9, std::min(12, canvas.width() / 28))
                              : std::max(15, canvas.height() / 14);
    draw_centered(canvas, overlay, truncate(animation->overlay_text(), 26U), text_size, kText,
                  overlay.height / 2 + text_size / 3);
  }
}

void BlockClockRenderer::render_header(ICanvas& canvas, const Rect& rectangle,
                                       const BlockClockState& state) const {
  canvas.fill_rect(rectangle, Color{14, 21, 31});
  const int text_size = std::max(10, std::min(rectangle.height / 2, canvas.width() / 24));
  canvas.draw_text(8, rectangle.y + rectangle.height * 2 / 3, "CHAIN WATCHER", text_size, kText);
  std::string height = state.confirmed.valid ? "TIP " + std::to_string(state.confirmed.height.value)
                                             : "WAITING FOR TIP";
  const auto measured = canvas.measure_text(height, text_size);
  canvas.draw_text(rectangle.width - measured.width - 8, rectangle.y + rectangle.height * 2 / 3,
                   height, text_size, kMuted);
}

void BlockClockRenderer::render_candidate(ICanvas& canvas, const Rect& rectangle,
                                          const CandidateBlock& candidate) const {
  canvas.fill_rect(rectangle, kPanel);
  canvas.stroke_rect(rectangle, candidate.freshness == Freshness::Stale ? kStale : kPrimary, 2);
  canvas.push_clip(rectangle);
  canvas.draw_text(rectangle.x + 8, rectangle.y + 18, candidate_source_label(candidate), 12,
                   candidate.freshness == Freshness::Stale ? kStale : kPrimary);
  if (candidate.freshness == Freshness::Stale) {
    const auto size = canvas.measure_text("STALE", 11);
    canvas.draw_text(rectangle.x + rectangle.width - size.width - 8, rectangle.y + 18, "STALE", 11,
                     kStale);
  }
  const std::string height = candidate.height ? std::to_string(candidate.height->value) : "--";
  draw_centered(canvas, rectangle, height, std::max(22, rectangle.height / 7), kText,
                std::max(46, rectangle.height / 4));

  const int raster_offset = std::max(54, rectangle.height / 3);
  const int raster_height =
      std::max(24, std::min(rectangle.height / 3, rectangle.height - raster_offset - 30));
  const Rect raster{rectangle.x + 12, rectangle.y + raster_offset, rectangle.width - 24,
                    raster_height};
  render_raster(canvas, raster, candidate.raster);
  const auto metrics = select_candidate_metrics(candidate);
  int baseline = raster.y + raster.height + 18;
  for (const auto* line : {&metrics.primary, &metrics.secondary, &metrics.tertiary}) {
    if (line->populated && baseline < rectangle.y + rectangle.height - 4) {
      draw_centered(canvas, rectangle, truncate(line->text, 28U), 11, kText,
                    baseline - rectangle.y);
      baseline += 15;
    }
  }
  canvas.pop_clip();
}

void BlockClockRenderer::render_confirmed(ICanvas& canvas, const Rect& rectangle,
                                          const ConfirmedBlock& confirmed,
                                          const OriginAssessment& origin,
                                          const BlockOriginEvidence celebration_threshold) const {
  canvas.fill_rect(rectangle, kPanel);
  canvas.stroke_rect(rectangle, confirmed.freshness == Freshness::Stale ? kStale : kConfirmed,
                     origin.valid ? 4 : 2);
  canvas.push_clip(rectangle);
  canvas.draw_text(rectangle.x + 8, rectangle.y + 18, "LATEST CONFIRMED", 12,
                   confirmed.freshness == Freshness::Stale ? kStale : kConfirmed);
  if (confirmed.freshness == Freshness::Stale) {
    const auto size = canvas.measure_text("STALE", 11);
    canvas.draw_text(rectangle.x + rectangle.width - size.width - 8, rectangle.y + 18, "STALE", 11,
                     kStale);
  }
  const std::string height = confirmed.valid ? std::to_string(confirmed.height.value) : "--";
  draw_centered(canvas, rectangle, height, std::max(22, rectangle.height / 7), kText,
                std::max(46, rectangle.height / 4));
  const int raster_offset = std::max(54, rectangle.height / 3);
  const int raster_height =
      std::max(24, std::min(rectangle.height / 3, rectangle.height - raster_offset - 30));
  const Rect raster{rectangle.x + 12, rectangle.y + raster_offset, rectangle.width - 24,
                    raster_height};
  render_raster(canvas, raster, confirmed.raster);
  const auto metrics = select_confirmed_metrics(confirmed);
  int baseline = raster.y + raster.height + 18;
  for (const auto* line : {&metrics.primary, &metrics.secondary, &metrics.tertiary}) {
    if (line->populated && baseline < rectangle.y + rectangle.height - 4) {
      draw_centered(canvas, rectangle, truncate(line->text, 28U), 11, kText,
                    baseline - rectangle.y);
      baseline += 15;
    }
  }
  if (origin.valid) {
    const auto presentation =
        origin_presentation(origin.evidence, origin.identity.view(), celebration_threshold);
    if (!presentation.badge.empty()) {
      draw_centered(canvas, rectangle, truncate(presentation.badge, 26U), 9, kPrimary,
                    rectangle.height - 6);
    }
  }
  canvas.pop_clip();
}

void BlockClockRenderer::render_footer(ICanvas& canvas, const Rect& rectangle,
                                       const BlockClockState& state) const {
  canvas.fill_rect(rectangle, Color{14, 21, 31});
  const std::string status =
      "WORK " + health_label(state.sources.work) + " | CHAIN " + health_label(state.sources.chain);
  canvas.draw_text(8, rectangle.y + rectangle.height * 2 / 3, truncate(status, 42U),
                   std::max(9, rectangle.height / 2), kMuted);
  if (!state.connection.error_category.empty()) {
    const std::string error = "ERROR " + truncate(state.connection.error_category.view(), 18U);
    const auto measured = canvas.measure_text(error, std::max(9, rectangle.height / 2));
    canvas.draw_text(rectangle.width - measured.width - 8, rectangle.y + rectangle.height * 2 / 3,
                     error, std::max(9, rectangle.height / 2), kStale);
  }
}

void BlockClockRenderer::render_raster(ICanvas& canvas, const Rect& rectangle,
                                       const LogicalRaster& raster) const {
  canvas.stroke_rect(rectangle, kBorder, 1);
  const int gap = 1;
  const int column_count = static_cast<int>(kRasterColumns);
  const int row_count = static_cast<int>(kRasterRows);
  const int cell_width = std::max(1, (rectangle.width - gap * (column_count + 1)) / column_count);
  const int cell_height = std::max(1, (rectangle.height - gap * (row_count + 1)) / row_count);
  for (std::size_t row = 0; row < kRasterRows; ++row) {
    for (std::size_t column = 0; column < kRasterColumns; ++column) {
      const std::size_t logical_index = (kRasterRows - 1U - row) * kRasterColumns + column;
      const auto band = raster.cells[logical_index];
      if (band == 0U) {
        continue;
      }
      const Color color =
          raster.kind == RasterKind::GenericPoolWork
              ? ((row + column) % 2U == 0U ? kPrimary : kBorder)
              : kBandColors[std::min<std::size_t>(band - 1U, kBandColors.size() - 1U)];
      canvas.fill_rect(Rect{rectangle.x + gap + static_cast<int>(column) * (cell_width + gap),
                            rectangle.y + gap + static_cast<int>(row) * (cell_height + gap),
                            cell_width, cell_height},
                       color);
    }
  }
  if (raster.kind == RasterKind::GenericPoolWork) {
    canvas.line(rectangle.x + 4, rectangle.y + rectangle.height / 2,
                rectangle.x + rectangle.width - 4, rectangle.y + rectangle.height / 2, kPrimary, 2);
  }
}

} // namespace chainwatcher
