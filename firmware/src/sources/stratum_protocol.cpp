// SPDX-License-Identifier: Apache-2.0
#include "chainwatcher/sources/stratum_protocol.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>

#include "chainwatcher/net/bounded_json.hpp"

namespace chainwatcher {
namespace {

[[nodiscard]] Error stratum_error(std::string message) {
  return Error::make(ErrorCode::MalformedPayload, "stratum", std::move(message));
}

[[nodiscard]] bool is_hex(const std::string_view value) {
  if (value.empty() || value.size() % 2U != 0U) {
    return false;
  }
  for (const char character : value) {
    if (!std::isxdigit(static_cast<unsigned char>(character))) {
      return false;
    }
  }
  return true;
}

[[nodiscard]] Result<std::uint32_t> parse_hex_u32(const JsonValue& value) {
  if (value.type != JsonValue::Type::String || value.string.size() != 8U || !is_hex(value.string)) {
    return Result<std::uint32_t>::failure(stratum_error("32-bit hex field is invalid"));
  }
  std::uint32_t output = 0;
  const auto parsed =
      std::from_chars(value.string.data(), value.string.data() + value.string.size(), output, 16);
  if (parsed.ec != std::errc{}) {
    return Result<std::uint32_t>::failure(stratum_error("32-bit hex field cannot be converted"));
  }
  return Result<std::uint32_t>::success(output);
}

[[nodiscard]] Result<StratumMessage> parse_notification(const std::string_view method,
                                                        const JsonValue& params) {
  if (params.type != JsonValue::Type::Array) {
    return Result<StratumMessage>::failure(stratum_error("notification params are not an array"));
  }
  StratumMessage message;
  if (method == "mining.notify") {
    if (params.array.size() != 9U) {
      return Result<StratumMessage>::failure(
          stratum_error("mining.notify must contain exactly nine parameters"));
    }
    const auto& job_id = params.array[0];
    const auto& previous_hash = params.array[1];
    const auto& coinbase_prefix = params.array[2];
    const auto& coinbase_suffix = params.array[3];
    const auto& branches = params.array[4];
    if (job_id.type != JsonValue::Type::String || previous_hash.type != JsonValue::Type::String ||
        coinbase_prefix.type != JsonValue::Type::String ||
        coinbase_suffix.type != JsonValue::Type::String ||
        branches.type != JsonValue::Type::Array || !is_hex(coinbase_prefix.string) ||
        !is_hex(coinbase_suffix.string) || branches.array.size() > kMaximumMerkleBranches ||
        !message.job.job_id.set(job_id.string) ||
        !message.job.coinbase_prefix.set(coinbase_prefix.string) ||
        !message.job.coinbase_suffix.set(coinbase_suffix.string)) {
      return Result<StratumMessage>::failure(
          stratum_error("mining.notify bounded fields are invalid"));
    }
    const auto hash = BlockHash::parse(previous_hash.string);
    if (!hash) {
      return Result<StratumMessage>::failure(hash.error());
    }
    message.job.previous_hash = hash.value();
    for (std::size_t index = 0; index < branches.array.size(); ++index) {
      if (branches.array[index].type != JsonValue::Type::String) {
        return Result<StratumMessage>::failure(
            stratum_error("Merkle branch contains a non-string"));
      }
      const auto branch = BlockHash::parse(branches.array[index].string);
      if (!branch) {
        return Result<StratumMessage>::failure(branch.error());
      }
      message.job.merkle_branches[index] = branch.value();
    }
    message.job.merkle_branch_count = static_cast<std::uint8_t>(branches.array.size());
    const auto version = parse_hex_u32(params.array[5]);
    const auto bits = parse_hex_u32(params.array[6]);
    const auto ntime = parse_hex_u32(params.array[7]);
    if (!version || !bits || !ntime || params.array[8].type != JsonValue::Type::Boolean) {
      return Result<StratumMessage>::failure(
          stratum_error("mining.notify version/bits/time/clean fields are invalid"));
    }
    message.job.version = version.value();
    message.job.bits = bits.value();
    message.job.ntime = ntime.value();
    message.job.clean_jobs = params.array[8].boolean;
    message.kind = StratumMessageKind::MiningNotify;
    return Result<StratumMessage>::success(message);
  }
  if (method == "mining.set_difficulty") {
    if (params.array.size() != 1U || params.array[0].type != JsonValue::Type::Number) {
      return Result<StratumMessage>::failure(stratum_error("difficulty parameters are invalid"));
    }
    const auto difficulty = params.array[0].number.as_scaled_uint64(3U);
    if (!difficulty || difficulty.value() == 0U) {
      return Result<StratumMessage>::failure(stratum_error("difficulty must be positive"));
    }
    message.kind = StratumMessageKind::SetDifficulty;
    message.difficulty_milli = DifficultyMilli{difficulty.value()};
    return Result<StratumMessage>::success(message);
  }
  if (method == "mining.set_extranonce") {
    if (params.array.size() != 2U || params.array[0].type != JsonValue::Type::String ||
        params.array[1].type != JsonValue::Type::Number || !is_hex(params.array[0].string) ||
        !message.extranonce1.set(params.array[0].string)) {
      return Result<StratumMessage>::failure(stratum_error("extranonce parameters are invalid"));
    }
    const auto size = params.array[1].number.as_uint64();
    if (!size || size.value() == 0U || size.value() > 32U) {
      return Result<StratumMessage>::failure(stratum_error("extranonce2 size is invalid"));
    }
    message.kind = StratumMessageKind::SetExtranonce;
    message.extranonce2_size = static_cast<std::uint8_t>(size.value());
    return Result<StratumMessage>::success(message);
  }
  if (method == "client.show_message") {
    if (params.array.size() != 1U || params.array[0].type != JsonValue::Type::String ||
        !message.message.set(params.array[0].string)) {
      return Result<StratumMessage>::failure(stratum_error("show_message payload is invalid"));
    }
    message.kind = StratumMessageKind::ShowMessage;
    return Result<StratumMessage>::success(message);
  }
  if (method == "client.reconnect") {
    if (params.array.size() < 2U || params.array[0].type != JsonValue::Type::String ||
        params.array[1].type != JsonValue::Type::Number ||
        !message.reconnect_host.set(params.array[0].string)) {
      return Result<StratumMessage>::failure(stratum_error("reconnect payload is invalid"));
    }
    const auto port = params.array[1].number.as_uint64();
    if (!port || port.value() == 0U || port.value() > 65'535U) {
      return Result<StratumMessage>::failure(stratum_error("reconnect port is invalid"));
    }
    message.kind = StratumMessageKind::Reconnect;
    message.reconnect_port = static_cast<std::uint16_t>(port.value());
    return Result<StratumMessage>::success(message);
  }
  return Result<StratumMessage>::failure(
      Error::make(ErrorCode::Incompatible, "stratum", "notification method is unsupported"));
}

} // namespace

bool BoundedStratumJobHistory::remember(const StratumJobFingerprint& job) {
  if (job.job_id.empty() || job.previous_hash.is_zero() ||
      job.merkle_branch_count > kMaximumMerkleBranches) {
    return false;
  }
  if (job.clean_jobs) {
    clear();
  }
  for (std::size_t index = 0U; index < size_; ++index) {
    if (jobs_[index].job_id.view() == job.job_id.view()) {
      jobs_[index] = job;
      return true;
    }
  }
  jobs_[next_slot_] = job;
  next_slot_ = (next_slot_ + 1U) % jobs_.size();
  size_ = std::min(size_ + 1U, jobs_.size());
  return true;
}

std::optional<StratumJobFingerprint>
BoundedStratumJobHistory::find(const std::string_view job_id) const {
  if (job_id.empty())
    return std::nullopt;
  for (std::size_t index = 0U; index < size_; ++index) {
    if (jobs_[index].job_id.view() == job_id) {
      return jobs_[index];
    }
  }
  return std::nullopt;
}

void BoundedStratumJobHistory::clear() {
  jobs_ = {};
  size_ = 0U;
  next_slot_ = 0U;
}

Result<StratumMessage> parse_stratum_line(const std::string_view line) {
  if (line.empty() || line.size() > kMaximumStratumLineBytes ||
      line.find('\n') != std::string_view::npos || line.find('\r') != std::string_view::npos) {
    return Result<StratumMessage>::failure(
        Error::make(ErrorCode::LimitExceeded, "stratum", "JSON line length or framing is invalid"));
  }
  JsonLimits limits;
  limits.maximum_bytes = kMaximumStratumLineBytes;
  limits.maximum_string_bytes = 2'048U;
  limits.maximum_array_items = 40U;
  limits.maximum_values = 160U;
  const auto parsed = parse_bounded_json(line, limits);
  if (!parsed || parsed.value().type != JsonValue::Type::Object) {
    return Result<StratumMessage>::failure(parsed ? stratum_error("Stratum line is not an object")
                                                  : parsed.error());
  }
  const auto* method = parsed.value().find("method");
  const auto* params = parsed.value().find("params");
  if (method != nullptr) {
    if (method->type != JsonValue::Type::String || params == nullptr) {
      return Result<StratumMessage>::failure(stratum_error("notification envelope is invalid"));
    }
    return parse_notification(method->string, *params);
  }

  const auto* id = parsed.value().find("id");
  const auto* result = parsed.value().find("result");
  const auto* error = parsed.value().find("error");
  if (id == nullptr || result == nullptr || error == nullptr ||
      id->type != JsonValue::Type::Number) {
    return Result<StratumMessage>::failure(stratum_error("response envelope is invalid"));
  }
  const auto parsed_id = id->number.as_uint64();
  if (!parsed_id) {
    return Result<StratumMessage>::failure(parsed_id.error());
  }
  StratumMessage message;
  message.kind = StratumMessageKind::Response;
  message.request_id = parsed_id.value();
  message.response_accepted = error->type == JsonValue::Type::Null &&
                              ((result->type == JsonValue::Type::Boolean && result->boolean) ||
                               result->type == JsonValue::Type::Array);
  return Result<StratumMessage>::success(message);
}

bool reconnect_is_same_origin(const std::string_view configured_host,
                              const std::uint16_t configured_port,
                              const StratumMessage& reconnect) {
  if (reconnect.kind != StratumMessageKind::Reconnect ||
      reconnect.reconnect_port != configured_port ||
      reconnect.reconnect_host.view().size() != configured_host.size()) {
    return false;
  }
  for (std::size_t index = 0; index < configured_host.size(); ++index) {
    if (std::tolower(static_cast<unsigned char>(configured_host[index])) !=
        std::tolower(static_cast<unsigned char>(reconnect.reconnect_host.view()[index]))) {
      return false;
    }
  }
  return true;
}

Result<CkpoolSolvedEvent> CkpoolEventDecoder::decode(const std::string_view message) const {
  constexpr std::string_view prefix = "BLOCK SOLVED";
  if (message.size() < prefix.size() || message.substr(0U, prefix.size()) != prefix ||
      (message.size() > prefix.size() && message[prefix.size()] != ' ')) {
    return Result<CkpoolSolvedEvent>::failure(
        Error::make(ErrorCode::Incompatible, "ckpool", "message is not a supported solved event"));
  }
  CkpoolSolvedEvent event;
  std::string_view remainder = message.substr(prefix.size());
  while (!remainder.empty() && remainder.front() == ' ') {
    remainder.remove_prefix(1U);
  }
  bool saw_hash = false;
  bool saw_worker = false;
  while (!remainder.empty()) {
    const auto separator = remainder.find(' ');
    const std::string_view token = remainder.substr(0U, separator);
    if (token.size() >= 7U && token.substr(0U, 7U) == "worker=") {
      if (saw_worker || token.size() == 7U || !event.worker.set(token.substr(7U))) {
        return Result<CkpoolSolvedEvent>::failure(
            Error::make(ErrorCode::MalformedPayload, "ckpool",
                        "worker field is duplicate, empty, or exceeds its bound"));
      }
      saw_worker = true;
    } else if (token.size() >= 5U && token.substr(0U, 5U) == "hash=") {
      if (saw_hash) {
        return Result<CkpoolSolvedEvent>::failure(Error::make(
            ErrorCode::MalformedPayload, "ckpool", "solved event contains a duplicate block hash"));
      }
      const auto hash = BlockHash::parse(token.substr(5U));
      if (!hash) {
        return Result<CkpoolSolvedEvent>::failure(hash.error());
      }
      event.reported_hash = hash.value();
      saw_hash = true;
    } else {
      return Result<CkpoolSolvedEvent>::failure(Error::make(
          ErrorCode::Incompatible, "ckpool", "solved event contains an unsupported field"));
    }
    if (separator == std::string_view::npos) {
      remainder = {};
    } else {
      remainder.remove_prefix(separator + 1U);
      while (!remainder.empty() && remainder.front() == ' ') {
        remainder.remove_prefix(1U);
      }
    }
  }
  if (!saw_hash) {
    return Result<CkpoolSolvedEvent>::failure(Error::make(
        ErrorCode::MalformedPayload, "ckpool", "solved event lacks a reported block hash"));
  }
  const std::string identifier = "ckpool:" + event.reported_hash->to_hex().substr(0U, 16U);
  if (!event.event_id.set(identifier)) {
    return Result<CkpoolSolvedEvent>::failure(
        Error::make(ErrorCode::LimitExceeded, "ckpool", "event identifier exceeds its bound"));
  }
  return Result<CkpoolSolvedEvent>::success(event);
}

} // namespace chainwatcher
