// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "chainwatcher/model/types.hpp"

namespace chainwatcher {

constexpr std::size_t kMaximumStratumLineBytes = 8'192U;
constexpr std::size_t kMaximumMerkleBranches = 32U;

enum class StratumMessageKind : std::uint8_t {
  Response,
  MiningNotify,
  SetDifficulty,
  SetExtranonce,
  ShowMessage,
  Reconnect,
};

struct StratumJobFingerprint {
  BoundedText<64> job_id;
  BlockHash previous_hash;
  BoundedText<1024> coinbase_prefix;
  BoundedText<1024> coinbase_suffix;
  std::array<BlockHash, kMaximumMerkleBranches> merkle_branches{};
  std::uint8_t merkle_branch_count{0};
  std::uint32_t version{0};
  std::uint32_t bits{0};
  std::uint32_t ntime{0};
  bool clean_jobs{false};
};

class IStratumJobHistory {
public:
  virtual ~IStratumJobHistory() = default;
  [[nodiscard]] virtual bool remember(const StratumJobFingerprint& job) = 0;
  [[nodiscard]] virtual std::optional<StratumJobFingerprint>
  find(std::string_view job_id) const = 0;
  virtual void clear() = 0;
};

class BoundedStratumJobHistory final : public IStratumJobHistory {
public:
  [[nodiscard]] bool remember(const StratumJobFingerprint& job) override;
  [[nodiscard]] std::optional<StratumJobFingerprint> find(std::string_view job_id) const override;
  void clear() override;
  [[nodiscard]] std::size_t size() const {
    return size_;
  }

private:
  static constexpr std::size_t kCapacity = 8U;
  std::array<StratumJobFingerprint, kCapacity> jobs_{};
  std::size_t size_{0U};
  std::size_t next_slot_{0U};
};

// Thousandths of the dimensionless Stratum share-difficulty value.
// This is deliberately distinct from FeeRate so protocol units cannot be mixed.
struct DifficultyMilli {
  std::uint64_t value{0};
};

struct StratumMessage {
  StratumMessageKind kind{StratumMessageKind::Response};
  std::optional<std::uint64_t> request_id;
  bool response_accepted{false};
  StratumJobFingerprint job;
  DifficultyMilli difficulty_milli{};
  BoundedText<64> extranonce1;
  std::uint8_t extranonce2_size{0};
  BoundedText<160> message;
  BoundedText<253> reconnect_host;
  std::uint16_t reconnect_port{0};
};

[[nodiscard]] Result<StratumMessage> parse_stratum_line(std::string_view line);
[[nodiscard]] bool reconnect_is_same_origin(std::string_view configured_host,
                                            std::uint16_t configured_port,
                                            const StratumMessage& reconnect);

struct CkpoolSolvedEvent {
  BoundedText<64> event_id;
  BoundedText<64> worker;
  std::optional<BlockHash> reported_hash;
};

class CkpoolEventDecoder {
public:
  [[nodiscard]] Result<CkpoolSolvedEvent> decode(std::string_view message) const;
};

} // namespace chainwatcher
