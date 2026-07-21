// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "chainwatcher/model/types.hpp"
#include "chainwatcher/net/bounded_json.hpp"

namespace chainwatcher::net {

inline constexpr std::size_t kMempoolFeeBandCount = kFeeBandCount;
inline constexpr std::size_t kMaximumMempoolFeeRangeEntries = 32U;
inline constexpr std::size_t kMaximumMempoolObjectBytes = 8192U;
inline constexpr std::size_t kMaximumMempoolResponseBytes = std::size_t{128U} * 1024U;

struct MempoolProjectionPayload {
  // A successful [] response is a valid absence of projected work.
  bool empty{false};
  bool valid{false};
  std::uint32_t block_size_bytes{0U};
  std::uint32_t block_vsize{0U};
  std::uint32_t transaction_count{0U};
  std::uint64_t total_fees_satoshi{0U};
  std::uint64_t median_fee_millisatoshi_per_vbyte{0U};
  FeeBands fee_bands{};
};

struct MempoolConfirmedPayload {
  bool valid{false};
  char hash_hex[65]{};
  char previous_hash_hex[65]{};
  std::uint32_t height{0U};
  std::uint32_t source_timestamp{0U};
  std::uint32_t transaction_count{0U};
  std::uint32_t size_bytes{0U};
  std::uint32_t weight_units{0U};
  bool has_total_fees{false};
  std::uint64_t total_fees_satoshi{0U};
  bool has_median_fee{false};
  std::uint64_t median_fee_millisatoshi_per_vbyte{0U};
  FeeBands fee_bands{};
  char pool_slug[33]{};
  char pool_name[49]{};
};

[[nodiscard]] bool mempool_projection_is_complete(const MempoolProjectionPayload& payload);
[[nodiscard]] bool mempool_projection_is_empty(const MempoolProjectionPayload& payload);
[[nodiscard]] bool mempool_confirmed_is_complete(const MempoolConfirmedPayload& payload);

// The object decoders are the single schema boundary used by both the native
// fixture path and the ESP32 streaming transport. Their accepted-input path is
// fixed-capacity and performs no dynamic allocation; they accept no framework
// types and reject inputs beyond the fixed object and field limits above.
[[nodiscard]] Result<MempoolProjectionPayload>
decode_mempool_projection_value(const JsonValue& object);
[[nodiscard]] Result<MempoolConfirmedPayload>
decode_mempool_confirmed_value(const JsonValue& object);
[[nodiscard]] Result<MempoolProjectionPayload>
decode_mempool_projection_object(std::string_view object);
[[nodiscard]] Result<MempoolConfirmedPayload>
decode_mempool_confirmed_object(std::string_view object);

// Host/fake transports use the same first-object framing policy as the live
// device reader, including validation of the complete top-level array.
[[nodiscard]] Result<MempoolProjectionPayload>
decode_mempool_projection_array(std::string_view payload);
[[nodiscard]] Result<MempoolConfirmedPayload>
decode_mempool_confirmed_array(std::string_view payload);

// The JsonValue overloads above remain for the simulator's synthetic combined
// fixture envelope. Network-shaped host tests and the device transport both
// enter through the fixed-capacity object/array decoders.

[[nodiscard]] Result<CandidateBlock>
normalize_mempool_projection(const MempoolProjectionPayload& payload,
                             const ConfirmedBlock* confirmed_tip, std::string_view source_identity);
[[nodiscard]] Result<ConfirmedBlock>
normalize_mempool_confirmed(const MempoolConfirmedPayload& payload);

} // namespace chainwatcher::net
