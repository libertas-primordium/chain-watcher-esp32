// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <optional>
#include <string>
#include <string_view>

#include "chainwatcher/config/config.hpp"
#include "chainwatcher/net/http.hpp"
#include "chainwatcher/net/retry_policy.hpp"
#include "chainwatcher/sources/interfaces.hpp"

namespace chainwatcher {

struct MempoolEndpointPaths {
  std::string projection_url;
  std::string blocks_url;
  bool secure{false};
};

[[nodiscard]] Result<MempoolEndpointPaths>
build_mempool_endpoint_paths(const MempoolApiConfiguration& configuration);
[[nodiscard]] Result<CandidateBlock> parse_mempool_projection(std::string_view payload,
                                                              const ConfirmedBlock* confirmed_tip,
                                                              std::string_view source_identity);
[[nodiscard]] Result<ConfirmedBlock> parse_mempool_confirmed_blocks(std::string_view payload);
[[nodiscard]] Result<std::pair<CandidateBlock, ConfirmedBlock>>
parse_combined_mempool_fixture(std::string_view payload, std::string_view source_identity);

class MempoolApiWorkSource final : public IWorkSource {
public:
  MempoolApiWorkSource(MempoolApiConfiguration configuration, IHttpClient& client);
  [[nodiscard]] ProbeResult probe() override;
  [[nodiscard]] Result<CandidateBlock>
  fetch_candidate(const ConfirmedBlock* confirmed_tip) override;
  [[nodiscard]] SourceHealth health() const override {
    return health_;
  }
  void stop() override {
    health_ = SourceHealth::Disabled;
  }
  [[nodiscard]] const RetryDecision& last_retry() const {
    return last_retry_;
  }
  [[nodiscard]] std::size_t last_payload_bytes() const {
    return last_payload_bytes_;
  }

private:
  MempoolApiConfiguration configuration_;
  IHttpClient& client_;
  SourceHealth health_{SourceHealth::Disabled};
  FakeRandomSource random_{0U};
  RetryPolicy retry_{random_};
  RetryDecision last_retry_{};
  std::size_t last_payload_bytes_{0};
  std::uint8_t consecutive_successes_{0};
};

class MempoolApiChainSource final : public IChainSource {
public:
  MempoolApiChainSource(MempoolApiConfiguration configuration, IHttpClient& client);
  [[nodiscard]] ProbeResult probe() override;
  [[nodiscard]] Result<ConfirmedBlock> fetch_tip() override;
  [[nodiscard]] SourceHealth health() const override {
    return health_;
  }
  void stop() override {
    health_ = SourceHealth::Disabled;
  }
  [[nodiscard]] const RetryDecision& last_retry() const {
    return last_retry_;
  }
  [[nodiscard]] std::size_t last_payload_bytes() const {
    return last_payload_bytes_;
  }

private:
  MempoolApiConfiguration configuration_;
  IHttpClient& client_;
  SourceHealth health_{SourceHealth::Disabled};
  FakeRandomSource random_{0U};
  RetryPolicy retry_{random_};
  RetryDecision last_retry_{};
  std::size_t last_payload_bytes_{0};
  std::uint8_t consecutive_successes_{0};
};

class MempoolWebSocketTransport {
public:
  [[nodiscard]] Result<void> start() {
    return Result<void>::failure(Error::make(
        ErrorCode::UnsupportedInPrototype, "websocket",
        "selective block WebSocket updates are scaffolded but inactive in prototype 0.1"));
  }
};

} // namespace chainwatcher
