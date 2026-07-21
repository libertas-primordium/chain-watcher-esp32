// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "chainwatcher/config/config.hpp"
#include "chainwatcher/sources/interfaces.hpp"

namespace chainwatcher {

class BitcoinRpcWorkSource final : public IWorkSource {
public:
  explicit BitcoinRpcWorkSource(RpcConfiguration configuration)
      : configuration_(std::move(configuration)) {}
  [[nodiscard]] ProbeResult probe() override;
  [[nodiscard]] Result<CandidateBlock>
  fetch_candidate(const ConfirmedBlock* confirmed_tip) override;
  [[nodiscard]] SourceHealth health() const override {
    return SourceHealth::Unsupported;
  }
  void stop() override {}

private:
  RpcConfiguration configuration_;
};

class BitcoinRpcChainSource final : public IChainSource {
public:
  explicit BitcoinRpcChainSource(RpcConfiguration configuration)
      : configuration_(std::move(configuration)) {}
  [[nodiscard]] ProbeResult probe() override;
  [[nodiscard]] Result<ConfirmedBlock> fetch_tip() override;
  [[nodiscard]] SourceHealth health() const override {
    return SourceHealth::Unsupported;
  }
  void stop() override {}

private:
  RpcConfiguration configuration_;
};

class StratumV1WorkSource final : public IWorkSource {
public:
  explicit StratumV1WorkSource(StratumConfiguration configuration)
      : configuration_(std::move(configuration)) {}
  [[nodiscard]] ProbeResult probe() override;
  [[nodiscard]] Result<CandidateBlock>
  fetch_candidate(const ConfirmedBlock* confirmed_tip) override;
  [[nodiscard]] SourceHealth health() const override {
    return SourceHealth::Unsupported;
  }
  void stop() override {}

private:
  StratumConfiguration configuration_;
};

class StratumV1EventSource final : public IMiningEventSource {
public:
  explicit StratumV1EventSource(StratumConfiguration configuration)
      : configuration_(std::move(configuration)) {}
  [[nodiscard]] ProbeResult probe() override;
  void stop() override {}

private:
  StratumConfiguration configuration_;
};

class DemoWorkSource final : public IWorkSource {
public:
  explicit DemoWorkSource(CandidateKind kind) : kind_(kind) {}
  [[nodiscard]] ProbeResult probe() override;
  [[nodiscard]] Result<CandidateBlock>
  fetch_candidate(const ConfirmedBlock* confirmed_tip) override;
  [[nodiscard]] SourceHealth health() const override {
    return SourceHealth::Healthy;
  }
  void stop() override {}

private:
  CandidateKind kind_;
};

} // namespace chainwatcher
