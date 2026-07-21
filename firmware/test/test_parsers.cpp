// SPDX-License-Identifier: Apache-2.0
#include "test_support.hpp"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <limits>
#include <string>

#include "chainwatcher/net/bounded_json.hpp"
#include "chainwatcher/net/mempool_payload.hpp"
#include "chainwatcher/net/projected_vsize.hpp"
#include "chainwatcher/origin/policy.hpp"
#include "chainwatcher/sources/coordinator.hpp"
#include "chainwatcher/sources/deferred.hpp"
#include "chainwatcher/sources/mempool_api.hpp"
#include "chainwatcher/sources/rpc_protocol.hpp"
#include "chainwatcher/sources/stratum_protocol.hpp"

namespace {

using namespace chainwatcher;

constexpr std::string_view kHash =
    "0000000000000000000123456789abcdefabcdef00112233445566778899aabb";
constexpr std::string_view kParent =
    "0000000000000000000223456789abcdefabcdef00112233445566778899aacc";

[[nodiscard]] std::string load_fixture(const std::string& relative_path) {
#ifdef CHAIN_WATCHER_FIXTURE_ROOT
  const std::string path = std::string(CHAIN_WATCHER_FIXTURE_ROOT) + "/" + relative_path;
#else
  const std::string path = "fixtures/" + relative_path;
#endif
  std::ifstream input(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
}

[[nodiscard]] std::string load_json_line_fixture(const std::string& relative_path) {
  std::string value = load_fixture(relative_path);
  value.erase(std::remove(value.begin(), value.end(), '\n'), value.end());
  value.erase(std::remove(value.begin(), value.end(), '\r'), value.end());
  return value;
}

[[nodiscard]] std::string projection_payload(std::string_view fee_range = "[1,2,3,4,5]") {
  return "[{\"blockSize\":1600000,\"blockVSize\":950000,\"nTx\":3210,"
         "\"totalFees\":19000000,\"medianFee\":12.5,\"feeRange\":" +
         std::string(fee_range) + "}]";
}

[[nodiscard]] std::string confirmed_payload(const bool extras = true) {
  std::string value = "[{\"id\":\"" + std::string(kHash) +
                      "\",\"height\":900000,"
                      "\"timestamp\":1750000000,\"tx_count\":3000,\"size\":1600000,"
                      "\"weight\":3990000,\"previousblockhash\":\"" +
                      std::string(kParent) + "\"";
  if (extras) {
    value += ",\"extras\":{\"totalFees\":21000000,\"medianFee\":9.25,"
             "\"feeRange\":[1,2,3],\"pool\":{\"name\":\"Example Pool\","
             "\"slug\":\"example-pool\"}}";
  }
  value += "}]";
  return value;
}

TEST_CASE(bounded_json_rejects_duplicates_truncation_depth_and_nonfinite_tokens) {
  CHECK(!parse_bounded_json("{\"a\":1,\"a\":2}"));
  CHECK(!parse_bounded_json("{\"a\":[1,2}"));
  JsonLimits shallow;
  shallow.maximum_depth = 1U;
  CHECK(!parse_bounded_json("{\"a\":{\"b\":1}}", shallow));
  CHECK(!parse_bounded_json("{\"a\":NaN}"));
  CHECK(!parse_bounded_json("{\"a\":1e9999}").value().find("a")->number.as_uint64());
  return true;
}

TEST_CASE(committed_parser_fixtures_cover_valid_and_malformed_boundaries) {
  const auto combined = parse_combined_mempool_fixture(
      load_fixture("mempool-api/combined_valid.json"), "synthetic fixture");
  CHECK(combined);
  CHECK_EQ(combined.value().first.height->value, 906'422U);
  CHECK_EQ(combined.value().second.pool_slug.view(), std::string_view("synthetic-pool"));
  CHECK(parse_mempool_projection(load_fixture("mempool-api/projected_blocks_valid.json"),
                                 &combined.value().second, "synthetic fixture"));
  const auto fractional_vsize =
      parse_mempool_projection(load_fixture("mempool-api/projected_blocks_fractional_vsize.json"),
                               &combined.value().second, "synthetic fixture");
  CHECK(fractional_vsize);
  CHECK_EQ(fractional_vsize.value().virtual_size->value, 997'918U);
  CHECK(parse_mempool_confirmed_blocks(load_fixture("mempool-api/latest_blocks_no_extras.json")));
  CHECK(
      !parse_mempool_projection(load_fixture("mempool-api/projected_blocks_malformed_numbers.json"),
                                nullptr, "synthetic fixture"));
  CHECK(
      !parse_mempool_projection(load_fixture("mempool-api/projected_blocks_excess_fee_range.json"),
                                nullptr, "synthetic fixture"));
  CHECK(!parse_bounded_json(load_fixture("malformed/truncated_object.json.partial")));
  CHECK(!parse_bounded_json(load_fixture("malformed/truncated_string.json.partial")));

  CHECK(parse_json_rpc_envelope(load_fixture("rpc/core_getbestblockhash.json")));
  CHECK(parse_json_rpc_envelope(load_fixture("rpc/knots_getblockstats.json")));
  CHECK(parse_json_rpc_envelope(load_fixture("rpc/json_rpc_error.json")));
  CHECK(parse_stratum_line(load_json_line_fixture("stratum/mining_notify.json")));
  CHECK(parse_stratum_line(load_json_line_fixture("stratum/mining_set_difficulty.json")));
  CHECK(parse_stratum_line(load_json_line_fixture("stratum/mining_set_extranonce.json")));
  CHECK(parse_stratum_line(load_json_line_fixture("stratum/subscribe_result.json")));
  CHECK(parse_stratum_line(load_json_line_fixture("stratum/authorize_result.json")));
  const auto solved_line =
      parse_stratum_line(load_json_line_fixture("stratum/ckpool_solved_positive.json"));
  CHECK(solved_line);
  CkpoolEventDecoder decoder;
  CHECK(decoder.decode(solved_line.value().message.view()));
  const auto negative_line =
      parse_stratum_line(load_json_line_fixture("stratum/ckpool_solved_negative.json"));
  CHECK(negative_line);
  CHECK(!decoder.decode(negative_line.value().message.view()));
  return true;
}

TEST_CASE(projected_vsize_policy_is_finite_bounded_positive_and_conservative) {
  std::uint32_t normalized = 0U;
  CHECK(net::normalize_projected_vbytes(997'917.5, kMaximumBlockVBytes, normalized));
  CHECK_EQ(normalized, 997'918U);
  CHECK(net::normalize_projected_vbytes(997'918.0, kMaximumBlockVBytes, normalized));
  CHECK_EQ(normalized, 997'918U);
  CHECK(!net::normalize_projected_vbytes(0.0, kMaximumBlockVBytes, normalized));
  CHECK(!net::normalize_projected_vbytes(-0.25, kMaximumBlockVBytes, normalized));
  CHECK(!net::normalize_projected_vbytes(std::numeric_limits<double>::infinity(),
                                         kMaximumBlockVBytes, normalized));
  CHECK(!net::normalize_projected_vbytes(std::numeric_limits<double>::quiet_NaN(),
                                         kMaximumBlockVBytes, normalized));
  CHECK(!net::normalize_projected_vbytes(1'000'000.25, kMaximumBlockVBytes, normalized));
  return true;
}

TEST_CASE(mempool_projection_parser_retains_only_first_and_resamples_fee_bands) {
  auto tip = parse_mempool_confirmed_blocks(confirmed_payload());
  CHECK(tip);
  const auto parsed = parse_mempool_projection(
      projection_payload() + std::string("{\"blockSize\":1,\"blockVSize\":1,\"nTx\":1,"
                                         "\"totalFees\":1,\"medianFee\":1,\"feeRange\":[1]}"),
      &tip.value(), "self-hosted");
  CHECK(!parsed); // trailing bytes are rejected, never interpreted as a second response.
  const auto valid = parse_mempool_projection(projection_payload(), &tip.value(), "self-hosted");
  CHECK(valid);
  CHECK_EQ(valid.value().height->value, 900'001U);
  CHECK_EQ(valid.value().fee_bands.count, kFeeBandCount);
  CHECK_EQ(valid.value().raster.kind, RasterKind::AggregateFeeBands);
  CHECK_EQ(valid.value().median_fee_rate->milli_sats_per_vbyte, 12'500U);
  return true;
}

TEST_CASE(shared_fixed_mempool_decoder_matches_normalized_host_results) {
  const std::string projection = projection_payload();
  const auto wire_projection = net::decode_mempool_projection_array(projection);
  CHECK(wire_projection);
  const auto host_projection = parse_mempool_projection(projection, nullptr, "self-hosted");
  CHECK(host_projection);
  const auto normalized_projection =
      net::normalize_mempool_projection(wire_projection.value(), nullptr, "self-hosted");
  CHECK(normalized_projection);
  CHECK_EQ(normalized_projection.value().virtual_size->value,
           host_projection.value().virtual_size->value);
  CHECK_EQ(normalized_projection.value().fee_bands.count, host_projection.value().fee_bands.count);
  CHECK_EQ(normalized_projection.value().median_fee_rate->milli_sats_per_vbyte,
           host_projection.value().median_fee_rate->milli_sats_per_vbyte);

  const std::string confirmed = confirmed_payload();
  const auto wire_confirmed = net::decode_mempool_confirmed_array(confirmed);
  CHECK(wire_confirmed);
  const auto host_confirmed = parse_mempool_confirmed_blocks(confirmed);
  CHECK(host_confirmed);
  const auto normalized_confirmed = net::normalize_mempool_confirmed(wire_confirmed.value());
  CHECK(normalized_confirmed);
  CHECK_EQ(normalized_confirmed.value().hash, host_confirmed.value().hash);
  CHECK_EQ(normalized_confirmed.value().pool_slug.view(), host_confirmed.value().pool_slug.view());

  CHECK(net::decode_mempool_projection_array("[{\"blockSize\":1,\"blockVSize\":1,\"nTx\":1,"
                                             "\"totalFees\":1,\"medianFee\":1,\"feeRange\":[1],"
                                             "\"ignored\":{\"nested\":[true,null,{\"x\":2}]}}]"));
  return true;
}

TEST_CASE(mempool_host_and_device_shaped_paths_share_boundary_acceptance) {
  const auto parity = [](const std::string& payload, const bool expected) {
    const bool device_shaped = net::decode_mempool_projection_array(payload).ok();
    const bool host_public = parse_mempool_projection(payload, nullptr, "test").ok();
    CHECK_EQ(device_shaped, host_public);
    CHECK_EQ(device_shaped, expected);
    return true;
  };
  CHECK(parity("[{\"blockSize\":1,\"blockVSize\":997917.5,\"nTx\":1,"
               "\"totalFees\":1,\"medianFee\":1.25,\"feeRange\":[1,2]}]",
               true));
  CHECK(parity("[{\"blockSize\":1,\"blockVSize\":0,\"nTx\":1,"
               "\"totalFees\":1,\"medianFee\":1,\"feeRange\":[1]}]",
               false));
  CHECK(parity("[{\"blockSize\":1,\"blockVSize\":1000001,\"nTx\":1,"
               "\"totalFees\":1,\"medianFee\":1,\"feeRange\":[1]}]",
               false));
  CHECK(parity("[{\"blockSize\":1,\"blockSize\":2,\"blockVSize\":1,"
               "\"nTx\":1,\"totalFees\":1,\"medianFee\":1,"
               "\"feeRange\":[1]}]",
               false));

  const std::string fractional_object = "{\"blockSize\":1,\"blockVSize\":997917.5,\"nTx\":1,"
                                        "\"totalFees\":1,\"medianFee\":1.25,\"feeRange\":[1,2]}";
  const auto dom = parse_bounded_json(fractional_object);
  CHECK(dom);
  const auto fixture_envelope = net::decode_mempool_projection_value(dom.value());
  const auto network_object = net::decode_mempool_projection_object(fractional_object);
  CHECK(fixture_envelope);
  CHECK(network_object);
  CHECK_EQ(fixture_envelope.value().block_vsize, network_object.value().block_vsize);
  CHECK_EQ(fixture_envelope.value().median_fee_millisatoshi_per_vbyte,
           network_object.value().median_fee_millisatoshi_per_vbyte);
  return true;
}

TEST_CASE(mempool_projection_accepts_empty_as_a_missing_candidate) {
  const auto parsed = parse_mempool_projection("[]", nullptr, "self-hosted");
  CHECK(parsed);
  CHECK_EQ(parsed.value().kind, CandidateKind::None);
  CHECK(!parsed.value().height);
  CHECK(!parsed.value().virtual_size);
  CHECK_EQ(parsed.value().freshness, Freshness::Missing);
  return true;
}

TEST_CASE(projected_height_requires_a_fresh_coherent_confirmed_tip) {
  auto tip = parse_mempool_confirmed_blocks(confirmed_payload());
  CHECK(tip);
  tip.value().freshness = Freshness::Stale;
  const auto stale = parse_mempool_projection(projection_payload(), &tip.value(), "self-hosted");
  CHECK(stale);
  CHECK(!stale.value().height);
  CHECK(!stale.value().capabilities.has(Capability::Height));

  tip.value().freshness = Freshness::Fresh;
  const auto fresh = parse_mempool_projection(projection_payload(), &tip.value(), "self-hosted");
  CHECK(fresh);
  CHECK_EQ(fresh.value().height->value, 900'001U);
  CHECK(fresh.value().capabilities.has(Capability::Height));
  return true;
}

TEST_CASE(mempool_parser_rejects_negative_overflow_and_excessive_ranges) {
  CHECK(!parse_mempool_projection("[{\"blockSize\":1,\"blockVSize\":-1,\"nTx\":1,\"totalFees\":1,"
                                  "\"medianFee\":1,\"feeRange\":[1]}]",
                                  nullptr, "test"));
  CHECK(!parse_mempool_projection("[{\"blockSize\":1,\"blockVSize\":1,\"nTx\":1,\"totalFees\":"
                                  "18446744073709551616,\"medianFee\":1,\"feeRange\":[1]}]",
                                  nullptr, "test"));
  std::string range = "[";
  for (int index = 0; index < 33; ++index) {
    if (index != 0)
      range += ",";
    range += "1";
  }
  range += "]";
  CHECK(!parse_mempool_projection(projection_payload(range), nullptr, "test"));
  CHECK(!parse_mempool_projection("[{\"blockSize\":1,\"blockVSize\":1,\"nTx\":1,\"totalFees\":1,"
                                  "\"medianFee\":NaN,\"feeRange\":[1]}]",
                                  nullptr, "test"));
  CHECK(!parse_mempool_projection("[{\"blockSize\":1.5,\"blockVSize\":1,\"nTx\":1,\"totalFees\":1,"
                                  "\"medianFee\":1,\"feeRange\":[1]}]",
                                  nullptr, "test"));
  return true;
}

TEST_CASE(confirmed_parser_accepts_missing_extras_and_bounds_pool_identity) {
  const auto minimal = parse_mempool_confirmed_blocks(confirmed_payload(false));
  CHECK(minimal);
  CHECK(minimal.value().valid);
  CHECK(!minimal.value().total_fees);
  CHECK(minimal.value().pool_slug.empty());
  std::string long_name(49U, 'x');
  const std::string payload = "[{\"id\":\"" + std::string(kHash) +
                              "\",\"height\":1,\"timestamp\":1750000000,\"tx_count\":1,\"size\":1,"
                              "\"weight\":1,\"extras\":{\"pool\":{\"name\":\"" +
                              long_name + "\",\"slug\":\"slug\"}}}]";
  CHECK(!parse_mempool_confirmed_blocks(payload));
  return true;
}

TEST_CASE(mempool_endpoint_paths_cover_all_networks_without_provider_lock_in) {
  MempoolApiConfiguration configuration;
  configuration.base_url = "https://api.example/base/";
  auto paths = build_mempool_endpoint_paths(configuration);
  CHECK(paths);
  CHECK_EQ(paths.value().projection_url, "https://api.example/base/api/v1/fees/mempool-blocks");
  configuration.network = Network::Testnet4;
  paths = build_mempool_endpoint_paths(configuration);
  CHECK_EQ(paths.value().blocks_url, "https://api.example/base/testnet4/api/v1/blocks");
  configuration.base_url = "http://node.lan";
  CHECK(!build_mempool_endpoint_paths(configuration));
  configuration.trusted_lan_http_acknowledged = true;
  CHECK(build_mempool_endpoint_paths(configuration));
  configuration.base_url = "http://public.example";
  CHECK(!build_mempool_endpoint_paths(configuration));
  configuration.base_url = "http://192.168.evil.example";
  CHECK(!build_mempool_endpoint_paths(configuration));
  configuration.base_url = "https://mempool.space";
  configuration.trusted_lan_http_acknowledged = false;
  CHECK(!build_mempool_endpoint_paths(configuration));
  configuration.public_service_selected = true;
  CHECK(build_mempool_endpoint_paths(configuration));
  configuration.base_url = "https://MEMPOOL.SPACE";
  configuration.public_service_selected = false;
  CHECK(!build_mempool_endpoint_paths(configuration));
  configuration.public_service_selected = true;
  CHECK(build_mempool_endpoint_paths(configuration));
  return true;
}

TEST_CASE(mempool_sources_enforce_tls_status_redirect_policy_and_rate_limit) {
  MempoolApiConfiguration configuration;
  configuration.base_url = "https://api.example";
  ScriptedHttpClient client;
  HttpResponse rate_limited;
  rate_limited.status = 429;
  rate_limited.tls = TlsStatus::Verified;
  rate_limited.headers.push_back({"Date", "Mon, 20 Jul 2026 12:00:00 GMT"});
  rate_limited.headers.push_back({"Retry-After", "Mon, 20 Jul 2026 12:00:30 GMT"});
  client.enqueue(Result<HttpResponse>::success(rate_limited));
  MempoolApiWorkSource work(configuration, client);
  CHECK(!work.fetch_candidate(nullptr));
  CHECK_EQ(work.health(), SourceHealth::RateLimited);
  CHECK_EQ(work.last_retry().delay_ms, 30'000U);
  CHECK(!client.requests().front().follow_redirects);

  HttpResponse unverified;
  unverified.status = 200;
  unverified.tls = TlsStatus::CertificateRejected;
  unverified.body = projection_payload();
  client.enqueue(Result<HttpResponse>::success(unverified));
  CHECK(!work.fetch_candidate(nullptr));

  HttpResponse verified = unverified;
  verified.tls = TlsStatus::Verified;
  client.enqueue(Result<HttpResponse>::success(verified));
  CHECK(work.fetch_candidate(nullptr));
  CHECK_EQ(work.health(), SourceHealth::Healthy);
  return true;
}

TEST_CASE(mempool_sources_drive_the_normalized_state_end_to_end_with_fakes) {
  MempoolApiConfiguration configuration;
  configuration.base_url = "https://api.example";
  configuration.expected_pool_slug = "example-pool";
  ScriptedHttpClient client;
  HttpResponse chain_response;
  chain_response.status = 200;
  chain_response.tls = TlsStatus::Verified;
  chain_response.body = confirmed_payload();
  chain_response.bytes_received = chain_response.body.size();
  HttpResponse work_response;
  work_response.status = 200;
  work_response.tls = TlsStatus::Verified;
  work_response.body = projection_payload();
  work_response.bytes_received = work_response.body.size();
  client.enqueue(Result<HttpResponse>::success(chain_response));
  client.enqueue(Result<HttpResponse>::success(work_response));
  MempoolApiWorkSource work(configuration, client);
  MempoolApiChainSource chain(configuration, client);
  MempoolPoolAttributionDetector detector("example-pool");
  FakeMonotonicClock clock;
  clock.set(5'000U);
  StateEngine engine(clock);
  SourceCoordinator coordinator(work, chain, &detector, engine);
  CHECK(coordinator.poll_once(1U, 1U));
  CHECK_EQ(engine.snapshot().confirmed.height.value, 900'000U);
  CHECK_EQ(engine.snapshot().candidate.height->value, 900'001U);
  CHECK_EQ(engine.snapshot().origin.evidence, BlockOriginEvidence::MempoolPoolAttribution);
  CHECK_EQ(client.requests().size(), 2U);
  chain_response.body = confirmed_payload(false);
  chain_response.bytes_received = chain_response.body.size();
  client.enqueue(Result<HttpResponse>::success(chain_response));
  CHECK(coordinator.poll_chain(2U));
  CHECK(!engine.snapshot().origin.valid);
  coordinator.stop();
  CHECK_EQ(work.health(), SourceHealth::Disabled);
  CHECK_EQ(chain.health(), SourceHealth::Disabled);
  return true;
}

TEST_CASE(json_rpc_parser_accepts_core_knots_shapes_and_allowlists_nonwallet_methods) {
  const auto success =
      parse_json_rpc_envelope("{\"result\":{\"hash\":\"x\"},\"error\":null,\"id\":7}");
  CHECK(success);
  CHECK(success.value().has_result);
  const auto error = parse_json_rpc_envelope(
      "{\"result\":null,\"error\":{\"code\":-32601,\"message\":\"Method not found\"},\"id\":8}");
  CHECK(error);
  CHECK(error.value().has_error);
  CHECK_EQ(error.value().error_code, -32601);
  const auto sanitized = parse_json_rpc_envelope(
      "{\"result\":null,\"error\":{\"code\":-1,\"message\":\"bad\\nline\"},\"id\":9}");
  CHECK(sanitized);
  CHECK_EQ(sanitized.value().error_message, "bad?line");
  CHECK(!parse_json_rpc_envelope("{\"result\":null,\"error\":null,\"id\":\"bad\\nline\"}"));
  for (int capability = static_cast<int>(RpcCapability::GetBestBlockHash);
       capability <= static_cast<int>(RpcCapability::GetBlock); ++capability) {
    const auto request = make_json_rpc_request(static_cast<RpcCapability>(capability), 1U);
    CHECK(request.find("wallet") == std::string::npos);
    CHECK(request.find("send") == std::string::npos);
  }
  return true;
}

TEST_CASE(deferred_rpc_and_stratum_adapters_are_explicitly_unsupported) {
  BitcoinRpcWorkSource rpc_work(RpcConfiguration{});
  BitcoinRpcChainSource rpc_chain(RpcConfiguration{});
  StratumV1WorkSource stratum_work(StratumConfiguration{});
  StratumV1EventSource stratum_events(StratumConfiguration{});
  CHECK(!rpc_work.probe().supported);
  CHECK_EQ(rpc_work.fetch_candidate(nullptr).error().code, ErrorCode::UnsupportedInPrototype);
  CHECK_EQ(rpc_chain.fetch_tip().error().code, ErrorCode::UnsupportedInPrototype);
  CHECK_EQ(stratum_work.fetch_candidate(nullptr).error().code, ErrorCode::UnsupportedInPrototype);
  CHECK(!stratum_events.probe().usable);
  MempoolWebSocketTransport websocket;
  CHECK_EQ(websocket.start().error().code, ErrorCode::UnsupportedInPrototype);
  return true;
}

TEST_CASE(stratum_parser_handles_bounded_notifications_and_responses) {
  const std::string hash(kHash);
  const auto notify =
      parse_stratum_line("{\"id\":null,\"method\":\"mining.notify\",\"params\":[\"job-1\",\"" +
                         hash + "\",\"0102\",\"0304\",[\"" + std::string(kParent) +
                         "\"],\"20000000\",\"1d00ffff\",\"5f5e1000\",true]}");
  CHECK(notify);
  CHECK_EQ(notify.value().kind, StratumMessageKind::MiningNotify);
  CHECK_EQ(notify.value().job.merkle_branch_count, 1U);
  CHECK(
      parse_stratum_line("{\"id\":null,\"method\":\"mining.set_difficulty\",\"params\":[1024.5]}"));
  const auto difficulty =
      parse_stratum_line("{\"id\":null,\"method\":\"mining.set_difficulty\",\"params\":[1024.5]}");
  CHECK_EQ(difficulty.value().difficulty_milli.value, 1'024'500U);
  CHECK(parse_stratum_line(
      "{\"id\":null,\"method\":\"mining.set_extranonce\",\"params\":[\"0102\",4]}"));
  CHECK(parse_stratum_line(
      "{\"id\":null,\"method\":\"client.show_message\",\"params\":[\"synthetic notice\"]}"));
  const auto reconnect = parse_stratum_line(
      "{\"id\":null,\"method\":\"client.reconnect\",\"params\":[\"pool.example\",3333]}");
  CHECK(reconnect);
  CHECK(reconnect_is_same_origin("pool.example", 3333U, reconnect.value()));
  CHECK(!reconnect_is_same_origin("other.example", 3333U, reconnect.value()));
  const auto authorized = parse_stratum_line("{\"id\":2,\"result\":true,\"error\":null}");
  CHECK(authorized);
  CHECK(authorized.value().response_accepted);
  CHECK(!parse_stratum_line(std::string(kMaximumStratumLineBytes + 1U, 'x')));
  return true;
}

TEST_CASE(stratum_recent_job_history_is_bounded_and_honors_clean_jobs) {
  BoundedStratumJobHistory history;
  for (std::uint32_t index = 0U; index < 10U; ++index) {
    StratumJobFingerprint job;
    CHECK(job.job_id.set("job-" + std::to_string(index)));
    job.previous_hash =
        BlockHash::parse(std::string(63U, '0') + "123456789a"[static_cast<std::size_t>(index)])
            .value();
    CHECK(history.remember(job));
  }
  CHECK_EQ(history.size(), 8U);
  CHECK(!history.find("job-0"));
  CHECK(history.find("job-9"));

  StratumJobFingerprint replacement = *history.find("job-9");
  replacement.version = 2U;
  CHECK(history.remember(replacement));
  CHECK_EQ(history.find("job-9")->version, 2U);

  StratumJobFingerprint clean = replacement;
  CHECK(clean.job_id.set("clean-job"));
  clean.clean_jobs = true;
  CHECK(history.remember(clean));
  CHECK_EQ(history.size(), 1U);
  CHECK(!history.find("job-9"));
  CHECK(history.find("clean-job"));
  return true;
}

TEST_CASE(ckpool_decoder_accepts_only_isolated_solved_message_shape) {
  CkpoolEventDecoder decoder;
  const auto solved =
      decoder.decode("BLOCK SOLVED worker=observer "
                     "hash=0000000000000000000123456789abcdefabcdef00112233445566778899aabb");
  CHECK(solved);
  CHECK_EQ(solved.value().worker.view(), std::string_view("observer"));
  CHECK(solved.value().reported_hash);
  CHECK(decoder.decode(
      "BLOCK SOLVED hash=0000000000000000000123456789abcdefabcdef00112233445566778899aabb"));
  CHECK(!decoder.decode("BLOCK SOLVED"));
  CHECK(!decoder.decode("BLOCK SOLVED worker=observer"));
  CHECK(!decoder.decode(
      "BLOCK SOLVED note=x hash=0000000000000000000123456789abcdefabcdef00112233445566778899aabb"));
  CHECK(!decoder.decode("new block template available"));
  CHECK(!decoder.decode("BLOCK SOLVEDISH worker=observer"));
  return true;
}

} // namespace
