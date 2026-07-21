// SPDX-License-Identifier: Apache-2.0
#include "chainwatcher/sources/rpc_protocol.hpp"

#include <algorithm>

#include "chainwatcher/net/bounded_json.hpp"

namespace chainwatcher {
namespace {

[[nodiscard]] bool printable_ascii(const std::string_view text) {
  return std::all_of(text.begin(), text.end(), [](const char character) {
    const auto byte = static_cast<unsigned char>(character);
    return byte >= 0x20U && byte <= 0x7eU;
  });
}

[[nodiscard]] std::string sanitized_ascii(const std::string_view text) {
  std::string output;
  output.reserve(text.size());
  for (const char character : text) {
    const auto byte = static_cast<unsigned char>(character);
    output.push_back(byte >= 0x20U && byte <= 0x7eU ? character : '?');
  }
  return output;
}

} // namespace

std::string_view rpc_method_name(const RpcCapability capability) {
  switch (capability) {
  case RpcCapability::GetBestBlockHash:
    return "getbestblockhash";
  case RpcCapability::GetBlockHeader:
    return "getblockheader";
  case RpcCapability::GetBlockStats:
    return "getblockstats";
  case RpcCapability::GetMempoolInfo:
    return "getmempoolinfo";
  case RpcCapability::GetBlockTemplate:
    return "getblocktemplate";
  case RpcCapability::GetBlock:
    return "getblock";
  }
  return "";
}

std::string make_json_rpc_request(const RpcCapability capability, const std::uint64_t request_id) {
  // The enum is the allowlist: wallet methods cannot be represented or requested.
  return "{\"jsonrpc\":\"1.0\",\"id\":" + std::to_string(request_id) + ",\"method\":\"" +
         std::string(rpc_method_name(capability)) + "\",\"params\":[]}";
}

Result<JsonRpcEnvelope> parse_json_rpc_envelope(const std::string_view payload) {
  JsonLimits limits;
  limits.maximum_bytes = 16'384U;
  limits.maximum_values = 128U;
  const auto parsed = parse_bounded_json(payload, limits);
  if (!parsed || parsed.value().type != JsonValue::Type::Object) {
    return Result<JsonRpcEnvelope>::failure(
        parsed ? Error::make(ErrorCode::MalformedPayload, "rpc", "RPC envelope is not an object")
               : parsed.error());
  }
  const auto* id = parsed.value().find("id");
  const auto* result = parsed.value().find("result");
  const auto* error = parsed.value().find("error");
  if (id == nullptr ||
      (id->type != JsonValue::Type::Number && id->type != JsonValue::Type::String) ||
      result == nullptr || error == nullptr) {
    return Result<JsonRpcEnvelope>::failure(
        Error::make(ErrorCode::MalformedPayload, "rpc", "RPC envelope lacks id/result/error"));
  }
  if ((id->type == JsonValue::Type::String && id->string.size() > 64U) ||
      (id->type == JsonValue::Type::Number && id->number.lexical.size() > 20U)) {
    return Result<JsonRpcEnvelope>::failure(
        Error::make(ErrorCode::LimitExceeded, "rpc", "RPC request ID exceeds its bound"));
  }
  if (id->type == JsonValue::Type::String && !printable_ascii(id->string)) {
    return Result<JsonRpcEnvelope>::failure(Error::make(
        ErrorCode::MalformedPayload, "rpc", "RPC request ID contains control characters"));
  }
  JsonRpcEnvelope envelope;
  envelope.request_id = id->type == JsonValue::Type::String ? id->string : id->number.lexical;
  envelope.has_result = result->type != JsonValue::Type::Null;
  envelope.has_error = error->type != JsonValue::Type::Null;
  if (envelope.has_result && envelope.has_error) {
    return Result<JsonRpcEnvelope>::failure(
        Error::make(ErrorCode::MalformedPayload, "rpc",
                    "RPC envelope cannot contain both a result and an error"));
  }
  if (envelope.has_error) {
    if (error->type != JsonValue::Type::Object) {
      return Result<JsonRpcEnvelope>::failure(
          Error::make(ErrorCode::MalformedPayload, "rpc", "RPC error is not an object"));
    }
    const auto* code = error->find("code");
    const auto* message = error->find("message");
    if (code == nullptr || code->type != JsonValue::Type::Number || message == nullptr ||
        message->type != JsonValue::Type::String || message->string.size() > 160U) {
      return Result<JsonRpcEnvelope>::failure(
          Error::make(ErrorCode::MalformedPayload, "rpc", "RPC error fields are invalid"));
    }
    const auto parsed_code = code->number.as_int64();
    if (!parsed_code) {
      return Result<JsonRpcEnvelope>::failure(parsed_code.error());
    }
    envelope.error_code = parsed_code.value();
    envelope.error_message = sanitized_ascii(message->string);
  }
  return Result<JsonRpcEnvelope>::success(std::move(envelope));
}

Result<void> StreamingGbtParser::parse(IBoundedByteReader& reader,
                                       const GbtStreamingLimits& limits) const {
  (void)reader;
  (void)limits;
  return Result<void>::failure(Error::make(
      ErrorCode::UnsupportedInPrototype, "rpc_gbt",
      "bounded streaming getblocktemplate parsing is a deferred security-gated adapter"));
}

} // namespace chainwatcher
