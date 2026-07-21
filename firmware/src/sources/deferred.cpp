// SPDX-License-Identifier: Apache-2.0
#include "chainwatcher/sources/deferred.hpp"

namespace chainwatcher {
namespace {

[[nodiscard]] ProbeResult unsupported_probe(const char* explanation) {
  ProbeResult result;
  result.supported = false;
  result.usable = false;
  result.stages.push_back(
      ProbeStage{"capability", false, ErrorCode::UnsupportedInPrototype, explanation});
  return result;
}

template <typename T>
[[nodiscard]] Result<T> unsupported_result(const char* component, const char* explanation) {
  return Result<T>::failure(Error::make(ErrorCode::UnsupportedInPrototype, component, explanation));
}

} // namespace

ProbeResult BitcoinRpcWorkSource::probe() {
  return unsupported_probe(
      "Bitcoin RPC getblocktemplate networking is scaffolded for a later parser-security pass");
}

Result<CandidateBlock> BitcoinRpcWorkSource::fetch_candidate(const ConfirmedBlock* confirmed_tip) {
  (void)confirmed_tip;
  return unsupported_result<CandidateBlock>(
      "rpc_work", "live bounded getblocktemplate parsing is unsupported in prototype 0.1");
}

ProbeResult BitcoinRpcChainSource::probe() {
  return unsupported_probe(
      "Bitcoin RPC chain networking is represented by fixtures but unsupported in prototype 0.1");
}

Result<ConfirmedBlock> BitcoinRpcChainSource::fetch_tip() {
  return unsupported_result<ConfirmedBlock>(
      "rpc_chain", "live Bitcoin RPC chain polling is unsupported in prototype 0.1");
}

ProbeResult StratumV1WorkSource::probe() {
  return unsupported_probe(
      "passive Stratum parsing is scaffolded but live sessions are unsupported in prototype 0.1");
}

Result<CandidateBlock> StratumV1WorkSource::fetch_candidate(const ConfirmedBlock* confirmed_tip) {
  (void)confirmed_tip;
  return unsupported_result<CandidateBlock>(
      "stratum_work", "live passive Stratum sessions are unsupported in prototype 0.1");
}

ProbeResult StratumV1EventSource::probe() {
  return unsupported_probe(
      "Stratum event parsing is fixture-tested but live sessions are unsupported in prototype 0.1");
}

ProbeResult DemoWorkSource::probe() {
  ProbeResult result;
  result.supported = true;
  result.usable = true;
  result.stages.push_back(
      ProbeStage{"capability", true, ErrorCode::None, "deterministic synthetic source is ready"});
  return result;
}

Result<CandidateBlock> DemoWorkSource::fetch_candidate(const ConfirmedBlock* confirmed_tip) {
  CandidateBlock candidate;
  candidate.kind = kind_ == CandidateKind::None ? CandidateKind::Demo : kind_;
  candidate.freshness = Freshness::Fresh;
  if (candidate.kind == CandidateKind::StratumJob) {
    candidate.raster.kind = RasterKind::GenericPoolWork;
    for (std::size_t index = 0U; index < candidate.raster.cells.size(); ++index) {
      candidate.raster.cells[index] =
          static_cast<std::uint8_t>(1U + ((index / kRasterColumns + index) % 2U));
    }
  } else {
    candidate.height = BlockHeight{confirmed_tip != nullptr && confirmed_tip->valid
                                       ? confirmed_tip->height.value + 1U
                                       : 840'001U};
    candidate.transaction_count = TransactionCount{2'345U};
    candidate.virtual_size = VirtualBytes{876'000U};
    candidate.total_fees = Satoshis{18'500'000U};
    candidate.median_fee_rate = FeeRate{12'400U};
    candidate.capabilities.add(Capability::Height);
    candidate.capabilities.add(Capability::TransactionCount);
    candidate.capabilities.add(Capability::VirtualSize);
    candidate.capabilities.add(Capability::Fullness);
    candidate.capabilities.add(Capability::TotalFees);
    candidate.capabilities.add(Capability::MedianFeeRate);
    candidate.raster.kind = candidate.kind == CandidateKind::RpcTemplate
                                ? RasterKind::SyntheticTransactionBands
                                : RasterKind::AggregateFeeBands;
    for (std::size_t index = 0; index < 84U; ++index) {
      candidate.raster.cells[index] = static_cast<std::uint8_t>(1U + index % kFeeBandCount);
    }
  }
  (void)candidate.source_identity.set("synthetic fixture");
  return Result<CandidateBlock>::success(candidate);
}

} // namespace chainwatcher
