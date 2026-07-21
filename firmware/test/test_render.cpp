// SPDX-License-Identifier: Apache-2.0
#include "test_support.hpp"

#include "chainwatcher/render/renderer.hpp"
#include "chainwatcher/sources/deferred.hpp"
#include "svg_canvas.hpp"

namespace {

using namespace chainwatcher;

[[nodiscard]] ConfirmedBlock rendered_confirmed() {
  ConfirmedBlock confirmed;
  confirmed.hash =
      BlockHash::parse("0000000000000000000123456789abcdefabcdef00112233445566778899aabb").value();
  confirmed.height = BlockHeight{900'000U};
  confirmed.timestamp = UnixSeconds{1'750'000'000U};
  confirmed.valid = true;
  confirmed.freshness = Freshness::Fresh;
  confirmed.weight = WeightUnits{3'900'000U};
  confirmed.transaction_count = TransactionCount{3'000U};
  confirmed.capabilities.add(Capability::Hash);
  confirmed.capabilities.add(Capability::Height);
  confirmed.capabilities.add(Capability::Timestamp);
  confirmed.capabilities.add(Capability::Weight);
  confirmed.capabilities.add(Capability::TransactionCount);
  confirmed.raster.kind = RasterKind::ConfirmedFill;
  for (std::size_t index = 0; index < 90U; ++index) {
    confirmed.raster.cells[index] = 4U;
  }
  return confirmed;
}

[[nodiscard]] BlockClockState rendered_state(const CandidateKind kind) {
  BlockClockState state;
  state.confirmed = rendered_confirmed();
  state.candidate = DemoWorkSource(kind).fetch_candidate(&state.confirmed).value();
  state.sources.work = SourceHealth::Healthy;
  state.sources.chain = SourceHealth::Healthy;
  return state;
}

TEST_CASE(layout_supports_landscape_and_portrait) {
  const auto landscape = calculate_layout(320, 240);
  CHECK_EQ(landscape.orientation, LayoutOrientation::Landscape);
  CHECK_EQ(landscape.candidate.y, landscape.confirmed.y);
  CHECK(landscape.candidate.x < landscape.confirmed.x);
  const auto portrait = calculate_layout(240, 320);
  CHECK_EQ(portrait.orientation, LayoutOrientation::Portrait);
  CHECK_EQ(portrait.candidate.x, portrait.confirmed.x);
  CHECK(portrait.candidate.y < portrait.confirmed.y);
  return true;
}

TEST_CASE(svg_renderer_is_deterministic_and_labels_source_semantics) {
  BlockClockRenderer renderer;
  for (const auto kind :
       {CandidateKind::MempoolProjection, CandidateKind::RpcTemplate, CandidateKind::StratumJob}) {
    SvgCanvas first(320, 240);
    SvgCanvas second(320, 240);
    const auto state = rendered_state(kind);
    CHECK(validate_confirmed(state.confirmed));
    CHECK(validate_candidate(state.candidate));
    renderer.render(first, state);
    renderer.render(second, state);
    CHECK_EQ(first.finish(), second.finish());
    CHECK(first.finish().find(std::string(candidate_source_label(state.candidate))) !=
          std::string::npos);
    CHECK(first.finish().find("LATEST CONFIRMED") != std::string::npos);
  }
  return true;
}

TEST_CASE(svg_renderer_marks_stale_without_erasing_last_known_good) {
  auto state = rendered_state(CandidateKind::MempoolProjection);
  state.candidate.freshness = Freshness::Stale;
  state.confirmed.freshness = Freshness::Stale;
  SvgCanvas canvas(240, 320);
  BlockClockRenderer{}.render(canvas, state);
  const auto svg = canvas.finish();
  CHECK(svg.find("STALE") != std::string::npos);
  CHECK(svg.find(std::to_string(state.confirmed.height.value)) != std::string::npos);
  return true;
}

TEST_CASE(animation_is_nonblocking_deduplicated_and_has_reorg_state) {
  AnimationController animation;
  const auto hash = rendered_confirmed().hash;
  animation.request_new_block(hash, BlockOriginEvidence::MempoolPoolAttribution, "Example", 100U);
  CHECK(animation.active());
  CHECK_EQ(animation.style(), CelebrationStyle::SubtleAttribution);
  animation.tick(500U);
  CHECK(animation.phase() > 0U);
  animation.request_new_block(hash, BlockOriginEvidence::LocalSubmitAccepted, "Example", 500U);
  CHECK_EQ(animation.style(), CelebrationStyle::FullVerified);
  animation.tick(2'000U);
  CHECK(!animation.active());
  animation.request_reorg(2'100U);
  CHECK_EQ(animation.style(), CelebrationStyle::ReorgCorrection);
  CHECK_EQ(animation.overlay_text(), std::string_view("CHAIN REORGANIZED"));
  return true;
}

TEST_CASE(presentation_observer_maps_tip_attribution_reorg_and_reduced_motion) {
  PresentationStateObserver observer;
  AnimationController animation;
  BlockClockState state = rendered_state(CandidateKind::MempoolProjection);
  observer.observe(state, 100U, false, animation);
  CHECK(!animation.active()); // Startup state is a baseline, not a new event.

  state.confirmed.hash =
      BlockHash::parse("0000000000000000000223456789abcdefabcdef00112233445566778899aacc").value();
  state.confirmed.height = BlockHeight{900'001U};
  observer.observe(state, 200U, false, animation);
  CHECK(animation.active());
  CHECK_EQ(animation.style(), CelebrationStyle::OrdinaryNewBlock);

  state.origin.valid = true;
  state.origin.block_hash = state.confirmed.hash;
  state.origin.evidence = BlockOriginEvidence::MempoolPoolAttribution;
  CHECK(state.origin.identity.set("Example Pool"));
  observer.observe(state, 300U, true, animation);
  CHECK_EQ(animation.style(), CelebrationStyle::SubtleAttribution);
  CHECK(animation.overlay_text().find("API ATTRIBUTION") != std::string_view::npos);
  animation.tick(601U);
  CHECK(!animation.active());

  state.confirmed.hash =
      BlockHash::parse("0000000000000000000323456789abcdefabcdef00112233445566778899aadd").value();
  state.confirmed.height = BlockHeight{900'000U};
  state.origin = {};
  state.reorg_correction = true;
  observer.observe(state, 700U, false, animation);
  CHECK_EQ(animation.style(), CelebrationStyle::ReorgCorrection);
  return true;
}

TEST_CASE(animation_evidence_levels_have_distinct_visual_output) {
  const BlockClockState state = rendered_state(CandidateKind::MempoolProjection);
  const auto render_event = [&](const BlockOriginEvidence evidence) {
    AnimationController animation;
    animation.request_new_block(state.confirmed.hash, evidence, "Example", 100U);
    animation.tick(200U);
    SvgCanvas canvas(320, 240);
    BlockClockRenderer{}.render(canvas, state, &animation);
    return canvas.finish();
  };
  const std::string ordinary = render_event(BlockOriginEvidence::Unknown);
  const std::string attribution = render_event(BlockOriginEvidence::MempoolPoolAttribution);
  const std::string announcement = render_event(BlockOriginEvidence::PoolAnnouncement);
  const std::string verified = render_event(BlockOriginEvidence::ExactStratumJobMatch);
  CHECK(ordinary.find("#2b394c") != std::string::npos);
  CHECK(attribution.find("#194137") != std::string::npos);
  CHECK(attribution.find("height=\"40\" fill=\"#194137\"") != std::string::npos);
  CHECK(announcement.find("#49301b") != std::string::npos);
  CHECK(verified.find("#19523a") != std::string::npos);

  AnimationController reorg;
  reorg.request_reorg(100U);
  SvgCanvas reorg_canvas(320, 240);
  BlockClockRenderer{}.render(reorg_canvas, state, &reorg);
  CHECK(reorg_canvas.finish().find("#4a2425") != std::string::npos);
  CHECK(ordinary != attribution);
  CHECK(attribution != announcement);
  CHECK(announcement != verified);
  return true;
}

TEST_CASE(serial_renderer_is_concise_and_redacted_by_construction) {
  const auto state = rendered_state(CandidateKind::MempoolProjection);
  const auto summary = serial_two_block_summary(state);
  CHECK(summary.find("candidate=PROJECTED") != std::string::npos);
  CHECK(summary.find("confirmed=#900000") != std::string::npos);
  CHECK(summary.size() < 240U);
  return true;
}

} // namespace
