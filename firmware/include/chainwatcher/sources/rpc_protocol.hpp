// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "chainwatcher/model/result.hpp"

namespace chainwatcher {

enum class RpcCapability : std::uint8_t {
  GetBestBlockHash,
  GetBlockHeader,
  GetBlockStats,
  GetMempoolInfo,
  GetBlockTemplate,
  GetBlock,
};

struct JsonRpcEnvelope {
  std::string request_id;
  bool has_result{false};
  bool has_error{false};
  std::int64_t error_code{0};
  std::string error_message;
};

[[nodiscard]] std::string_view rpc_method_name(RpcCapability capability);
[[nodiscard]] std::string make_json_rpc_request(RpcCapability capability, std::uint64_t request_id);
[[nodiscard]] Result<JsonRpcEnvelope> parse_json_rpc_envelope(std::string_view payload);

class IBoundedByteReader {
public:
  [[nodiscard]] virtual Result<std::size_t> read(char* destination, std::size_t capacity) = 0;
  virtual ~IBoundedByteReader() = default;
};

struct GbtStreamingLimits {
  std::size_t maximum_response_bytes{std::size_t{8U} * 1024U * 1024U};
  std::size_t maximum_depth{24U};
  std::size_t maximum_string_bytes{std::size_t{2U} * 1024U * 1024U};
  std::size_t maximum_transactions{50'000U};
  std::uint32_t inactivity_timeout_ms{3'000U};
};

class StreamingGbtParser {
public:
  // Production implementation must tokenize incrementally, reject duplicate semantic keys,
  // skip transaction `data` strings directly across chunks, accumulate only fee/weight bins,
  // and publish nothing until the closing envelope and request ID have been validated.
  [[nodiscard]] Result<void> parse(IBoundedByteReader& reader,
                                   const GbtStreamingLimits& limits) const;
};

} // namespace chainwatcher
