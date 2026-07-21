// SPDX-License-Identifier: Apache-2.0
#include "test_support.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <string>
#include <string_view>

#include "chainwatcher/board/lovyangfx_canvas_adapter.hpp"
#include "chainwatcher/config/device_config.hpp"
#include "chainwatcher/config/persistence_policy.hpp"
#include "chainwatcher/config/tls_clock.hpp"
#include "chainwatcher/model/types.hpp"
#include "chainwatcher/net/array_object_framer.hpp"
#include "chainwatcher/net/bounded_http_endpoint.hpp"
#include "chainwatcher/net/bounded_http_response.hpp"
#include "chainwatcher/net/chunked_body_decoder.hpp"
#include "chainwatcher/net/device_payload_validation.hpp"
#include "chainwatcher/net/device_poll_flight.hpp"
#include "chainwatcher/net/device_retry.hpp"
#include "chainwatcher/net/request_deadline.hpp"
#include "chainwatcher/net/retry_after.hpp"
#include "chainwatcher/net/wifi_manager.hpp"
#include "chainwatcher/provisioning/bounded_http_request.hpp"
#include "chainwatcher/provisioning/probe_gate.hpp"
#include "chainwatcher/provisioning/probe_stage_policy.hpp"
#include "esp32dev_headless.hpp"
#include "lovyangfx_profile_template.hpp"

