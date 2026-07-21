// SPDX-License-Identifier: Apache-2.0
#include "chainwatcher/sources/mempool_api.hpp"

#include <charconv>

#include "chainwatcher/config/tls_clock.hpp"
#include "chainwatcher/net/bounded_json.hpp"
#include "chainwatcher/net/mempool_payload.hpp"

namespace chainwatcher {
namespace {

[[nodiscard]] Error schema_error(std::string message) {
  return Error::make(ErrorCode::MalformedPayload, "mempool_schema", std::move(message));
}

[[nodiscard]] std::string network_prefix(const Network network) {
  switch (network) {
  case Network::Mainnet:
    return {};
  case Network::Testnet:
    return "/testnet";
  case Network::Testnet4:
    return "/testnet4";
  case Network::Signet:
    return "/signet";
  }
  return {};
}

[[nodiscard]] bool local_http_host(const ParsedUrl& parsed) {
  if (parsed.bracketed_ipv6) {
    return parsed.host == "::1" || parsed.host.rfind("fc", 0U) == 0U ||
           parsed.host.rfind("fd", 0U) == 0U || parsed.host.rfind("fe8", 0U) == 0U ||
           parsed.host.rfind("fe9", 0U) == 0U || parsed.host.rfind("fea", 0U) == 0U ||
           parsed.host.rfind("feb", 0U) == 0U;
  }
  if (parsed.host == "localhost" ||
      (parsed.host.size() > 4U && parsed.host.substr(parsed.host.size() - 4U) == ".lan") ||
      (parsed.host.size() > 6U && parsed.host.substr(parsed.host.size() - 6U) == ".local")) {
    return true;
  }
  if (!is_valid_ipv4(parsed.host)) {
    return false;
  }
  const auto first_end = parsed.host.find('.');
  const auto second_end = parsed.host.find('.', first_end + 1U);
  unsigned first = 0;
  unsigned second = 0;
  const auto first_text = std::string_view(parsed.host).substr(0U, first_end);
  const auto second_text =
      std::string_view(parsed.host).substr(first_end + 1U, second_end - first_end - 1U);
  const auto first_converted =
      std::from_chars(first_text.data(), first_text.data() + first_text.size(), first);
  const auto second_converted =
      std::from_chars(second_text.data(), second_text.data() + second_text.size(), second);
  if (first_converted.ec != std::errc{} || second_converted.ec != std::errc{}) {
    return false;
  }
  return first == 10U || first == 127U || (first == 169U && second == 254U) ||
         (first == 172U && second >= 16U && second <= 31U) || (first == 192U && second == 168U);
}

[[nodiscard]] ProbeResult source_probe(const MempoolApiConfiguration& configuration) {
  ProbeResult probe;
  probe.supported = true;
  const auto paths = build_mempool_endpoint_paths(configuration);
  probe.stages.push_back(ProbeStage{
      "validation", static_cast<bool>(paths), paths ? ErrorCode::None : paths.error().code,
      paths ? "configuration and provider-neutral paths are valid" : paths.error().message});
  probe.usable = static_cast<bool>(paths);
  probe.capabilities.add(Capability::Height);
  probe.capabilities.add(Capability::TransactionCount);
  probe.capabilities.add(Capability::VirtualSize);
  probe.capabilities.add(Capability::FeeDistribution);
  return probe;
}

[[nodiscard]] Result<HttpResponse> perform_get(IHttpClient& client, const std::string& url) {
  HttpRequest request;
  request.url = url;
  request.follow_redirects = false;
  request.limits = HttpLimits{};
  return client.get(request);
}

[[nodiscard]] Error http_error(const HttpResponse& response) {
  const auto classification = classify_http_status(response.status);
  ErrorCode code = ErrorCode::Transport;
  if (classification == RetryClass::RateLimited)
    code = ErrorCode::RateLimited;
  if (classification == RetryClass::Authentication)
    code = ErrorCode::Authentication;
  if (classification == RetryClass::Incompatible)
    code = ErrorCode::Incompatible;
  return Error::make(code, "http",
                     "mempool-compatible API returned HTTP " + std::to_string(response.status));
}

[[nodiscard]] std::optional<std::uint64_t>
authenticated_response_epoch(const HttpResponse& response) {
  if (response.tls != TlsStatus::Verified)
    return std::nullopt;
  std::uint32_t epoch = 0U;
  return config::parse_http_date(response.header("Date"), epoch)
             ? std::optional<std::uint64_t>{epoch}
             : std::nullopt;
}

} // namespace

Result<MempoolEndpointPaths>
build_mempool_endpoint_paths(const MempoolApiConfiguration& configuration) {
  const auto parsed = parse_endpoint_url(configuration.base_url, "https", "http");
  if (!parsed) {
    return Result<MempoolEndpointPaths>::failure(parsed.error());
  }
  if (!parsed.value().secure && !configuration.trusted_lan_http_acknowledged) {
    return Result<MempoolEndpointPaths>::failure(
        Error::make(ErrorCode::InvalidConfiguration, "url",
                    "trusted-LAN HTTP must be acknowledged; no HTTPS downgrade is performed"));
  }
  if (!parsed.value().secure && !local_http_host(parsed.value())) {
    return Result<MempoolEndpointPaths>::failure(Error::make(
        ErrorCode::InvalidConfiguration, "url", "plain HTTP is restricted to local/private hosts"));
  }
  if (parsed.value().host == "mempool.space" && !configuration.public_service_selected) {
    return Result<MempoolEndpointPaths>::failure(
        Error::make(ErrorCode::InvalidConfiguration, "url",
                    "mempool.space access requires explicit public-service selection"));
  }
  if (configuration.public_service_selected &&
      (parsed.value().host != "mempool.space" || !parsed.value().secure)) {
    return Result<MempoolEndpointPaths>::failure(
        Error::make(ErrorCode::InvalidConfiguration, "url",
                    "the public preset is bound to verified HTTPS at mempool.space"));
  }
  std::string base = configuration.base_url;
  while (base.size() > 1U && base.back() == '/') {
    base.pop_back();
  }
  const std::string prefix = network_prefix(configuration.network);
  return Result<MempoolEndpointPaths>::success(
      MempoolEndpointPaths{base + prefix + "/api/v1/fees/mempool-blocks",
                           base + prefix + "/api/v1/blocks", parsed.value().secure});
}

Result<CandidateBlock> parse_mempool_projection(const std::string_view payload,
                                                const ConfirmedBlock* confirmed_tip,
                                                const std::string_view source_identity) {
  const auto decoded = net::decode_mempool_projection_array(payload);
  if (!decoded) {
    return Result<CandidateBlock>::failure(decoded.error());
  }
  return net::normalize_mempool_projection(decoded.value(), confirmed_tip, source_identity);
}

Result<ConfirmedBlock> parse_mempool_confirmed_blocks(const std::string_view payload) {
  const auto decoded = net::decode_mempool_confirmed_array(payload);
  if (!decoded) {
    return Result<ConfirmedBlock>::failure(decoded.error());
  }
  return net::normalize_mempool_confirmed(decoded.value());
}

Result<std::pair<CandidateBlock, ConfirmedBlock>>
parse_combined_mempool_fixture(const std::string_view payload,
                               const std::string_view source_identity) {
  JsonLimits limits;
  limits.maximum_bytes = 65'536U;
  limits.maximum_values = 512U;
  const auto parsed = parse_bounded_json(payload, limits);
  if (!parsed || parsed.value().type != JsonValue::Type::Object) {
    return Result<std::pair<CandidateBlock, ConfirmedBlock>>::failure(
        parsed ? schema_error("combined fixture must be an object") : parsed.error());
  }
  const auto* projections = parsed.value().find("projected");
  const auto* blocks = parsed.value().find("blocks");
  if (projections == nullptr || blocks == nullptr) {
    return Result<std::pair<CandidateBlock, ConfirmedBlock>>::failure(
        schema_error("combined fixture requires projected and blocks members"));
  }
  if (projections->type != JsonValue::Type::Array || blocks->type != JsonValue::Type::Array ||
      blocks->array.empty()) {
    return Result<std::pair<CandidateBlock, ConfirmedBlock>>::failure(
        schema_error("combined fixture arrays have an invalid shape"));
  }
  const auto confirmed_payload = net::decode_mempool_confirmed_value(blocks->array.front());
  if (!confirmed_payload) {
    return Result<std::pair<CandidateBlock, ConfirmedBlock>>::failure(confirmed_payload.error());
  }
  const auto confirmed = net::normalize_mempool_confirmed(confirmed_payload.value());
  if (!confirmed) {
    return Result<std::pair<CandidateBlock, ConfirmedBlock>>::failure(confirmed.error());
  }
  net::MempoolProjectionPayload projection_payload;
  if (projections->array.empty()) {
    projection_payload.empty = true;
  } else {
    const auto decoded = net::decode_mempool_projection_value(projections->array.front());
    if (!decoded) {
      return Result<std::pair<CandidateBlock, ConfirmedBlock>>::failure(decoded.error());
    }
    projection_payload = decoded.value();
  }
  const auto candidate =
      net::normalize_mempool_projection(projection_payload, &confirmed.value(), source_identity);
  if (!candidate) {
    return Result<std::pair<CandidateBlock, ConfirmedBlock>>::failure(candidate.error());
  }
  return Result<std::pair<CandidateBlock, ConfirmedBlock>>::success(
      std::make_pair(candidate.value(), confirmed.value()));
}

MempoolApiWorkSource::MempoolApiWorkSource(MempoolApiConfiguration configuration,
                                           IHttpClient& client)
    : configuration_(std::move(configuration)), client_(client) {}

ProbeResult MempoolApiWorkSource::probe() {
  return source_probe(configuration_);
}

Result<CandidateBlock> MempoolApiWorkSource::fetch_candidate(const ConfirmedBlock* confirmed_tip) {
  const auto paths = build_mempool_endpoint_paths(configuration_);
  if (!paths) {
    health_ = SourceHealth::Failed;
    return Result<CandidateBlock>::failure(paths.error());
  }
  auto response = perform_get(client_, paths.value().projection_url);
  if (!response) {
    consecutive_successes_ = 0U;
    health_ = SourceHealth::Failed;
    last_retry_ = retry_.decide(RetryClass::Transient);
    return Result<CandidateBlock>::failure(response.error());
  }
  last_payload_bytes_ = response.value().body.size();
  if (paths.value().secure && response.value().tls != TlsStatus::Verified) {
    consecutive_successes_ = 0U;
    health_ = SourceHealth::Failed;
    return Result<CandidateBlock>::failure(
        Error::make(ErrorCode::Tls, "tls", "HTTPS response was not certificate-verified"));
  }
  const auto classification = classify_http_status(response.value().status);
  if (classification != RetryClass::Success) {
    consecutive_successes_ = 0U;
    health_ = classification == RetryClass::RateLimited ? SourceHealth::RateLimited
                                                        : SourceHealth::Failed;
    last_retry_ = retry_.decide(classification,
                                parse_retry_after(response.value().header("Retry-After"),
                                                  authenticated_response_epoch(response.value())));
    return Result<CandidateBlock>::failure(http_error(response.value()));
  }
  const auto candidate = parse_mempool_projection(
      response.value().body, confirmed_tip,
      configuration_.public_service_selected ? "mempool.space" : "self-hosted API");
  if (!candidate) {
    consecutive_successes_ = 0U;
    health_ = SourceHealth::Failed;
    return candidate;
  }
  if (consecutive_successes_ < 3U) {
    ++consecutive_successes_;
  }
  if (consecutive_successes_ >= 3U) {
    retry_.note_sustained_success();
  }
  health_ = SourceHealth::Healthy;
  last_retry_ = {};
  return candidate;
}

MempoolApiChainSource::MempoolApiChainSource(MempoolApiConfiguration configuration,
                                             IHttpClient& client)
    : configuration_(std::move(configuration)), client_(client) {}

ProbeResult MempoolApiChainSource::probe() {
  return source_probe(configuration_);
}

Result<ConfirmedBlock> MempoolApiChainSource::fetch_tip() {
  const auto paths = build_mempool_endpoint_paths(configuration_);
  if (!paths) {
    health_ = SourceHealth::Failed;
    return Result<ConfirmedBlock>::failure(paths.error());
  }
  auto response = perform_get(client_, paths.value().blocks_url);
  if (!response) {
    consecutive_successes_ = 0U;
    health_ = SourceHealth::Failed;
    last_retry_ = retry_.decide(RetryClass::Transient);
    return Result<ConfirmedBlock>::failure(response.error());
  }
  last_payload_bytes_ = response.value().body.size();
  if (paths.value().secure && response.value().tls != TlsStatus::Verified) {
    consecutive_successes_ = 0U;
    health_ = SourceHealth::Failed;
    return Result<ConfirmedBlock>::failure(
        Error::make(ErrorCode::Tls, "tls", "HTTPS response was not certificate-verified"));
  }
  const auto classification = classify_http_status(response.value().status);
  if (classification != RetryClass::Success) {
    consecutive_successes_ = 0U;
    health_ = classification == RetryClass::RateLimited ? SourceHealth::RateLimited
                                                        : SourceHealth::Failed;
    last_retry_ = retry_.decide(classification,
                                parse_retry_after(response.value().header("Retry-After"),
                                                  authenticated_response_epoch(response.value())));
    return Result<ConfirmedBlock>::failure(http_error(response.value()));
  }
  const auto confirmed = parse_mempool_confirmed_blocks(response.value().body);
  if (!confirmed) {
    consecutive_successes_ = 0U;
    health_ = SourceHealth::Failed;
    return confirmed;
  }
  if (consecutive_successes_ < 3U) {
    ++consecutive_successes_;
  }
  if (consecutive_successes_ >= 3U) {
    retry_.note_sustained_success();
  }
  health_ = SourceHealth::Healthy;
  last_retry_ = {};
  return confirmed;
}

} // namespace chainwatcher
