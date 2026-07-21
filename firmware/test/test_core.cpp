// SPDX-License-Identifier: Apache-2.0
#include "test_support.hpp"

#include <string>

#include "chainwatcher/config/config.hpp"
#include "chainwatcher/config/tls_clock.hpp"
#include "chainwatcher/model/candidate_height.hpp"
#include "chainwatcher/model/state_engine.hpp"
#include "chainwatcher/net/retry_after.hpp"
#include "chainwatcher/net/retry_policy.hpp"
#include "chainwatcher/origin/policy.hpp"
#include "chainwatcher/render/renderer.hpp"

namespace {

using namespace chainwatcher;

[[nodiscard]] BlockHash hash_with_tail(const char tail) {
  std::string value(64U, '0');
  value.back() = tail;
  return BlockHash::parse(value).value();
}

[[nodiscard]] ConfirmedBlock confirmed(const std::uint32_t height, const char tail) {
  ConfirmedBlock block;
  block.valid = true;
  block.hash = hash_with_tail(tail);
  block.height = BlockHeight{height};
  block.timestamp = UnixSeconds{1'750'000'000U};
  block.weight = WeightUnits{3'000'000U};
  block.freshness = Freshness::Fresh;
  block.capabilities.add(Capability::Height);
  block.capabilities.add(Capability::Hash);
  block.capabilities.add(Capability::Timestamp);
  block.capabilities.add(Capability::Weight);
  return block;
}

[[nodiscard]] CandidateBlock candidate(const std::uint32_t height) {
  CandidateBlock block;
  block.kind = CandidateKind::MempoolProjection;
  block.height = BlockHeight{height};
  block.virtual_size = VirtualBytes{900'000U};
  block.transaction_count = TransactionCount{2'000U};
  block.median_fee_rate = FeeRate{12'300U};
  block.capabilities.add(Capability::Height);
  block.capabilities.add(Capability::VirtualSize);
  block.capabilities.add(Capability::Fullness);
  block.capabilities.add(Capability::TransactionCount);
  block.capabilities.add(Capability::MedianFeeRate);
  return block;
}

[[nodiscard]] DeviceConfiguration valid_configuration() {
  DeviceConfiguration configuration;
  configuration.wifi.ssid = "synthetic-network";
  configuration.wifi.password = SecretValue("synthetic-password");
  configuration.mempool.base_url = "https://example.test/base";
  configuration.composition = {SourceType::MempoolApi, SourceType::MempoolApi,
                               SourceType::MempoolApi};
  return configuration;
}

TEST_CASE(block_hash_is_strict_and_round_trips) {
  const std::string valid = "0000000000000000000123456789abcdefABCDEF00112233445566778899aabb";
  const auto parsed = BlockHash::parse(valid);
  CHECK(parsed);
  CHECK_EQ(parsed.value().to_hex(),
           "0000000000000000000123456789abcdefabcdef00112233445566778899aabb");
  CHECK(!BlockHash::parse(valid.substr(1U)));
  CHECK(!BlockHash::parse(std::string(63U, '0') + "z"));
  return true;
}

TEST_CASE(fee_rate_uses_integral_fixed_point) {
  const auto rate = FeeRate::from_ratio(Satoshis{12'345U}, VirtualBytes{1'000U});
  CHECK(rate);
  CHECK_EQ(rate.value().milli_sats_per_vbyte, 12'345U);
  CHECK_EQ(rate.value().format_one_decimal(), "12.3");
  CHECK(!FeeRate::from_ratio(Satoshis{1U}, VirtualBytes{0U}));
  CHECK(!FeeRate::from_ratio(Satoshis{kMaximumSatoshis}, VirtualBytes{1U}));
  return true;
}

TEST_CASE(model_ranges_and_capabilities_are_validated) {
  auto block = candidate(100U);
  CHECK(validate_candidate(block));
  block.virtual_size = VirtualBytes{kMaximumBlockVBytes + 1U};
  CHECK(!validate_candidate(block));
  block = candidate(100U);
  block.virtual_size = VirtualBytes{0U};
  CHECK(!validate_candidate(block));
  block = candidate(100U);
  block.raster.cells[0] = static_cast<std::uint8_t>(kFeeBandCount + 1U);
  CHECK(!validate_candidate(block));
  CandidateBlock missing;
  missing.height = BlockHeight{1U};
  CHECK(!validate_candidate(missing));
  block = candidate(100U);
  CHECK_EQ(candidate_source_label(block), std::string_view("PROJECTED"));
  (void)block.source_identity.set("mempool.space");
  CHECK_EQ(candidate_source_label(block), std::string_view("PUBLIC PROJECTION"));
  block.kind = CandidateKind::RpcTemplate;
  CHECK_EQ(candidate_source_label(block), std::string_view("LOCAL TEMPLATE"));
  block.kind = CandidateKind::StratumJob;
  CHECK_EQ(candidate_source_label(block), std::string_view("POOL JOB"));
  return true;
}

TEST_CASE(metric_priority_omits_missing_values) {
  auto projection = candidate(101U);
  const auto rich = select_candidate_metrics(projection);
  CHECK(rich.primary.populated);
  CHECK(rich.secondary.populated);
  CHECK(rich.tertiary.populated);
  CandidateBlock pool;
  pool.kind = CandidateKind::StratumJob;
  const auto sparse = select_candidate_metrics(pool);
  CHECK_EQ(sparse.primary.text, "PASSIVE WORK");
  CHECK(!sparse.secondary.populated);
  return true;
}

TEST_CASE(state_engine_publishes_complete_snapshots_and_rejects_old_responses) {
  FakeMonotonicClock clock;
  StateEngine engine(clock);
  clock.set(100U);
  CHECK(engine.publish_candidate(10U, candidate(101U)));
  CHECK_EQ(engine.snapshot().sequence, 1U);
  CHECK(!engine.publish_candidate(9U, candidate(102U)));
  CHECK_EQ(engine.snapshot().candidate.height->value, 101U);
  CHECK(engine.publish_confirmed(20U, confirmed(100U, '1')));
  CHECK_EQ(engine.snapshot().sequence, 2U);
  CHECK(!engine.publish_confirmed(20U, confirmed(101U, '2')));
  return true;
}

TEST_CASE(state_engine_empty_projection_clears_candidate_without_metrics) {
  FakeMonotonicClock clock;
  StateEngine engine(clock);
  CHECK(engine.publish_candidate(1U, candidate(101U)));
  clock.advance(1U);
  CHECK(engine.publish_candidate(2U, CandidateBlock{}));
  CHECK_EQ(engine.snapshot().candidate.kind, CandidateKind::None);
  CHECK_EQ(engine.snapshot().candidate.freshness, Freshness::Missing);
  CHECK(!engine.snapshot().candidate.height);
  CHECK(!engine.snapshot().candidate.virtual_size);
  CHECK_EQ(engine.snapshot().candidate.capabilities.bits(), 0U);
  return true;
}

TEST_CASE(state_engine_publishes_the_configured_celebration_threshold) {
  FakeMonotonicClock clock;
  StateEngine engine(clock);
  CHECK(engine.set_celebration_threshold(BlockOriginEvidence::ExactStratumJobMatch));
  CHECK_EQ(engine.snapshot().celebration_threshold, BlockOriginEvidence::ExactStratumJobMatch);
  CHECK(engine.set_celebration_threshold(BlockOriginEvidence::ExactStratumJobMatch));
  return true;
}

TEST_CASE(state_engine_handles_tip_before_candidate_stale_and_recovery) {
  FakeMonotonicClock clock;
  StateEngine engine(clock);
  CHECK(engine.publish_candidate(1U, candidate(101U)));
  CHECK(engine.publish_confirmed(1U, confirmed(100U, '1')));
  clock.advance(120'001U);
  engine.refresh_freshness(120'000U, 300'000U);
  CHECK_EQ(engine.snapshot().candidate.freshness, Freshness::Stale);
  CHECK_EQ(engine.snapshot().confirmed.freshness, Freshness::Fresh);
  CHECK(engine.publish_confirmed(2U, confirmed(101U, '2')));
  CHECK_EQ(engine.snapshot().candidate.freshness, Freshness::Stale);
  CHECK(engine.publish_candidate(2U, candidate(102U)));
  CHECK_EQ(engine.snapshot().candidate.freshness, Freshness::Fresh);
  return true;
}

TEST_CASE(projected_height_policy_omits_a_retained_tip_after_chain_failure) {
  FakeMonotonicClock clock;
  StateEngine engine(clock);
  CHECK(engine.publish_confirmed(1U, confirmed(100U, '1')));
  CHECK_EQ(derive_projected_height(&engine.snapshot().confirmed)->value, 101U);
  engine.mark_source_failure(false, SourceHealth::Failed, "synthetic_chain_failure");
  CHECK(engine.snapshot().confirmed.valid);
  CHECK_EQ(engine.snapshot().confirmed.freshness, Freshness::Stale);
  CHECK(!derive_projected_height(&engine.snapshot().confirmed));
  return true;
}

TEST_CASE(state_engine_reorg_removes_origin_and_marks_correction) {
  FakeMonotonicClock clock;
  StateEngine engine(clock);
  const auto original = confirmed(100U, '1');
  CHECK(engine.publish_confirmed(1U, original));
  OriginAssessment origin;
  origin.valid = true;
  origin.block_hash = original.hash;
  origin.evidence = BlockOriginEvidence::MempoolPoolAttribution;
  CHECK(engine.publish_origin(origin));
  CHECK(engine.publish_confirmed(2U, confirmed(100U, '2')));
  CHECK(engine.snapshot().reorg_correction);
  CHECK(!engine.snapshot().origin.valid);
  CHECK(engine.snapshot().origin.removed_by_reorg);
  return true;
}

TEST_CASE(state_engine_clears_hash_bound_origin_on_normal_tip_advance) {
  FakeMonotonicClock clock;
  StateEngine engine(clock);
  const auto original = confirmed(100U, '1');
  CHECK(engine.publish_confirmed(1U, original));
  OriginAssessment origin;
  origin.valid = true;
  origin.block_hash = original.hash;
  origin.evidence = BlockOriginEvidence::MempoolPoolAttribution;
  CHECK(engine.publish_origin(origin));
  auto next = confirmed(101U, '2');
  next.parent_hash = original.hash;
  CHECK(engine.publish_confirmed(2U, next));
  CHECK(!engine.snapshot().origin.valid);
  CHECK(!engine.snapshot().reorg_correction);
  auto discontinuous = confirmed(102U, '3');
  discontinuous.parent_hash = hash_with_tail('f');
  CHECK(engine.publish_confirmed(3U, discontinuous));
  CHECK(engine.snapshot().reorg_correction);
  auto skipped = confirmed(105U, '4');
  skipped.parent_hash = hash_with_tail('e');
  CHECK(engine.publish_confirmed(4U, skipped));
  CHECK(!engine.snapshot().reorg_correction);
  CHECK(!engine.publish_confirmed(5U, confirmed(104U, '5')));
  CHECK_EQ(engine.snapshot().confirmed.height.value, 105U);
  return true;
}

TEST_CASE(state_engine_clears_origin_when_confirmed_state_is_removed) {
  FakeMonotonicClock clock;
  StateEngine engine(clock);
  const auto tip = confirmed(100U, '1');
  CHECK(engine.publish_confirmed(1U, tip));
  OriginAssessment origin;
  origin.valid = true;
  origin.block_hash = tip.hash;
  origin.evidence = BlockOriginEvidence::MempoolPoolAttribution;
  CHECK(engine.publish_origin(origin));
  CHECK(engine.publish_confirmed(2U, ConfirmedBlock{}));
  CHECK(!engine.snapshot().confirmed.valid);
  CHECK(!engine.snapshot().origin.valid);
  return true;
}

TEST_CASE(origin_can_upgrade_but_not_downgrade) {
  FakeMonotonicClock clock;
  StateEngine engine(clock);
  const auto tip = confirmed(100U, '1');
  CHECK(engine.publish_confirmed(1U, tip));
  OriginAssessment weak;
  weak.valid = true;
  weak.block_hash = tip.hash;
  weak.evidence = BlockOriginEvidence::PoolAnnouncement;
  CHECK(engine.publish_origin(weak));
  OriginAssessment strong = weak;
  strong.evidence = BlockOriginEvidence::ExactStratumJobMatch;
  CHECK(engine.publish_origin(strong));
  CHECK(!engine.publish_origin(weak));
  CHECK_EQ(engine.snapshot().origin.evidence, BlockOriginEvidence::ExactStratumJobMatch);
  return true;
}

TEST_CASE(origin_can_be_removed_when_same_tip_attribution_disappears) {
  FakeMonotonicClock clock;
  StateEngine engine(clock);
  const auto tip = confirmed(100U, '1');
  CHECK(engine.publish_confirmed(1U, tip));
  OriginAssessment assessment;
  assessment.valid = true;
  assessment.block_hash = tip.hash;
  assessment.evidence = BlockOriginEvidence::MempoolPoolAttribution;
  CHECK(engine.publish_origin(assessment));
  CHECK(engine.clear_origin_for_active_tip(tip.hash));
  CHECK(!engine.snapshot().origin.valid);
  CHECK(!engine.clear_origin_for_active_tip(hash_with_tail('2')));
  return true;
}

TEST_CASE(event_mailbox_coalesces_state_but_never_silently_overwrites_events) {
  BoundedUpdateMailbox mailbox;
  CHECK(mailbox.push_candidate(candidate(100U)));
  CHECK(mailbox.push_candidate(candidate(101U)));
  CHECK_EQ(mailbox.coalesced_candidate_count(), 1U);
  CHECK_EQ(mailbox.take_candidate()->height->value, 101U);
  MiningEvent event;
  CHECK(event.identifier.set("event-1"));
  for (std::size_t index = 0; index < 8U; ++index) {
    CHECK(mailbox.push_event(event));
  }
  CHECK(!mailbox.push_event(event));
  CHECK_EQ(mailbox.rejected_event_count(), 1U);
  CHECK_EQ(mailbox.event_depth(), 8U);
  return true;
}

TEST_CASE(configuration_validation_enforces_opt_in_and_secure_transport) {
  auto configuration = valid_configuration();
  CHECK(validate_configuration(configuration));
  configuration.mempool.base_url = "https://mempool.space";
  CHECK(!validate_configuration(configuration));
  configuration.mempool.public_service_selected = true;
  CHECK(validate_configuration(configuration));
  configuration.mempool.base_url = "https://MEMPOOL.SPACE";
  configuration.mempool.public_service_selected = false;
  CHECK(!validate_configuration(configuration));
  configuration.mempool.public_service_selected = true;
  CHECK(validate_configuration(configuration));
  configuration.mempool.base_url = "http://node.lan";
  configuration.mempool.public_service_selected = false;
  CHECK(!validate_configuration(configuration));
  configuration.mempool.trusted_lan_http_acknowledged = true;
  CHECK(validate_configuration(configuration));
  configuration.mempool.base_url = "http://192.168.evil.example";
  CHECK(!validate_configuration(configuration));
  configuration.mempool.base_url = "https://user:secret@example.test";
  CHECK(!validate_configuration(configuration));
  configuration = valid_configuration();
  configuration.friendly_name = std::string(33U, 'x');
  CHECK(!validate_configuration(configuration));
  configuration = valid_configuration();
  configuration.mempool.expected_pool_slug = "UPPERCASE";
  CHECK(!validate_configuration(configuration));
  configuration = valid_configuration();
  configuration.mempool.base_url = "https://example.test/" + std::string(173U, 'a');
  CHECK(configuration.mempool.base_url.size() > 192U);
  CHECK(!validate_configuration(configuration));
  return true;
}

TEST_CASE(url_parser_supports_ipv4_dns_and_bracketed_ipv6) {
  CHECK(parse_endpoint_url("https://node.example:8443/api", "https"));
  CHECK(parse_endpoint_url("http://192.168.1.20:3006/", "https", "http"));
  CHECK(parse_endpoint_url("https://[2001:db8::1]:443/", "https"));
  CHECK(!parse_endpoint_url("https://2001:db8::1/", "https"));
  CHECK(!parse_endpoint_url("https://[2001:::1]/", "https"));
  CHECK(!parse_endpoint_url("ftp://example.test/", "https", "http"));
  return true;
}

TEST_CASE(staged_configuration_preserves_active_after_failed_probe_or_promotion) {
  InMemoryConfigurationStorage storage;
  ConfigurationManager manager(storage);
  auto first = valid_configuration();
  first.generation = 1U;
  CHECK(manager.stage(first));
  CHECK(manager.promote_after_probe(true, false));
  auto second = first;
  second.generation = 2U;
  second.friendly_name = "Other";
  second.wifi.password = SecretValue{};
  CHECK(manager.stage(second));
  CHECK(!manager.promote_after_probe(false, false));
  CHECK_EQ(manager.load_active().value().generation, 1U);
  storage.fail_next_promotion(true);
  CHECK(!manager.promote_after_probe(true, false));
  CHECK_EQ(manager.load_active().value().generation, 1U);
  CHECK(manager.promote_after_probe(true, false));
  const auto active = manager.load_active();
  CHECK_EQ(active.value().generation, 2U);
  CHECK_EQ(active.value().wifi.password.boundary_view(), std::string_view("synthetic-password"));
  CHECK(!manager.stage(active.value()));
  return true;
}

TEST_CASE(redacted_configuration_never_contains_secrets_or_ssid) {
  const auto configuration = valid_configuration();
  const auto summary = redacted_configuration_summary(configuration);
  CHECK(summary.find("synthetic-password") == std::string::npos);
  CHECK(summary.find("synthetic-network") == std::string::npos);
  CHECK(summary.find("<redacted>") != std::string::npos);
  auto uppercase = configuration;
  uppercase.mempool.base_url = "HTTPS://example.test";
  CHECK(redacted_configuration_summary(uppercase).find("transport=https") != std::string::npos);
  return true;
}

TEST_CASE(configuration_integrity_covers_fields_and_migration_fails_closed) {
  auto first = valid_configuration();
  const auto initial = configuration_integrity(first);
  first.mempool.projection_poll_seconds += 1U;
  CHECK(initial != configuration_integrity(first));
  first = valid_configuration();
  first.rpc.password = SecretValue("different-synthetic-secret");
  CHECK(initial != configuration_integrity(first));
  CHECK(migrate_configuration(1U, valid_configuration()));
  CHECK(!migrate_configuration(0U, valid_configuration()));
  return true;
}

TEST_CASE(retry_policy_is_bounded_deterministic_and_honors_retry_after) {
  FakeRandomSource random(17U);
  RetryPolicy policy(random);
  const auto first = policy.decide(RetryClass::Transient);
  CHECK(first.retry);
  CHECK_EQ(first.delay_ms, 1'017U);
  const auto limited = policy.decide(RetryClass::RateLimited, 30U);
  CHECK_EQ(limited.delay_ms, 30'000U);
  CHECK(!policy.decide(RetryClass::Authentication).retry);
  policy.note_sustained_success();
  CHECK_EQ(policy.attempt(), 0U);
  CHECK_EQ(parse_retry_after("120").value(), 120U);
  CHECK(!parse_retry_after("not-a-date"));

  std::uint32_t reference_epoch = 0U;
  CHECK(config::parse_http_date("Mon, 20 Jul 2026 12:00:00 GMT", reference_epoch));
  CHECK_EQ(parse_retry_after("Mon, 20 Jul 2026 13:00:00 GMT", reference_epoch).value(), 3'600U);
  const auto over_horizon =
      net::parse_retry_after("Tue, 21 Jul 2026 13:00:01 GMT", reference_epoch);
  CHECK_EQ(over_horizon.status, net::RetryAfterStatus::OverHorizon);
  const auto long_server_delay = policy.decide(RetryClass::RateLimited, 7'200U);
  CHECK_EQ(long_server_delay.delay_ms, 7'200'000U);
  return true;
}

TEST_CASE(origin_wording_and_threshold_are_truthful_for_all_levels) {
  CHECK_EQ(
      origin_presentation(BlockOriginEvidence::Unknown, "", BlockOriginEvidence::Unknown).badge,
      "");
  CHECK_EQ(origin_presentation(BlockOriginEvidence::MempoolPoolAttribution, "pool",
                               BlockOriginEvidence::MempoolPoolAttribution)
               .badge,
           "API ATTRIBUTION: POOL");
  CHECK_EQ(origin_presentation(BlockOriginEvidence::PoolAnnouncement, "pool",
                               BlockOriginEvidence::PoolAnnouncement)
               .badge,
           "POOL ANNOUNCED BLOCK");
  CHECK_EQ(origin_presentation(BlockOriginEvidence::CoinbaseFingerprintMatch, "pool",
                               BlockOriginEvidence::CoinbaseFingerprintMatch)
               .badge,
           "LIKELY POOL BLOCK");
  CHECK_EQ(origin_presentation(BlockOriginEvidence::ExactStratumJobMatch, "pool",
                               BlockOriginEvidence::ExactStratumJobMatch)
               .badge,
           "POOL JOB CONFIRMED");
  CHECK_EQ(origin_presentation(BlockOriginEvidence::LocalSubmitAccepted, "pool",
                               BlockOriginEvidence::LocalSubmitAccepted)
               .badge,
           "LOCAL POOL FOUND BLOCK");
  CHECK_EQ(origin_presentation(BlockOriginEvidence::MempoolPoolAttribution, "pool",
                               BlockOriginEvidence::ExactStratumJobMatch)
               .style,
           CelebrationStyle::OrdinaryNewBlock);
  return true;
}

} // namespace

int main() {
  std::size_t passed = 0;
  for (const auto& test : chainwatcher::test::registry()) {
    std::cout << "[ RUN      ] " << test.name << '\n';
    if (!test.function()) {
      std::cout << "[  FAILED  ] " << test.name << '\n';
      return 1;
    }
    ++passed;
    std::cout << "[       OK ] " << test.name << '\n';
  }
  std::cout << passed << " tests passed\n";
  return 0;
}