namespace {

namespace device = chainwatcher::config;

template <std::size_t N> void copy_text(char (&destination)[N], const char* source) {
  std::strncpy(destination, source, N - 1U);
  destination[N - 1U] = '\0';
}

device::DeviceConfig valid_device_config(const char* base_url) {
  device::DeviceConfig configuration = device::make_default_device_config();
  copy_text(configuration.wifi.ssid, "synthetic-network");
  copy_text(configuration.wifi.secret, "synthetic-password");
  copy_text(configuration.mempool.base_url, base_url);
  configuration.tls_clock_epoch_floor = 1'750'000'000U;
  return configuration;
}

TEST_CASE(device_config_enforces_public_opt_in_and_provider_identity) {
  auto configuration = valid_device_config("https://mempool.space");
  CHECK(!device::validate_device_config(configuration).ok());
  configuration.mempool.public_provider = true;
  configuration.mempool.public_service_acknowledged = true;
  CHECK(device::validate_device_config(configuration).ok());
  copy_text(configuration.mempool.base_url, "https://example.test");
  CHECK(!device::validate_device_config(configuration).ok());
  configuration.mempool.public_provider = false;
  CHECK(device::validate_device_config(configuration).ok());
  return true;
}

TEST_CASE(expected_pool_slug_is_canonical_lowercase) {
  auto configuration = valid_device_config("https://example.test");
  copy_text(configuration.mempool.expected_pool_slug, "example-pool");
  CHECK(device::validate_device_config(configuration).ok());
  copy_text(configuration.mempool.expected_pool_slug, "Example-Pool");
  CHECK_EQ(device::validate_device_config(configuration).code,
           device::ValidationCode::InvalidPoolSlug);
  return true;
}

TEST_CASE(device_config_restricts_plain_http_to_acknowledged_lan_hosts) {
  auto configuration = valid_device_config("http://192.168.1.20:3006");
  CHECK(!device::validate_device_config(configuration).ok());
  configuration.mempool.trusted_lan_http_acknowledged = true;
  CHECK(device::validate_device_config(configuration).ok());
  copy_text(configuration.mempool.base_url, "http://node.local");
  CHECK(device::validate_device_config(configuration).ok());
  copy_text(configuration.mempool.base_url, "http://[fd00::1]:3006");
  CHECK(device::validate_device_config(configuration).ok());
  copy_text(configuration.mempool.base_url, "http://public.example");
  CHECK(!device::validate_device_config(configuration).ok());
  return true;
}

TEST_CASE(device_config_validates_url_display_and_secret_edit_rules) {
  auto configuration = valid_device_config("HtTpS://[2001:db8::1]:443/base");
  CHECK(device::validate_device_config(configuration).ok());
  configuration.display_rotation_degrees = 45U;
  CHECK(!device::validate_device_config(configuration).ok());
  configuration.display_rotation_degrees = 270U;
  configuration.brightness_percent = 0U;
  CHECK(!device::validate_device_config(configuration).ok());

  char secret[device::kWifiSecretCapacity]{};
  CHECK(device::apply_blank_means_unchanged_secret("", "existing-secret", secret, sizeof(secret)));
  CHECK_EQ(std::strcmp(secret, "existing-secret"), 0);
  CHECK(device::apply_blank_means_unchanged_secret("new-secret", "existing-secret", secret,
                                                   sizeof(secret)));
  CHECK_EQ(std::strcmp(secret, "new-secret"), 0);
  return true;
}

TEST_CASE(tls_clock_requires_plausible_forward_only_provisioning) {
  std::uint32_t build_epoch = 0U;
  std::uint32_t http_epoch = 0U;
  CHECK(device::parse_iso8601_utc("2026-07-20T12:34:56Z", build_epoch));
  CHECK(device::parse_http_date("Mon, 20 Jul 2026 12:35:01 GMT", http_epoch));
  CHECK(http_epoch > build_epoch);
  CHECK(device::is_valid_provisioned_tls_epoch(http_epoch, build_epoch));
  CHECK(!device::is_valid_provisioned_tls_epoch(build_epoch - 1U, build_epoch));
  CHECK(!device::parse_iso8601_utc("2026-02-29T12:34:56Z", http_epoch));
  CHECK(!device::parse_http_date("Mon, 20 Jul 2026 12:35:01 UTC", http_epoch));

  auto configuration = valid_device_config("https://example.test");
  configuration.tls_clock_epoch_floor = 0U;
  CHECK(!device::validate_device_config(configuration).ok());
  return true;
}

TEST_CASE(tls_clock_runtime_advances_without_writing_before_six_hour_checkpoint) {
  using chainwatcher::config::TlsClockPersistenceMode;
  constexpr std::uint32_t persisted = 1'750'000'000U;

  const auto early = chainwatcher::config::plan_tls_clock_update(
      persisted + 60U, persisted, persisted, persisted, persisted,
      TlsClockPersistenceMode::RuntimeCheckpoint);
  CHECK(early.accepted);
  CHECK(early.advance_runtime);
  CHECK(!early.persist);

  const auto checkpoint = chainwatcher::config::plan_tls_clock_update(
      persisted + chainwatcher::config::kTlsClockCheckpointSeconds, persisted, persisted + 60U,
      persisted, persisted, TlsClockPersistenceMode::RuntimeCheckpoint);
  CHECK(checkpoint.accepted);
  CHECK(checkpoint.advance_runtime);
  CHECK(checkpoint.persist);

  // Recording a failed attempt as the checkpoint suppresses a per-poll NVS
  // retry loop while live time continues to move forward.
  const std::uint32_t failed_attempt = persisted + chainwatcher::config::kTlsClockCheckpointSeconds;
  const auto after_failed_write = chainwatcher::config::plan_tls_clock_update(
      failed_attempt + 60U, failed_attempt, failed_attempt, persisted, failed_attempt,
      TlsClockPersistenceMode::RuntimeCheckpoint);
  CHECK(after_failed_write.accepted);
  CHECK(after_failed_write.advance_runtime);
  CHECK(!after_failed_write.persist);

  CHECK(chainwatcher::config::tls_clock_persistence_allowed(checkpoint, true));
  CHECK(!chainwatcher::config::tls_clock_persistence_allowed(checkpoint, false));
  return true;
}

TEST_CASE(tls_clock_provisioning_persists_each_forward_authenticated_floor) {
  using chainwatcher::config::TlsClockPersistenceMode;
  constexpr std::uint32_t floor = 1'750'000'000U;
  const auto plan = chainwatcher::config::plan_tls_clock_update(
      floor + 1U, floor, floor, floor, floor, TlsClockPersistenceMode::ImmediateProvisioning);
  CHECK(plan.accepted);
  CHECK(plan.advance_runtime);
  CHECK(plan.persist);

  const auto invalid = chainwatcher::config::plan_tls_clock_update(
      chainwatcher::config::kMinimumPlausibleTlsEpoch - 1U, floor, floor, floor, floor,
      TlsClockPersistenceMode::ImmediateProvisioning);
  CHECK(!invalid.accepted);
  CHECK(!invalid.advance_runtime);
  CHECK(!invalid.persist);
  return true;
}

TEST_CASE(tls_clock_rejects_endpoint_time_poisoning_without_poll_ratcheting) {
  using namespace chainwatcher::config;
  constexpr std::uint32_t floor = 1'750'000'000U;

  TlsClockReference reference;
  reference.reset(floor, std::numeric_limits<std::uint32_t>::max() - 499U);
  reference.advance(500U);
  CHECK_EQ(reference.epoch(), floor + 1U);

  const std::uint32_t maximum_accepted =
      reference.epoch() + kMaximumAuthenticatedTlsClockLeadSeconds;
  const auto bounded = plan_tls_clock_update(maximum_accepted, reference.epoch(), floor, floor,
                                             floor, TlsClockPersistenceMode::RuntimeCheckpoint);
  CHECK(bounded.accepted);
  CHECK(!bounded.excessive_forward_advance);

  // Advancing the observed/runtime floor does not move the independent
  // reference, so another response cannot ratchet the accepted ceiling.
  const auto ratchet = plan_tls_clock_update(maximum_accepted + 1U, reference.epoch(),
                                             maximum_accepted, maximum_accepted, maximum_accepted,
                                             TlsClockPersistenceMode::RuntimeCheckpoint);
  CHECK(!ratchet.accepted);
  CHECK(ratchet.excessive_forward_advance);
  CHECK(!ratchet.advance_runtime);
  CHECK(!ratchet.persist);
  CHECK(!chainwatcher::net::tls_clock_seed_may_move_backward(
      chainwatcher::net::TlsClockSeedPolicy::ForwardOnly));
  CHECK(chainwatcher::net::tls_clock_seed_may_move_backward(
      chainwatcher::net::TlsClockSeedPolicy::ExplicitProvisioningRecovery));
  return true;
}

TEST_CASE(configuration_promotion_cleanup_failure_remains_committed) {
  using chainwatcher::config::StoreStatus;
  CHECK_EQ(chainwatcher::config::promotion_status_after_commit(StoreStatus::Ok), StoreStatus::Ok);
  const auto cleanup_failed =
      chainwatcher::config::promotion_status_after_commit(StoreStatus::StorageError);
  CHECK_EQ(cleanup_failed, StoreStatus::CommittedCleanupPending);
  CHECK(chainwatcher::config::promotion_committed(cleanup_failed));
  CHECK(!chainwatcher::config::promotion_committed(StoreStatus::StorageError));
  return true;
}

chainwatcher::net::ArrayFrameStatus frame_array(std::string_view input,
                                                std::array<char, 128>& captured) {
  chainwatcher::net::FirstObjectArrayFramer framer(captured.data(), captured.size(), 512U);
  for (const char byte : input) {
    const auto status = framer.push(byte);
    if (status != chainwatcher::net::ArrayFrameStatus::Reading) {
      return status;
    }
  }
  return framer.finish();
}

TEST_CASE(array_framer_consumes_the_complete_top_level_array) {
  using chainwatcher::net::ArrayFrameStatus;
  std::array<char, 128> captured{};
  CHECK_EQ(frame_array(" [ {\"id\":1,\"nested\":{\"ok\":true}}, {\"id\":2} ] ", captured),
           ArrayFrameStatus::Complete);
  CHECK_EQ(std::string(captured.data()), "{\"id\":1,\"nested\":{\"ok\":true}}");
  CHECK_EQ(frame_array("[{\"id\":1}", captured), ArrayFrameStatus::Truncated);
  CHECK_EQ(frame_array("[{\"id\":1}]x", captured), ArrayFrameStatus::Invalid);
  CHECK_EQ(frame_array("[{\"id\":1},]", captured), ArrayFrameStatus::Invalid);
  CHECK_EQ(frame_array("[{\"id\":1}{\"id\":2}]", captured), ArrayFrameStatus::Invalid);
  CHECK_EQ(frame_array("[{\"id\":1},{broken}]", captured), ArrayFrameStatus::Invalid);
  CHECK_EQ(frame_array("[{\"id\":1},{\"id\":2,\"id\":3}]", captured), ArrayFrameStatus::Invalid);
  CHECK_EQ(frame_array("[{\"id\":1},{\"value\":01}]", captured), ArrayFrameStatus::Invalid);
  CHECK_EQ(frame_array("[]", captured), ArrayFrameStatus::Empty);
  return true;
}

TEST_CASE(array_object_duplicate_keys_are_rejected_at_every_scope) {
  using chainwatcher::net::json_object_keys_are_unique;
  CHECK(json_object_keys_are_unique("{\"id\":1,\"nested\":{\"id\":2},\"items\":[{\"id\":3}]}"));
  CHECK(!json_object_keys_are_unique("{\"id\":1,\"id\":2}"));
  CHECK(!json_object_keys_are_unique("{\"nested\":{\"id\":1,\"id\":2}}"));
  CHECK(!json_object_keys_are_unique("{\"i\\u0064\":1}"));
  CHECK(!json_object_keys_are_unique("{\"wifi\":{\"ssid\":\"first\",\"ssid\":\"second\"}}"));
  return true;
}

TEST_CASE(probe_generation_rejects_late_results_from_an_older_probe) {
  chainwatcher::provisioning::ProbeGenerationGate gate;
  const std::uint32_t first = gate.begin();
  CHECK(gate.accepts(first));
  const std::uint32_t second = gate.begin();
  CHECK(second != first);
  CHECK(!gate.accepts(first));
  CHECK(gate.accepts(second));
  gate.invalidate();
  CHECK(!gate.accepts(second));
  return true;
}

TEST_CASE(portal_headers_are_bounded_before_any_body_is_read) {
  using namespace chainwatcher::provisioning;
  PortalRequestHeaders request{};
  const std::string bootstrap = "GET /api/session HTTP/1.1\r\n"
                                "Host: 192.168.4.1\r\n\r\n";
  CHECK_EQ(parse_portal_request_headers(bootstrap, request), PortalHeaderError::None);
  CHECK_EQ(request.method, PortalHttpMethod::Get);
  CHECK(!request.has_csrf_token);

  const std::string valid = "POST /api/probe HTTP/1.1\r\n"
                            "Host: 192.168.4.1\r\n"
                            "Origin: http://192.168.4.1\r\n"
                            "Content-Type: application/json\r\n"
                            "X-CSRF-Token: 00112233445566778899aabbccddeeff\r\n"
                            "Content-Length: 4096\r\n\r\n";
  CHECK_EQ(parse_portal_request_headers(valid, request), PortalHeaderError::None);
  CHECK_EQ(request.content_length, 4096U);
  CHECK_EQ(request.method, PortalHttpMethod::Post);

  std::string oversized = valid;
  const std::size_t length_at = oversized.find("4096");
  oversized.replace(length_at, 4U, "4097");
  CHECK_EQ(parse_portal_request_headers(oversized, request), PortalHeaderError::BodyTooLarge);

  const std::string duplicate = "POST /api/probe HTTP/1.1\r\n"
                                "Host: 192.168.4.1\r\n"
                                "Host: chainwatcher.local\r\n"
                                "Content-Length: 2\r\n\r\n";
  CHECK_EQ(parse_portal_request_headers(duplicate, request), PortalHeaderError::DuplicateHeader);

  const std::string chunked = "POST /api/probe HTTP/1.1\r\n"
                              "Host: 192.168.4.1\r\n"
                              "Transfer-Encoding: chunked\r\n\r\n";
  CHECK_EQ(parse_portal_request_headers(chunked, request),
           PortalHeaderError::TransferEncodingRejected);
  return true;
}

TEST_CASE(captive_discovery_redirects_only_safe_foreign_host_gets) {
  using chainwatcher::provisioning::classify_portal_host;
  using chainwatcher::provisioning::PortalHostPolicy;
  using chainwatcher::provisioning::PortalHttpMethod;
  CHECK_EQ(classify_portal_host(PortalHttpMethod::Get, "/generate_204", false),
           PortalHostPolicy::RedirectToFixedPortal);
  CHECK_EQ(classify_portal_host(PortalHttpMethod::Get, "/hotspot-detect.html", false),
           PortalHostPolicy::RedirectToFixedPortal);
  CHECK_EQ(classify_portal_host(PortalHttpMethod::Get, "/api/session", false),
           PortalHostPolicy::Reject);
  CHECK_EQ(classify_portal_host(PortalHttpMethod::Post, "/api/probe", false),
           PortalHostPolicy::Reject);
  CHECK_EQ(classify_portal_host(PortalHttpMethod::Get, "/api/session", true),
           PortalHostPolicy::Accept);
  return true;
}

TEST_CASE(device_payload_completeness_rejects_zero_confirmed_fields) {
  chainwatcher::net::DeviceConfirmedBlock confirmed{};
  std::memset(confirmed.hash_hex, '0', 64U);
  confirmed.hash_hex[0] = '1';
  confirmed.hash_hex[64] = '\0';
  confirmed.height = 900'000U;
  confirmed.source_timestamp = 1'750'000'000U;
  confirmed.transaction_count = 2'000U;
  confirmed.size_bytes = 1'500'000U;
  confirmed.weight_units = 3'800'000U;
  confirmed.valid = true;
  CHECK(chainwatcher::net::device_confirmed_is_complete(confirmed));
  const auto parsed_hash = chainwatcher::BlockHash::parse(confirmed.hash_hex);
  CHECK(parsed_hash.ok());
  CHECK(!parsed_hash.value().is_zero());

  chainwatcher::ConfirmedBlock normalized{};
  normalized.valid = true;
  normalized.hash = parsed_hash.value();
  normalized.height = chainwatcher::BlockHeight{confirmed.height};
  normalized.timestamp = chainwatcher::UnixSeconds{confirmed.source_timestamp};
  normalized.transaction_count = chainwatcher::TransactionCount{confirmed.transaction_count};
  normalized.size_bytes = confirmed.size_bytes;
  normalized.weight = chainwatcher::WeightUnits{confirmed.weight_units};
  normalized.capabilities.add(chainwatcher::Capability::Hash);
  normalized.capabilities.add(chainwatcher::Capability::Height);
  normalized.capabilities.add(chainwatcher::Capability::Timestamp);
  normalized.capabilities.add(chainwatcher::Capability::TransactionCount);
  normalized.capabilities.add(chainwatcher::Capability::Weight);
  CHECK(chainwatcher::validate_confirmed(normalized).ok());

  confirmed.hash_hex[0] = '0';
  CHECK(!chainwatcher::net::device_confirmed_is_complete(confirmed));
  confirmed.hash_hex[0] = '1';
  confirmed.weight_units = 0U;
  CHECK(!chainwatcher::net::device_confirmed_is_complete(confirmed));
  confirmed.weight_units = 3'800'000U;
  confirmed.transaction_count = 0U;
  CHECK(!chainwatcher::net::device_confirmed_is_complete(confirmed));

  chainwatcher::net::DeviceProjectedBlock projection{};
  projection.block_size_bytes = 1'500'000U;
  projection.block_vsize = 900'000U;
  projection.transaction_count = 2'000U;
  projection.fee_bands.count = chainwatcher::kFeeBandCount;
  projection.valid = true;
  CHECK(chainwatcher::net::device_projection_is_complete(projection));
  projection.block_vsize = 0U;
  CHECK(!chainwatcher::net::device_projection_is_complete(projection));

  projection = {};
  projection.empty = true;
  CHECK(chainwatcher::net::device_projection_is_empty(projection));
  CHECK(!chainwatcher::net::device_projection_is_complete(projection));
  projection.transaction_count = 1U;
  CHECK(!chainwatcher::net::device_projection_is_empty(projection));
  return true;
}

TEST_CASE(bounded_http_endpoint_rejects_every_invalid_explicit_port_form) {
  using namespace chainwatcher::net;
  BoundedHttpEndpoint endpoint{};
  CHECK_EQ(parse_bounded_http_endpoint("https://node.example:443/api", endpoint),
           HttpEndpointParseStatus::Ok);
  CHECK_EQ(endpoint.port, 443U);
  CHECK_EQ(std::string(endpoint.host.data()), "node.example");
  CHECK_EQ(parse_bounded_http_endpoint("http://192.168.1.10:3006/api", endpoint),
           HttpEndpointParseStatus::Ok);
  CHECK_EQ(endpoint.port, 3006U);
  CHECK_EQ(parse_bounded_http_endpoint("https://[2001:db8::1]:8443/api", endpoint),
           HttpEndpointParseStatus::Ok);
  CHECK(endpoint.bracketed_ipv6);
  CHECK_EQ(endpoint.port, 8443U);

  const std::array<std::string_view, 6U> invalid_ports = {"", "0", "+1", "-1", "service", "65536"};
  const std::array<std::string_view, 3U> authorities = {
      "node.example:", "192.168.1.10:", "[2001:db8::1]:"};
  for (const std::string_view authority : authorities) {
    for (const std::string_view port : invalid_ports) {
      const std::string url =
          std::string("https://") + std::string(authority) + std::string(port) + "/api";
      CHECK_EQ(parse_bounded_http_endpoint(url, endpoint), HttpEndpointParseStatus::InvalidPort);
    }
  }
  CHECK_EQ(parse_bounded_http_endpoint("https://node.example:99999999999999999999/api", endpoint),
           HttpEndpointParseStatus::InvalidPort);
  return true;
}

TEST_CASE(plain_http_resolved_address_policy_accepts_only_local_ipv4_ranges) {
  using chainwatcher::net::is_trusted_lan_ipv4;
  CHECK(is_trusted_lan_ipv4(10U, 1U, 2U, 3U));
  CHECK(is_trusted_lan_ipv4(127U, 0U, 0U, 1U));
  CHECK(is_trusted_lan_ipv4(172U, 16U, 0U, 1U));
  CHECK(is_trusted_lan_ipv4(172U, 31U, 255U, 254U));
  CHECK(is_trusted_lan_ipv4(192U, 168U, 1U, 5U));
  CHECK(is_trusted_lan_ipv4(169U, 254U, 5U, 6U));
  CHECK(!is_trusted_lan_ipv4(172U, 15U, 1U, 1U));
  CHECK(!is_trusted_lan_ipv4(192U, 169U, 1U, 1U));
  CHECK(!is_trusted_lan_ipv4(203U, 0U, 113U, 10U));
  return true;
}

TEST_CASE(probe_stage_policy_reports_the_exact_failed_transport_stage) {
  using namespace chainwatcher;
  const auto expect_failure_at = [](const net::DevicePollStage stage,
                                    const std::size_t expected_index) {
    provisioning::ProbeReport report;
    report.stages[0].status = provisioning::ProbeStageStatus::Passed;
    provisioning::apply_device_poll_failure(report, stage, true);
    CHECK_EQ(report.stages[expected_index].status, provisioning::ProbeStageStatus::Failed);
    for (std::size_t index = 1U; index < expected_index; ++index) {
      CHECK_EQ(report.stages[index].status, provisioning::ProbeStageStatus::Passed);
    }
    if (expected_index + 1U < 7U) {
      CHECK_EQ(report.stages[expected_index + 1U].status, provisioning::ProbeStageStatus::Pending);
    }
    return true;
  };
  CHECK(expect_failure_at(net::DevicePollStage::Dns, 1U));
  CHECK(expect_failure_at(net::DevicePollStage::Tcp, 2U));
  CHECK(expect_failure_at(net::DevicePollStage::Tls, 3U));
  CHECK(expect_failure_at(net::DevicePollStage::Http, 4U));
  CHECK(expect_failure_at(net::DevicePollStage::Schema, 5U));

  provisioning::ProbeReport no_wifi;
  no_wifi.stages[0].status = provisioning::ProbeStageStatus::Passed;
  provisioning::apply_device_poll_failure(no_wifi, net::DevicePollStage::Wifi, true);
  CHECK_EQ(no_wifi.stages[1].status, provisioning::ProbeStageStatus::Failed);

  provisioning::ProbeReport invalid;
  invalid.stages[0].status = provisioning::ProbeStageStatus::Passed;
  provisioning::apply_device_poll_failure(invalid, net::DevicePollStage::Validation, true);
  CHECK_EQ(invalid.stages[0].status, provisioning::ProbeStageStatus::Failed);

  provisioning::ProbeReport secure;
  secure.stages[0].status = provisioning::ProbeStageStatus::Passed;
  provisioning::apply_device_poll_failure(secure, net::DevicePollStage::Tls, true);
  CHECK_EQ(secure.stages[1].status, provisioning::ProbeStageStatus::Passed);
  CHECK_EQ(secure.stages[2].status, provisioning::ProbeStageStatus::Passed);
  CHECK_EQ(secure.stages[3].status, provisioning::ProbeStageStatus::Failed);
  CHECK_EQ(secure.stages[4].status, provisioning::ProbeStageStatus::Pending);

  provisioning::ProbeReport plain;
  plain.stages[0].status = provisioning::ProbeStageStatus::Passed;
  provisioning::apply_device_poll_failure(plain, net::DevicePollStage::Http, false);
  CHECK_EQ(plain.stages[1].status, provisioning::ProbeStageStatus::Passed);
  CHECK_EQ(plain.stages[2].status, provisioning::ProbeStageStatus::Passed);
  CHECK_EQ(plain.stages[3].status, provisioning::ProbeStageStatus::NotApplicable);
  CHECK_EQ(plain.stages[4].status, provisioning::ProbeStageStatus::Failed);
  CHECK_EQ(plain.stages[5].status, provisioning::ProbeStageStatus::Pending);
  return true;
}

chainwatcher::net::HttpResponseHeadStatus
parse_response_head(std::string_view wire,
                    chainwatcher::net::BoundedHttpResponseHeadParser& parser) {
  for (const char byte : wire) {
    const auto status = parser.push(byte);
    if (status != chainwatcher::net::HttpResponseHeadStatus::Reading) {
      return status;
    }
  }
  return parser.finish();
}

TEST_CASE(bounded_http_response_head_enforces_framing_and_header_limits) {
  using namespace chainwatcher::net;
  BoundedHttpResponseHeadParser content_length;
  CHECK_EQ(parse_response_head("HTTP/1.1 200 OK\r\n"
                               "Content-Length: 10\r\n"
                               "Date: Mon, 20 Jul 2026 12:00:00 GMT\r\n"
                               "Retry-After: 120\r\n\r\n",
                               content_length),
           HttpResponseHeadStatus::Complete);
  CHECK(content_length.head().has_content_length);
  CHECK_EQ(content_length.head().content_length, 10U);
  CHECK_EQ(std::string(content_length.head().retry_after.data()), "120");

  BoundedHttpResponseHeadParser chunked;
  CHECK_EQ(parse_response_head("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n", chunked),
           HttpResponseHeadStatus::Complete);
  CHECK(chunked.head().chunked_transfer);

  BoundedHttpResponseHeadParser conflict;
  CHECK_EQ(parse_response_head("HTTP/1.1 200 OK\r\nContent-Length: 10\r\n"
                               "Transfer-Encoding: chunked\r\n\r\n",
                               conflict),
           HttpResponseHeadStatus::ConflictingBodyFraming);
  BoundedHttpResponseHeadParser duplicate;
  CHECK_EQ(parse_response_head("HTTP/1.1 200 OK\r\nContent-Length: 10\r\n"
                               "Content-Length: 10\r\n\r\n",
                               duplicate),
           HttpResponseHeadStatus::DuplicateCriticalHeader);
  BoundedHttpResponseHeadParser unsupported;
  CHECK_EQ(parse_response_head("HTTP/1.1 200 OK\r\nTransfer-Encoding: gzip, chunked\r\n\r\n",
                               unsupported),
           HttpResponseHeadStatus::UnsupportedTransferCoding);

  HttpResponseHeadLimits small_limits;
  small_limits.maximum_head_bytes = 48U;
  small_limits.maximum_line_bytes = 16U;
  small_limits.maximum_header_count = 2U;
  BoundedHttpResponseHeadParser oversized_line(small_limits);
  CHECK_EQ(parse_response_head("HTTP/1.1 200 OK with-an-oversized-reason\r\n\r\n", oversized_line),
           HttpResponseHeadStatus::LineTooLong);
  BoundedHttpResponseHeadParser invalid_length;
  CHECK_EQ(parse_response_head("HTTP/1.1 200 OK\r\nContent-Length: +10\r\n\r\n", invalid_length),
           HttpResponseHeadStatus::InvalidContentLength);

  HttpResponseHeadLimits aggregate_limits;
  aggregate_limits.maximum_head_bytes = 24U;
  BoundedHttpResponseHeadParser aggregate(aggregate_limits);
  CHECK_EQ(parse_response_head("HTTP/1.1 200 OK\r\nX: 1234567890\r\n\r\n", aggregate),
           HttpResponseHeadStatus::HeadTooLarge);

  HttpResponseHeadLimits count_limits;
  count_limits.maximum_header_count = 1U;
  BoundedHttpResponseHeadParser count(count_limits);
  CHECK_EQ(parse_response_head("HTTP/1.1 200 OK\r\nX-One: 1\r\nX-Two: 2\r\n\r\n", count),
           HttpResponseHeadStatus::TooManyHeaders);

  HttpResponseHeadLimits body_limits;
  body_limits.maximum_body_bytes = 9U;
  BoundedHttpResponseHeadParser body(body_limits);
  CHECK_EQ(parse_response_head("HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\n", body),
           HttpResponseHeadStatus::BodyTooLarge);
  return true;
}

TEST_CASE(chunked_decoder_never_exposes_metadata_or_trailers_to_json) {
  using namespace chainwatcher::net;
  const std::string wire = "3\r\n[{\"\r\n"
                           "4\r\nid\":\r\n"
                           "3\r\n1}]\r\n"
                           "0\r\nX-Synthetic: ok\r\n\r\n";
  const std::array<std::size_t, 7U> network_chunks = {1U, 2U, 5U, 3U, 8U, 1U, 13U};
  for (const std::size_t split : network_chunks) {
    BoundedChunkedBodyDecoder decoder;
    std::string decoded;
    for (std::size_t offset = 0U; offset < wire.size();) {
      const std::size_t end = std::min(wire.size(), offset + split);
      while (offset < end) {
        const ChunkedByteResult result = decoder.push(wire[offset++]);
        CHECK(result.status == ChunkedBodyStatus::Reading ||
              result.status == ChunkedBodyStatus::Complete);
        if (result.has_decoded_byte)
          decoded.push_back(result.decoded_byte);
      }
    }
    CHECK_EQ(decoder.status(), ChunkedBodyStatus::Complete);
    CHECK_EQ(decoded, "[{\"id\":1}]");
  }

  ChunkedBodyLimits limits;
  limits.maximum_chunk_bytes = 4U;
  BoundedChunkedBodyDecoder oversized(limits);
  CHECK_EQ(oversized.push('5').status, ChunkedBodyStatus::Reading);
  CHECK_EQ(oversized.push('\r').status, ChunkedBodyStatus::Reading);
  CHECK_EQ(oversized.push('\n').status, ChunkedBodyStatus::ChunkTooLarge);

  BoundedChunkedBodyDecoder truncated;
  for (const char byte : std::string_view("1\r\n[\r\n0\r\n")) {
    static_cast<void>(truncated.push(byte));
  }
  CHECK_EQ(truncated.finish(), ChunkedBodyStatus::Truncated);
  return true;
}

TEST_CASE(single_request_deadline_bounds_dns_tls_and_poll_delays) {
  using namespace chainwatcher::net;
  const RequestDeadline deadline(100U, kDeviceHttpRequestBudgetMs);
  const std::uint32_t after_dns = 100U + kArduinoDnsBlockingCeilingMs;
  CHECK(!deadline.expired(after_dns));
  CHECK_EQ(deadline.remaining_ms(after_dns), 14'000U);
  CHECK_EQ(deadline.stage_budget_ms(after_dns, 5'000U), 5'000U);
  CHECK(deadline.expired(100U + kDeviceHttpRequestBudgetMs));

  const TlsStageBudgets tls = partition_tls_stage_budgets(8'999U);
  CHECK(tls.feasible());
  CHECK_EQ(tls.connect_timeout_seconds, 2U);
  CHECK_EQ(tls.handshake_timeout_seconds, 4U);
  CHECK((2U * tls.connect_timeout_seconds) + tls.handshake_timeout_seconds <= 8U);
  CHECK(!partition_tls_stage_budgets(2'999U).feasible());

  const PollDelayDecision bounded = bounded_poll_delay(deadline, 45'098U, 45'095U, 10U, 20U);
  CHECK_EQ(bounded.delay_ms, 2U);
  const PollDelayDecision inactive = bounded_poll_delay(deadline, 1'000U, 900U, 100U, 1U);
  CHECK(inactive.inactivity_expired);

  const RequestDeadline wrapped(std::numeric_limits<std::uint32_t>::max() - 10U, 20U);
  CHECK_EQ(wrapped.remaining_ms(5U), 4U);
  CHECK(wrapped.expired(9U));
  return true;
}

TEST_CASE(retry_after_accepts_delta_or_authenticated_date_without_clipping) {
  using namespace chainwatcher::net;
  CHECK_EQ(parse_retry_after("7200", 0U).delay_seconds, 7'200U);
  CHECK_EQ(parse_retry_after("86401", 0U).status, RetryAfterStatus::OverHorizon);
  CHECK_EQ(parse_retry_after("12seconds", 0U).status, RetryAfterStatus::Malformed);

  std::uint32_t reference = 0U;
  CHECK(chainwatcher::config::parse_http_date("Mon, 20 Jul 2026 12:00:00 GMT", reference));
  const RetryAfterResult dated = parse_retry_after("Mon, 20 Jul 2026 14:00:00 GMT", reference);
  CHECK(dated.accepted());
  CHECK_EQ(dated.delay_seconds, 7'200U);
  CHECK_EQ(parse_retry_after("Mon, 20 Jul 2026 14:00:00 GMT", 0U).status,
           RetryAfterStatus::ReferenceTimeRequired);
  const RetryAfterResult elapsed = parse_retry_after("Mon, 20 Jul 2026 11:00:00 GMT", reference);
  CHECK(elapsed.accepted());
  CHECK_EQ(elapsed.delay_seconds, 0U);
  return true;
}

TEST_CASE(device_array_framing_accepts_only_empty_projection_responses) {
  using namespace chainwatcher::net;
  const auto projection =
      classify_device_array_frame(DevicePollKind::Projection, ArrayFrameStatus::Empty, false);
  CHECK_EQ(projection.error, DevicePollError::None);
  CHECK(projection.empty_projection);
  CHECK(!projection.parse_first_object);

  const auto confirmed =
      classify_device_array_frame(DevicePollKind::Confirmed, ArrayFrameStatus::Empty, false);
  CHECK_EQ(confirmed.error, DevicePollError::EmptyArray);
  CHECK(!confirmed.empty_projection);

  const auto complete =
      classify_device_array_frame(DevicePollKind::Projection, ArrayFrameStatus::Complete, false);
  CHECK_EQ(complete.error, DevicePollError::None);
  CHECK(complete.parse_first_object);

  const auto timed_out =
      classify_device_array_frame(DevicePollKind::Projection, ArrayFrameStatus::Empty, true);
  CHECK_EQ(timed_out.error, DevicePollError::ResponseTimedOut);
  CHECK(!timed_out.empty_projection);
  return true;
}

TEST_CASE(runtime_poll_completion_clears_flight_before_later_processing) {
  chainwatcher::net::DevicePollFlightTracker tracker;
  tracker.mark_submitted(true, true);
  CHECK(tracker.projection_in_flight());
  CHECK(tracker.confirmed_in_flight());
  tracker.complete(chainwatcher::net::DevicePollKind::Confirmed);
  CHECK(tracker.projection_in_flight());
  CHECK(!tracker.confirmed_in_flight());
  tracker.complete(chainwatcher::net::DevicePollKind::Projection);
  CHECK(!tracker.projection_in_flight());

  tracker.mark_submitted(true, true);
  tracker.reset();
  CHECK(!tracker.projection_in_flight());
  CHECK(!tracker.confirmed_in_flight());

  chainwatcher::net::DeviceRuntimeGenerationGate generation;
  const std::uint32_t first = generation.current();
  CHECK(generation.accepts(first));
  generation.invalidate();
  CHECK(!generation.accepts(first));
  CHECK(generation.accepts(generation.current()));
  return true;
}

TEST_CASE(device_retry_respects_poll_minima_and_permanent_failures) {
  using namespace chainwatcher::net;
  const auto tip = device_retry_decision(DevicePollKind::Confirmed,
                                         DevicePollError::TransportFailed, 0U, 1U, 0U, 15U, 500U);
  CHECK_EQ(tip.classification, DeviceRetryClass::Transient);
  CHECK(tip.delay_ms >= 15'000U);

  const auto projection = device_retry_decision(
      DevicePollKind::Projection, DevicePollError::TransportFailed, 0U, 1U, 0U, 60U, 0U);
  CHECK(projection.delay_ms >= 60'000U);

  const auto rate_limited = device_retry_decision(
      DevicePollKind::Confirmed, DevicePollError::RateLimited, 429U, 1U, 120U, 15U, 0U);
  CHECK_EQ(rate_limited.classification, DeviceRetryClass::RateLimited);
  CHECK_EQ(rate_limited.delay_ms, 120'000U);

  const auto long_rate_limit = device_retry_decision(
      DevicePollKind::Confirmed, DevicePollError::RateLimited, 429U, 1U, 7'200U, 15U, 0U);
  CHECK_EQ(long_rate_limit.delay_ms, 7'200'000U);

  const auto configured_hour = device_retry_decision(
      DevicePollKind::Confirmed, DevicePollError::TransportFailed, 0U, 1U, 0U, 3'600U, 0U);
  CHECK_EQ(configured_hour.delay_ms, 3'600'000U);

  const auto authentication = device_retry_decision(
      DevicePollKind::Confirmed, DevicePollError::HttpStatus, 401U, 1U, 0U, 15U, 0U);
  CHECK_EQ(authentication.classification, DeviceRetryClass::Permanent);
  CHECK_EQ(authentication.delay_ms, 900'000U);

  const auto invalid_schema = device_retry_decision(
      DevicePollKind::Projection, DevicePollError::InvalidSchema, 200U, 1U, 0U, 60U, 0U);
  CHECK_EQ(invalid_schema.classification, DeviceRetryClass::Permanent);
  CHECK_EQ(invalid_schema.delay_ms, 900'000U);
  return true;
}

TEST_CASE(lovyangfx_adapter_is_explicitly_unsupported_without_verified_pins) {
  using namespace chainwatcher::board;
  static_assert(!is_release_display_profile(kEsp32DevHeadless));
  CHECK_EQ(std::string_view(kEsp32DevHeadless.id), "esp32dev-headless");
  CHECK_EQ(std::string_view(kEsp32DevHeadless.chip_family), "esp32");
  CHECK_EQ(kEsp32DevHeadless.minimum_flash_bytes, 4U * 1024U * 1024U);
  CHECK_EQ(std::string_view(kEsp32DevHeadless.partition_layout_id), "prototype-4mb-v1");
  CHECK_EQ(kEsp32DevHeadless.display, DisplayAvailability::None);
  CHECK_EQ(kEsp32DevHeadless.display_width, 0U);
  CHECK_EQ(kEsp32DevHeadless.display_height, 0U);
  CHECK_EQ(kLovyanGfxTemplateStatus, LovyanGfxProfileStatus::UnsupportedUntilPinsAreVerified);
  CHECK_EQ(LovyanGfxCanvasAdapter::availability(),
           LovyanGfxAdapterAvailability::UnsupportedMissingVerifiedProfile);
  CHECK(LovyanGfxCanvasAdapter::unsupported_reason().find("unsupported_in_prototype") !=
        std::string_view::npos);
  return true;
}

} // namespace
