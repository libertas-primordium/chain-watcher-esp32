// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "chainwatcher/model/result.hpp"

namespace chainwatcher {

constexpr std::uint64_t kMaximumSatoshis = 2'100'000'000'000'000ULL;
constexpr std::uint32_t kMaximumBlockWeight = 4'000'000U;
constexpr std::uint32_t kMaximumBlockVBytes = 1'000'000U;
constexpr std::uint32_t kMaximumTransactionCount = 1'000'000U;
constexpr std::uint64_t kMaximumFeeRateMilli = 10'000'000ULL * 1000ULL;
constexpr std::uint64_t kBitcoinGenesisTimestamp = 1'231'006'505ULL;
constexpr std::uint64_t kMaximumSourceTimestamp = 4'294'967'295ULL;
constexpr std::size_t kFeeBandCount = 8U;
constexpr std::size_t kRasterColumns = 12U;
constexpr std::size_t kRasterRows = 8U;

struct BlockHeight {
  std::uint32_t value{0};
};

struct UnixSeconds {
  std::uint64_t value{0};
};

struct MonotonicMillis {
  std::uint64_t value{0};
};

struct Satoshis {
  std::uint64_t value{0};
};

struct VirtualBytes {
  std::uint32_t value{0};
};

struct WeightUnits {
  std::uint32_t value{0};
};

struct TransactionCount {
  std::uint32_t value{0};
};

// Thousandths of one satoshi per virtual byte. Authoritative storage remains integral.
struct FeeRate {
  std::uint64_t milli_sats_per_vbyte{0};

  [[nodiscard]] static Result<FeeRate> from_ratio(Satoshis fees, VirtualBytes size);
  [[nodiscard]] std::string format_one_decimal() const;
};

class BlockHash {
public:
  [[nodiscard]] static Result<BlockHash> parse(std::string_view hex);
  [[nodiscard]] std::string to_hex() const;
  [[nodiscard]] bool is_zero() const;
  [[nodiscard]] const std::array<std::uint8_t, 32>& bytes() const {
    return bytes_;
  }

