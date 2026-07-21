// SPDX-License-Identifier: Apache-2.0
#include "chainwatcher/model/types.hpp"

#include <array>
#include <charconv>
#include <iomanip>
#include <limits>
#include <sstream>

namespace chainwatcher {
namespace {

[[nodiscard]] int hex_value(const char character) {
  if (character >= '0' && character <= '9') {
    return character - '0';
  }
  if (character >= 'a' && character <= 'f') {
    return character - 'a' + 10;
  }
  if (character >= 'A' && character <= 'F') {
    return character - 'A' + 10;
  }
  return -1;
}

[[nodiscard]] Error range_error(std::string message) {
  return Error::make(ErrorCode::InvalidArgument, "model_validation", std::move(message));
}

} // namespace

Result<FeeRate> FeeRate::from_ratio(const Satoshis fees, const VirtualBytes size) {
  if (size.value == 0U) {
    return Result<FeeRate>::failure(range_error("virtual byte count must be non-zero"));
  }
  if (fees.value > kMaximumSatoshis ||
      fees.value > std::numeric_limits<std::uint64_t>::max() / 1000ULL) {
    return Result<FeeRate>::failure(range_error("fee value is outside the supported range"));
  }
  const std::uint64_t rate = fees.value * 1000ULL / size.value;
  if (rate > kMaximumFeeRateMilli) {
    return Result<FeeRate>::failure(range_error("fee rate exceeds the supported display range"));
  }
  return Result<FeeRate>::success(FeeRate{rate});
}

std::string FeeRate::format_one_decimal() const {
  const auto tenths = (milli_sats_per_vbyte + 50ULL) / 100ULL;
  return std::to_string(tenths / 10ULL) + "." + std::to_string(tenths % 10ULL);
}

Result<BlockHash> BlockHash::parse(const std::string_view hex) {
  if (hex.size() != 64U) {
    return Result<BlockHash>::failure(Error::make(ErrorCode::InvalidArgument, "hash",
                                                  "block hash must contain 64 hex characters"));
  }
  BlockHash hash;
  for (std::size_t index = 0; index < hash.bytes_.size(); ++index) {
    const int high = hex_value(hex[index * 2U]);
    const int low = hex_value(hex[index * 2U + 1U]);
    if (high < 0 || low < 0) {
      return Result<BlockHash>::failure(Error::make(ErrorCode::InvalidArgument, "hash",
                                                    "block hash contains a non-hex character"));
    }
    hash.bytes_[index] = static_cast<std::uint8_t>((high << 4) | low);
  }
  return Result<BlockHash>::success(hash);
}

std::string BlockHash::to_hex() const {
  constexpr std::array<char, 16> digits = {'0', '1', '2', '3', '4', '5', '6', '7',
                                           '8', '9', 'a', 'b', 'c', 'd', 'e', 'f'};
  std::string output;
  output.resize(64U);
  for (std::size_t index = 0; index < bytes_.size(); ++index) {
    output[index * 2U] = digits[bytes_[index] >> 4U];
    output[index * 2U + 1U] = digits[bytes_[index] & 0x0fU];
  }
  return output;
}

bool BlockHash::is_zero() const {
  for (const auto byte : bytes_) {
    if (byte != 0U) {
      return false;
    }
  }
  return true;
}

Result<void> validate_candidate(const CandidateBlock& candidate) {
  if (candidate.kind == CandidateKind::None) {
    if (candidate.capabilities.bits() != 0U || candidate.height || candidate.virtual_size ||
        candidate.weight || candidate.transaction_count || candidate.total_fees ||
        candidate.median_fee_rate || candidate.fee_bands.count != 0U ||
        candidate.raster.kind != RasterKind::Empty) {
      return Result<void>::failure(range_error("missing candidate must not carry block data"));
    }
    return Result<void>::success();
  }
  if (candidate.height && candidate.height->value == 0U) {
    return Result<void>::failure(range_error("candidate height must be positive"));
  }
  if (candidate.virtual_size && candidate.virtual_size->value > kMaximumBlockVBytes) {
    return Result<void>::failure(range_error("candidate virtual size exceeds the consensus limit"));
  }
  if (candidate.virtual_size && candidate.virtual_size->value == 0U) {
    return Result<void>::failure(range_error("populated candidate virtual size must be positive"));
  }
  if (candidate.weight && candidate.weight->value > kMaximumBlockWeight) {
    return Result<void>::failure(range_error("candidate weight exceeds the consensus limit"));
  }
  if (candidate.weight && candidate.weight->value == 0U) {
    return Result<void>::failure(range_error("populated candidate weight must be positive"));
  }
  if (candidate.total_fees && candidate.total_fees->value > kMaximumSatoshis) {
    return Result<void>::failure(range_error("candidate fees exceed the monetary range"));
  }
  if (candidate.transaction_count &&
      candidate.transaction_count->value > kMaximumTransactionCount) {
    return Result<void>::failure(range_error("candidate transaction count exceeds its limit"));
  }
  if (candidate.median_fee_rate &&
      candidate.median_fee_rate->milli_sats_per_vbyte > kMaximumFeeRateMilli) {
    return Result<void>::failure(range_error("candidate fee rate exceeds its limit"));
  }
  if (candidate.source_timestamp.value != 0U &&
      (candidate.source_timestamp.value < kBitcoinGenesisTimestamp ||
       candidate.source_timestamp.value > kMaximumSourceTimestamp)) {
    return Result<void>::failure(range_error("candidate source timestamp is out of range"));
  }
  if (candidate.fee_bands.count > kFeeBandCount) {
    return Result<void>::failure(
        range_error("candidate fee-band count exceeds its fixed capacity"));
  }
  for (std::size_t index = 0U; index < candidate.fee_bands.count; ++index) {
    if (candidate.fee_bands.values[index].milli_sats_per_vbyte > kMaximumFeeRateMilli) {
      return Result<void>::failure(range_error("candidate fee band exceeds its limit"));
    }
  }
  for (const std::uint8_t cell : candidate.raster.cells) {
    if (cell > kFeeBandCount) {
      return Result<void>::failure(
          range_error("candidate raster cell exceeds its fixed band range"));
    }
  }
  if (candidate.capabilities.has(Capability::Height) != candidate.height.has_value() ||
      candidate.capabilities.has(Capability::TransactionCount) !=
          candidate.transaction_count.has_value() ||
      candidate.capabilities.has(Capability::Weight) != candidate.weight.has_value() ||
      candidate.capabilities.has(Capability::VirtualSize) != candidate.virtual_size.has_value() ||
      candidate.capabilities.has(Capability::TotalFees) != candidate.total_fees.has_value() ||
      candidate.capabilities.has(Capability::MedianFeeRate) !=
          candidate.median_fee_rate.has_value() ||
      candidate.capabilities.has(Capability::FeeDistribution) != (candidate.fee_bands.count > 0U)) {
    return Result<void>::failure(
        range_error("candidate capabilities do not match populated values"));
  }
  if (candidate.capabilities.has(Capability::Fullness) && !candidate.virtual_size &&
      !candidate.weight) {
    return Result<void>::failure(range_error("candidate fullness requires a size or weight"));
  }
  return Result<void>::success();
}

Result<void> validate_confirmed(const ConfirmedBlock& confirmed) {
  if (!confirmed.valid) {
    if (!confirmed.hash.is_zero() || confirmed.parent_hash || confirmed.height.value != 0U ||
        confirmed.timestamp.value != 0U || confirmed.transaction_count || confirmed.size_bytes ||
        confirmed.weight || confirmed.total_fees || confirmed.median_fee_rate ||
        confirmed.fee_bands.count != 0U || confirmed.raster.kind != RasterKind::Empty ||
        confirmed.capabilities.bits() != 0U || !confirmed.pool_name.empty() ||
        !confirmed.pool_slug.empty()) {
      return Result<void>::failure(
          range_error("missing confirmed block must not carry block data"));
    }
    return Result<void>::success();
  }
  if (confirmed.hash.is_zero()) {
    return Result<void>::failure(range_error("confirmed block hash must not be zero"));
  }
  if (confirmed.height.value == 0U) {
    return Result<void>::failure(range_error("confirmed block height must be positive"));
  }
  if (confirmed.weight && confirmed.weight->value > kMaximumBlockWeight) {
    return Result<void>::failure(range_error("confirmed block weight exceeds the consensus limit"));
  }
  if (confirmed.total_fees && confirmed.total_fees->value > kMaximumSatoshis) {
    return Result<void>::failure(range_error("confirmed fees exceed the monetary range"));
  }
  if (confirmed.transaction_count &&
      confirmed.transaction_count->value > kMaximumTransactionCount) {
    return Result<void>::failure(range_error("confirmed transaction count exceeds its limit"));
  }
  if (confirmed.size_bytes && *confirmed.size_bytes > 8'000'000U) {
    return Result<void>::failure(range_error("confirmed serialized size exceeds its limit"));
  }
  if (confirmed.median_fee_rate &&
      confirmed.median_fee_rate->milli_sats_per_vbyte > kMaximumFeeRateMilli) {
    return Result<void>::failure(range_error("confirmed fee rate exceeds its limit"));
  }
  if (confirmed.fee_bands.count > kFeeBandCount) {
    return Result<void>::failure(
        range_error("confirmed fee-band count exceeds its fixed capacity"));
  }
  for (std::size_t index = 0U; index < confirmed.fee_bands.count; ++index) {
    if (confirmed.fee_bands.values[index].milli_sats_per_vbyte > kMaximumFeeRateMilli) {
      return Result<void>::failure(range_error("confirmed fee band exceeds its limit"));
    }
  }
  for (const std::uint8_t cell : confirmed.raster.cells) {
    if (cell > kFeeBandCount) {
      return Result<void>::failure(
          range_error("confirmed raster cell exceeds its fixed band range"));
    }
  }
  if (confirmed.timestamp.value < kBitcoinGenesisTimestamp ||
      confirmed.timestamp.value > kMaximumSourceTimestamp) {
    return Result<void>::failure(range_error("confirmed source timestamp is out of range"));
  }
  if (confirmed.transaction_count && confirmed.transaction_count->value == 0U) {
    return Result<void>::failure(
        range_error("confirmed transaction count must include the coinbase"));
  }
  if (confirmed.weight && confirmed.weight->value == 0U) {
    return Result<void>::failure(range_error("confirmed weight must be positive"));
  }
  if (confirmed.size_bytes && *confirmed.size_bytes == 0U) {
    return Result<void>::failure(range_error("confirmed serialized size must be positive"));
  }
  if (!confirmed.capabilities.has(Capability::Hash) ||
      !confirmed.capabilities.has(Capability::Height) ||
      !confirmed.capabilities.has(Capability::Timestamp) ||
      confirmed.capabilities.has(Capability::TransactionCount) !=
          confirmed.transaction_count.has_value() ||
      confirmed.capabilities.has(Capability::Weight) != confirmed.weight.has_value() ||
      confirmed.capabilities.has(Capability::TotalFees) != confirmed.total_fees.has_value() ||
      confirmed.capabilities.has(Capability::MedianFeeRate) !=
          confirmed.median_fee_rate.has_value() ||
      confirmed.capabilities.has(Capability::FeeDistribution) != (confirmed.fee_bands.count > 0U) ||
      confirmed.capabilities.has(Capability::PoolAttribution) != !confirmed.pool_slug.empty()) {
    return Result<void>::failure(
        range_error("confirmed capabilities do not match populated values"));
  }
  return Result<void>::success();
}

std::string_view candidate_source_label(const CandidateBlock& candidate) {
  switch (candidate.kind) {
  case CandidateKind::RpcTemplate:
    return "LOCAL TEMPLATE";
  case CandidateKind::StratumJob:
    return "POOL JOB";
  case CandidateKind::MempoolProjection:
    return candidate.source_identity.view() == "mempool.space" ? "PUBLIC PROJECTION" : "PROJECTED";
  case CandidateKind::Demo:
    return "DEMO";
  case CandidateKind::None:
    return "NO CANDIDATE";
  }
  return "NO CANDIDATE";
}

} // namespace chainwatcher