  friend bool operator==(const BlockHash& lhs, const BlockHash& rhs) {
    return lhs.bytes_ == rhs.bytes_;
  }
  friend bool operator!=(const BlockHash& lhs, const BlockHash& rhs) {
    return !(lhs == rhs);
  }

private:
  std::array<std::uint8_t, 32> bytes_{};
};

template <std::size_t Capacity> class BoundedText {
public:
  [[nodiscard]] bool set(std::string_view input) {
    if (input.size() > Capacity) {
      return false;
    }
    size_ = 0;
    for (const char character : input) {
      const auto byte = static_cast<unsigned char>(character);
      // Rendering accepts printable ASCII only; hostile control bytes become '?'.
      data_[size_++] = (byte >= 0x20U && byte <= 0x7eU) ? character : '?';
    }
    data_[size_] = '\0';
    return true;
  }

  [[nodiscard]] std::string_view view() const {
    return {data_.data(), size_};
  }
  [[nodiscard]] bool empty() const {
    return size_ == 0;
  }

  friend bool operator==(const BoundedText& lhs, const BoundedText& rhs) {
    return lhs.view() == rhs.view();
  }

private:
  std::array<char, Capacity + 1U> data_{};
  std::size_t size_{0};
};

enum class CandidateKind : std::uint8_t {
  None,
  RpcTemplate,
  StratumJob,
  MempoolProjection,
  Demo,
};

enum class BlockOriginEvidence : std::uint8_t {
  Unknown,
  MempoolPoolAttribution,
  PoolAnnouncement,
  CoinbaseFingerprintMatch,
  ExactStratumJobMatch,
  LocalSubmitAccepted,
};

enum class SourceHealth : std::uint8_t {
  Disabled,
  Connecting,
  Healthy,
  Stale,
  RateLimited,
  Failed,
  Unsupported,
};

enum class ConnectionStage : std::uint8_t {
  Idle,
  Wifi,
  Dns,
  Tcp,
  Tls,
  Http,
  Schema,
  Capability,
  Ready,
};

enum class Freshness : std::uint8_t { Missing, Fresh, Stale };

enum class RasterKind : std::uint8_t {
  Empty,
  AggregateFeeBands,
  SyntheticTransactionBands,
  GenericPoolWork,
  ConfirmedFill,
};

enum class Capability : std::uint32_t {
  Height = 1U << 0U,
  TransactionCount = 1U << 1U,
  Weight = 1U << 2U,
  VirtualSize = 1U << 3U,
  Fullness = 1U << 4U,
  TotalFees = 1U << 5U,
  MedianFeeRate = 1U << 6U,
  FeeDistribution = 1U << 7U,
  Timestamp = 1U << 8U,
  Hash = 1U << 9U,
  PoolAttribution = 1U << 10U,
  JobAge = 1U << 11U,
};

class Capabilities {
public:
  void add(Capability capability) {
    bits_ |= static_cast<std::uint32_t>(capability);
  }
  [[nodiscard]] bool has(Capability capability) const {
    return (bits_ & static_cast<std::uint32_t>(capability)) != 0U;
  }
  [[nodiscard]] std::uint32_t bits() const {
    return bits_;
  }

private:
  std::uint32_t bits_{0};
};

struct FeeBands {
  std::array<FeeRate, kFeeBandCount> values{};
  std::uint8_t count{0};
};

struct LogicalRaster {
  RasterKind kind{RasterKind::Empty};
  // 0 is empty; 1..8 identify a fee/fill intensity band.
  std::array<std::uint8_t, kRasterColumns * kRasterRows> cells{};
};

struct CandidateBlock {
  CandidateKind kind{CandidateKind::None};
  Capabilities capabilities;
  std::optional<BlockHeight> height;
  std::optional<VirtualBytes> virtual_size;
  std::optional<WeightUnits> weight;
  std::optional<TransactionCount> transaction_count;
  std::optional<Satoshis> total_fees;
  std::optional<FeeRate> median_fee_rate;
  FeeBands fee_bands;
  LogicalRaster raster;
  Freshness freshness{Freshness::Missing};
  MonotonicMillis received_at{};
  UnixSeconds source_timestamp{};
  BoundedText<48> source_identity;
};

struct ConfirmedBlock {
  BlockHash hash;
  std::optional<BlockHash> parent_hash;
  BlockHeight height{};
  UnixSeconds timestamp{};
  std::optional<TransactionCount> transaction_count;
  std::optional<std::uint32_t> size_bytes;
  std::optional<WeightUnits> weight;
  std::optional<Satoshis> total_fees;
  std::optional<FeeRate> median_fee_rate;
  FeeBands fee_bands;
  LogicalRaster raster;
  BoundedText<48> pool_name;
  BoundedText<32> pool_slug;
  Capabilities capabilities;
  Freshness freshness{Freshness::Missing};
  MonotonicMillis received_at{};
  bool valid{false};
};

struct MempoolSummary {
  std::optional<VirtualBytes> total_virtual_size;
  std::optional<TransactionCount> transaction_count;
  MonotonicMillis received_at{};
};

struct OriginAssessment {
  BlockOriginEvidence evidence{BlockOriginEvidence::Unknown};
  BlockHash block_hash;
  BoundedText<48> identity;
  BoundedText<48> reason;
  bool provisional{false};
  bool removed_by_reorg{false};
  bool valid{false};
};

struct SourceSummary {
  SourceHealth work{SourceHealth::Disabled};
  SourceHealth chain{SourceHealth::Disabled};
  SourceHealth events{SourceHealth::Disabled};
  BoundedText<48> work_name;
  BoundedText<48> chain_name;
};

struct ConnectionSummary {
  ConnectionStage stage{ConnectionStage::Idle};
  BoundedText<48> error_category;
  bool wifi_connected{false};
};

struct BlockClockState {
  std::uint64_t sequence{0};
  CandidateBlock candidate;
  ConfirmedBlock confirmed;
  MempoolSummary mempool;
  OriginAssessment origin;
  SourceSummary sources;
  ConnectionSummary connection;
  BlockOriginEvidence celebration_threshold{BlockOriginEvidence::MempoolPoolAttribution};
  MonotonicMillis generated_at{};
  bool reorg_correction{false};
};

[[nodiscard]] Result<void> validate_candidate(const CandidateBlock& candidate);
[[nodiscard]] Result<void> validate_confirmed(const ConfirmedBlock& confirmed);
[[nodiscard]] std::string_view candidate_source_label(const CandidateBlock& candidate);

} // namespace chainwatcher
