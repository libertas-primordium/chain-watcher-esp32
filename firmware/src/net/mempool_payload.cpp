// SPDX-License-Identifier: Apache-2.0
#include "chainwatcher/net/mempool_payload.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <charconv>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>
#include <utility>

#include "chainwatcher/model/candidate_height.hpp"
#include "chainwatcher/net/array_object_framer.hpp"
#include "chainwatcher/net/projected_vsize.hpp"
#include "chainwatcher/net/streaming_json_validator.hpp"

namespace chainwatcher::net {
namespace {

[[nodiscard]] Error schema_error(std::string message) {
  return Error::make(ErrorCode::MalformedPayload, "mempool_schema", std::move(message));
}

[[nodiscard]] Result<std::uint64_t> required_unsigned(const JsonValue& object,
                                                      const std::string_view name) {
  const JsonValue* value = object.find(name);
  if (value == nullptr || value->type != JsonValue::Type::Number) {
    return Result<std::uint64_t>::failure(schema_error(
        "required numeric field is absent or has the wrong type: " + std::string(name)));
  }
  return value->number.as_uint64();
}

[[nodiscard]] Result<std::uint64_t> required_fee_rate(const JsonValue& object,
                                                      const std::string_view name) {
  const JsonValue* value = object.find(name);
  if (value == nullptr || value->type != JsonValue::Type::Number) {
    return Result<std::uint64_t>::failure(schema_error(
        "required fee-rate field is absent or has the wrong type: " + std::string(name)));
  }
  auto parsed = value->number.as_scaled_uint64(3U);
  if (!parsed || parsed.value() > kMaximumFeeRateMilli) {
    return Result<std::uint64_t>::failure(
        schema_error("fee rate is negative, non-finite, overflowing, or out of range"));
  }
  return parsed;
}

[[nodiscard]] Result<std::uint32_t> required_projected_vbytes(const JsonValue& object,
                                                              const std::string_view name) {
  const JsonValue* value = object.find(name);
  if (value == nullptr || value->type != JsonValue::Type::Number) {
    return Result<std::uint32_t>::failure(schema_error(
        "required virtual-size field is absent or has the wrong type: " + std::string(name)));
  }
  errno = 0;
  char* end = nullptr;
  const double wire_value = std::strtod(value->number.lexical.c_str(), &end);
  if (errno == ERANGE || end == nullptr ||
      end != value->number.lexical.c_str() + value->number.lexical.size()) {
    return Result<std::uint32_t>::failure(
        schema_error("projected virtual size is not a bounded finite number"));
  }
  std::uint32_t normalized = 0U;
  if (!normalize_projected_vbytes(wire_value, kMaximumBlockVBytes, normalized)) {
    return Result<std::uint32_t>::failure(
        schema_error("projected virtual size is outside its supported range"));
  }
  return Result<std::uint32_t>::success(normalized);
}

[[nodiscard]] Result<FeeBands> decode_fee_range(const JsonValue* range, const bool required) {
  FeeBands bands;
  if (range == nullptr) {
    return required ? Result<FeeBands>::failure(schema_error("required feeRange is absent"))
                    : Result<FeeBands>::success(bands);
  }
  if (range->type != JsonValue::Type::Array || range->array.empty()) {
    return Result<FeeBands>::failure(schema_error("feeRange must be a non-empty array"));
  }
  if (range->array.size() > kMaximumMempoolFeeRangeEntries) {
    return Result<FeeBands>::failure(
        Error::make(ErrorCode::LimitExceeded, "mempool_schema",
                    "feeRange exceeds the bounded source-entry limit"));
  }

  std::array<std::uint64_t, kMaximumMempoolFeeRangeEntries> source{};
  for (std::size_t index = 0U; index < range->array.size(); ++index) {
    if (range->array[index].type != JsonValue::Type::Number) {
      return Result<FeeBands>::failure(schema_error("feeRange contains a non-number"));
    }
    const auto parsed = range->array[index].number.as_scaled_uint64(3U);
    if (!parsed || parsed.value() > kMaximumFeeRateMilli) {
      return Result<FeeBands>::failure(schema_error(
          "feeRange contains a negative, non-finite, overflowing, or out-of-range rate"));
    }
    source[index] = parsed.value();
  }

  bands.count = static_cast<std::uint8_t>(kMempoolFeeBandCount);
  for (std::size_t output = 0U; output < kMempoolFeeBandCount; ++output) {
    const std::size_t source_index =
        range->array.size() == 1U
            ? 0U
            : output * (range->array.size() - 1U) / (kMempoolFeeBandCount - 1U);
    bands.values[output] = FeeRate{source[source_index]};
  }
  return Result<FeeBands>::success(bands);
}

template <std::size_t Capacity>
[[nodiscard]] bool copy_bounded_printable(const std::string_view input, char (&output)[Capacity]) {
  if (input.size() >= Capacity) {
    return false;
  }
  for (const char character : input) {
    const auto byte = static_cast<unsigned char>(character);
    if (byte < 0x20U || byte == 0x7fU) {
      return false;
    }
  }
  std::memcpy(output, input.data(), input.size());
  output[input.size()] = '\0';
  return true;
}

[[nodiscard]] bool strict_hash(const std::string_view input, char (&output)[65]) {
  if (input.size() != 64U) {
    return false;
  }
  bool nonzero = false;
  for (std::size_t index = 0U; index < input.size(); ++index) {
    const char byte = input[index];
    if (!((byte >= '0' && byte <= '9') || (byte >= 'a' && byte <= 'f') ||
          (byte >= 'A' && byte <= 'F'))) {
      return false;
    }
    nonzero = nonzero || byte != '0';
    output[index] = byte >= 'A' && byte <= 'F' ? static_cast<char>(byte + ('a' - 'A')) : byte;
  }
  output[64] = '\0';
  return nonzero;
}

class FixedJsonCursor {
public:
  explicit FixedJsonCursor(const std::string_view input) : input_(input) {}

  template <typename Callback>
  [[nodiscard]] bool object(Callback callback, const std::size_t depth = 0U) {
    if (depth >= 8U || !consume('{')) {
      return false;
    }
    space();
    if (consume('}')) {
      return true;
    }
    std::size_t members = 0U;
    while (members++ < 32U) {
      std::string_view key;
      bool escaped = false;
      if (!string(key, escaped) || escaped) {
        return false;
      }
      space();
      if (!consume(':')) {
        return false;
      }
      space();
      if (!callback(key, *this, depth + 1U)) {
        return false;
      }
      space();
      if (consume('}')) {
        return true;
      }
      if (!consume(',')) {
        return false;
      }
      space();
    }
    return false;
  }

  [[nodiscard]] bool string(std::string_view& raw, bool& escaped) {
    if (!consume('"')) {
      return false;
    }
    const std::size_t start = cursor_;
    escaped = false;
    bool escape_next = false;
    while (cursor_ < input_.size()) {
      const char byte = input_[cursor_++];
      if (escape_next) {
        escape_next = false;
        continue;
      }
      if (byte == '\\') {
        escaped = true;
        escape_next = true;
        continue;
      }
      if (byte == '"') {
        raw = input_.substr(start, cursor_ - start - 1U);
        return true;
      }
    }
    return false;
  }

  [[nodiscard]] bool number(std::string_view& lexical) {
    const std::size_t start = cursor_;
    while (cursor_ < input_.size()) {
      const char byte = input_[cursor_];
      if ((byte >= '0' && byte <= '9') || byte == '-' || byte == '+' || byte == '.' ||
          byte == 'e' || byte == 'E') {
        ++cursor_;
      } else {
        break;
      }
    }
    lexical = input_.substr(start, cursor_ - start);
    return !lexical.empty() && lexical.size() <= 40U;
  }

  template <typename Callback>
  [[nodiscard]] bool array(Callback callback, const std::size_t depth) {
    if (depth >= 8U || !consume('[')) {
      return false;
    }
    space();
    if (consume(']')) {
      return true;
    }
    std::size_t items = 0U;
    while (items < 256U) {
      if (!callback(items++, *this, depth + 1U)) {
        return false;
      }
      space();
      if (consume(']')) {
        return true;
      }
      if (!consume(',')) {
        return false;
      }
      space();
    }
    return false;
  }

  [[nodiscard]] bool skip(const std::size_t depth) {
    space();
    if (cursor_ >= input_.size() || depth >= 8U) {
      return false;
    }
    if (input_[cursor_] == '{') {
      return object([](const std::string_view, FixedJsonCursor& cursor,
                       const std::size_t child_depth) { return cursor.skip(child_depth); },
                    depth);
    }
    if (input_[cursor_] == '[') {
      return array([](const std::size_t, FixedJsonCursor& cursor,
                      const std::size_t child_depth) { return cursor.skip(child_depth); },
                   depth);
    }
    if (input_[cursor_] == '"') {
      std::string_view ignored;
      bool escaped = false;
      return string(ignored, escaped);
    }
    for (const std::string_view literal :
         {std::string_view{"true"}, std::string_view{"false"}, std::string_view{"null"}}) {
      if (input_.substr(cursor_, literal.size()) == literal) {
        cursor_ += literal.size();
        return true;
      }
    }
    std::string_view ignored;
    return number(ignored);
  }

  void space() {
    while (cursor_ < input_.size() && (input_[cursor_] == ' ' || input_[cursor_] == '\t' ||
                                       input_[cursor_] == '\r' || input_[cursor_] == '\n')) {
      ++cursor_;
    }
  }

  [[nodiscard]] bool finished() {
    space();
    return cursor_ == input_.size();
  }

private:
  [[nodiscard]] bool consume(const char expected) {
    if (cursor_ >= input_.size() || input_[cursor_] != expected) {
      return false;
    }
    ++cursor_;
    return true;
  }

  std::string_view input_;
  std::size_t cursor_{0U};
};

[[nodiscard]] bool fixed_json_is_valid(const std::string_view input) {
  if (input.size() < 2U || input.front() != '{') {
    return false;
  }
  StreamingJsonObjectValidator validator;
  validator.reset();
  for (std::size_t index = 1U; index < input.size(); ++index) {
    const StreamingJsonStatus status = validator.push(input[index]);
    if (status == StreamingJsonStatus::Complete) {
      return index + 1U == input.size();
    }
    if (status != StreamingJsonStatus::Reading) {
      return false;
    }
  }
  return false;
}

[[nodiscard]] bool unsigned_integer(const std::string_view lexical, std::uint64_t& output) {
  if (lexical.empty() || lexical.front() == '-') {
    return false;
  }
  const auto converted = std::from_chars(lexical.data(), lexical.data() + lexical.size(), output);
  return converted.ec == std::errc{} && converted.ptr == lexical.data() + lexical.size();
}

[[nodiscard]] bool scaled_unsigned(const std::string_view lexical,
                                   const std::uint32_t decimal_places, std::uint64_t& output) {
  if (lexical.empty() || lexical.size() > 40U || lexical.front() == '-') {
    return false;
  }
  std::array<char, 40U> digits{};
  std::size_t digit_count = 0U;
  std::size_t cursor = 0U;
  std::int64_t fractional_digits = 0;
  bool decimal_seen = false;
  while (cursor < lexical.size() && lexical[cursor] != 'e' && lexical[cursor] != 'E') {
    const char byte = lexical[cursor++];
    if (byte == '.') {
      if (decimal_seen) {
        return false;
      }
      decimal_seen = true;
      continue;
    }
    if (byte < '0' || byte > '9' || digit_count >= digits.size()) {
      return false;
    }
    digits[digit_count++] = byte;
    if (decimal_seen) {
      ++fractional_digits;
    }
  }
  if (digit_count == 0U) {
    return false;
  }
  std::int64_t exponent = 0;
  if (cursor < lexical.size()) {
    ++cursor;
    bool negative = false;
    if (cursor < lexical.size() && (lexical[cursor] == '+' || lexical[cursor] == '-')) {
      negative = lexical[cursor++] == '-';
    }
    if (cursor == lexical.size()) {
      return false;
    }
    while (cursor < lexical.size()) {
      if (lexical[cursor] < '0' || lexical[cursor] > '9' || exponent > 1'000) {
        return false;
      }
      exponent = exponent * 10 + (lexical[cursor++] - '0');
    }
    if (negative) {
      exponent = -exponent;
    }
  }
  const std::int64_t adjusted =
      exponent - fractional_digits + static_cast<std::int64_t>(decimal_places);
  std::size_t retained = digit_count;
  std::size_t zeros = 0U;
  if (adjusted < 0) {
    const auto removed = static_cast<std::uint64_t>(-adjusted);
    if (removed >= retained) {
      output = 0U;
      return true;
    }
    retained -= static_cast<std::size_t>(removed);
  } else {
    zeros = static_cast<std::size_t>(adjusted);
  }
  std::size_t first = 0U;
  while (first + 1U < retained && digits[first] == '0') {
    ++first;
  }
  if (retained - first + zeros > 20U) {
    return false;
  }
  output = 0U;
  for (std::size_t index = first; index < retained; ++index) {
    const auto digit = static_cast<std::uint64_t>(digits[index] - '0');
    if (output > (std::numeric_limits<std::uint64_t>::max() - digit) / 10ULL) {
      return false;
    }
    output = output * 10ULL + digit;
  }
  for (std::size_t index = 0U; index < zeros; ++index) {
    if (output > std::numeric_limits<std::uint64_t>::max() / 10ULL) {
      return false;
    }
    output *= 10ULL;
  }
  return true;
}

[[nodiscard]] bool projected_vbytes(const std::string_view lexical, std::uint32_t& output) {
  if (lexical.empty() || lexical.size() > 40U) {
    return false;
  }
  std::array<char, 41U> terminated{};
  std::memcpy(terminated.data(), lexical.data(), lexical.size());
  errno = 0;
  char* end = nullptr;
  const double value = std::strtod(terminated.data(), &end);
  return errno != ERANGE && end == terminated.data() + lexical.size() &&
         normalize_projected_vbytes(value, kMaximumBlockVBytes, output);
}

[[nodiscard]] bool fixed_fee_range(FixedJsonCursor& cursor, const std::size_t depth,
                                   FeeBands& output) {
  std::array<std::uint64_t, kMaximumMempoolFeeRangeEntries> source{};
  std::size_t count = 0U;
  const bool decoded = cursor.array(
      [&](const std::size_t, FixedJsonCursor& item, const std::size_t) {
        if (count >= source.size()) {
          return false;
        }
        std::string_view lexical;
        if (!item.number(lexical) || !scaled_unsigned(lexical, 3U, source[count]) ||
            source[count] > kMaximumFeeRateMilli) {
          return false;
        }
        count += 1U;
        return true;
      },
      depth);
  if (!decoded || count == 0U) {
    return false;
  }
  output.count = static_cast<std::uint8_t>(kMempoolFeeBandCount);
  for (std::size_t index = 0U; index < kMempoolFeeBandCount; ++index) {
    const std::size_t source_index =
        count == 1U ? 0U : index * (count - 1U) / (kMempoolFeeBandCount - 1U);
    output.values[index] = FeeRate{source[source_index]};
  }
  return true;
}

void build_candidate_raster(CandidateBlock& candidate) {
  candidate.raster.kind = RasterKind::AggregateFeeBands;
  const std::size_t cell_count = candidate.raster.cells.size();
  const std::size_t filled = std::min<std::size_t>(
      cell_count, (static_cast<std::uint64_t>(candidate.virtual_size->value) * cell_count +
                   kMaximumBlockVBytes - 1U) /
                      kMaximumBlockVBytes);
  for (std::size_t cell = 0U; cell < filled; ++cell) {
    const std::size_t band = std::min<std::size_t>(candidate.fee_bands.count - 1U,
                                                   (cell * candidate.fee_bands.count) /
                                                       std::max<std::size_t>(filled, 1U));
    candidate.raster.cells[cell] = static_cast<std::uint8_t>(band + 1U);
  }
}

void build_confirmed_raster(ConfirmedBlock& confirmed) {
  confirmed.raster.kind = RasterKind::ConfirmedFill;
  const std::size_t filled = std::min<std::size_t>(
      confirmed.raster.cells.size(),
      (static_cast<std::uint64_t>(confirmed.weight->value) * confirmed.raster.cells.size() +
       kMaximumBlockWeight - 1U) /
          kMaximumBlockWeight);
  for (std::size_t index = 0U; index < filled; ++index) {
    confirmed.raster.cells[index] = 5U;
  }
}

[[nodiscard]] Result<MempoolProjectionPayload>
decode_projection_fixed(const std::string_view object) {
  MempoolProjectionPayload payload;
  std::uint8_t seen = 0U;
  FixedJsonCursor cursor(object);
  const bool parsed = cursor.object(
      [&](const std::string_view key, FixedJsonCursor& value, const std::size_t depth) {
        std::string_view lexical;
        std::uint64_t integer = 0U;
        if (key == "blockSize") {
          if (!value.number(lexical) || !unsigned_integer(lexical, integer) || integer == 0U ||
              integer > kMaximumBlockWeight) {
            return false;
          }
          payload.block_size_bytes = static_cast<std::uint32_t>(integer);
          seen |= 1U << 0U;
          return true;
        }
        if (key == "blockVSize") {
          if (!value.number(lexical) || !projected_vbytes(lexical, payload.block_vsize)) {
            return false;
          }
          seen |= 1U << 1U;
          return true;
        }
        if (key == "nTx") {
          if (!value.number(lexical) || !unsigned_integer(lexical, integer) || integer == 0U ||
              integer > kMaximumTransactionCount) {
            return false;
          }
          payload.transaction_count = static_cast<std::uint32_t>(integer);
          seen |= 1U << 2U;
          return true;
        }
        if (key == "totalFees") {
          if (!value.number(lexical) || !unsigned_integer(lexical, integer) ||
              integer > kMaximumSatoshis) {
            return false;
          }
          payload.total_fees_satoshi = integer;
          seen |= 1U << 3U;
          return true;
        }
        if (key == "medianFee") {
          if (!value.number(lexical) || !scaled_unsigned(lexical, 3U, integer) ||
              integer > kMaximumFeeRateMilli) {
            return false;
          }
          payload.median_fee_millisatoshi_per_vbyte = integer;
          seen |= 1U << 4U;
          return true;
        }
        if (key == "feeRange") {
          if (!fixed_fee_range(value, depth, payload.fee_bands)) {
            return false;
          }
          seen |= 1U << 5U;
          return true;
        }
        return value.skip(depth);
      });
  if (!parsed || !cursor.finished() || seen != 0x3fU) {
    return Result<MempoolProjectionPayload>::failure(
        schema_error("projected block is malformed or incomplete"));
  }
  payload.valid = true;
  if (!mempool_projection_is_complete(payload)) {
    return Result<MempoolProjectionPayload>::failure(
        schema_error("projected block is internally incomplete"));
  }
  return Result<MempoolProjectionPayload>::success(payload);
}

[[nodiscard]] bool decode_pool_fixed(FixedJsonCursor& cursor, const std::size_t depth,
                                     MempoolConfirmedPayload& payload) {
  return cursor.object(
      [&](const std::string_view key, FixedJsonCursor& value, const std::size_t child_depth) {
        if (key == "slug" || key == "name") {
          std::string_view text;
          bool escaped = false;
          if (!value.string(text, escaped) || escaped) {
            return false;
          }
          return key == "slug" ? copy_bounded_printable(text, payload.pool_slug)
                               : copy_bounded_printable(text, payload.pool_name);
        }
        return value.skip(child_depth);
      },
      depth);
}

[[nodiscard]] bool decode_extras_fixed(FixedJsonCursor& cursor, const std::size_t depth,
                                       MempoolConfirmedPayload& payload) {
  return cursor.object(
      [&](const std::string_view key, FixedJsonCursor& value, const std::size_t child_depth) {
        std::string_view lexical;
        std::uint64_t integer = 0U;
        if (key == "totalFees") {
          if (!value.number(lexical) || !unsigned_integer(lexical, integer) ||
              integer > kMaximumSatoshis) {
            return false;
          }
          payload.has_total_fees = true;
          payload.total_fees_satoshi = integer;
          return true;
        }
        if (key == "medianFee") {
          if (!value.number(lexical) || !scaled_unsigned(lexical, 3U, integer) ||
              integer > kMaximumFeeRateMilli) {
            return false;
          }
          payload.has_median_fee = true;
          payload.median_fee_millisatoshi_per_vbyte = integer;
          return true;
        }
        if (key == "feeRange") {
          return fixed_fee_range(value, child_depth, payload.fee_bands);
        }
        if (key == "pool") {
          return decode_pool_fixed(value, child_depth, payload);
        }
        return value.skip(child_depth);
      },
      depth);
}

[[nodiscard]] Result<MempoolConfirmedPayload>
decode_confirmed_fixed(const std::string_view object) {
  MempoolConfirmedPayload payload;
  std::uint8_t seen = 0U;
  FixedJsonCursor cursor(object);
  const bool parsed = cursor.object(
      [&](const std::string_view key, FixedJsonCursor& value, const std::size_t depth) {
        std::string_view lexical;
        std::uint64_t integer = 0U;
        if (key == "id" || key == "previousblockhash") {
          std::string_view text;
          bool escaped = false;
          if (!value.string(text, escaped) || escaped) {
            return false;
          }
          if (key == "id") {
            if (!strict_hash(text, payload.hash_hex)) {
              return false;
            }
            seen |= 1U << 0U;
            return true;
          }
          return strict_hash(text, payload.previous_hash_hex);
        }
        if (key == "height" || key == "timestamp" || key == "tx_count" || key == "size" ||
            key == "weight") {
          if (!value.number(lexical) || !unsigned_integer(lexical, integer)) {
            return false;
          }
          if (key == "height") {
            if (integer == 0U || integer > 10'000'000U) {
              return false;
            }
            payload.height = static_cast<std::uint32_t>(integer);
            seen |= 1U << 1U;
          } else if (key == "timestamp") {
            if (integer < kBitcoinGenesisTimestamp || integer > kMaximumSourceTimestamp) {
              return false;
            }
            payload.source_timestamp = static_cast<std::uint32_t>(integer);
            seen |= 1U << 2U;
          } else if (key == "tx_count") {
            if (integer == 0U || integer > kMaximumTransactionCount) {
              return false;
            }
            payload.transaction_count = static_cast<std::uint32_t>(integer);
            seen |= 1U << 3U;
          } else if (key == "size") {
            if (integer == 0U || integer > kMaximumBlockWeight) {
              return false;
            }
            payload.size_bytes = static_cast<std::uint32_t>(integer);
            seen |= 1U << 4U;
          } else {
            if (integer == 0U || integer > kMaximumBlockWeight) {
              return false;
            }
            payload.weight_units = static_cast<std::uint32_t>(integer);
            seen |= 1U << 5U;
          }
          return true;
        }
        if (key == "extras") {
          return decode_extras_fixed(value, depth, payload);
        }
        return value.skip(depth);
      });
  if (!parsed || !cursor.finished() || seen != 0x3fU) {
    return Result<MempoolConfirmedPayload>::failure(
        schema_error("confirmed block is malformed or incomplete"));
  }
  payload.valid = true;
  if (!mempool_confirmed_is_complete(payload)) {
    return Result<MempoolConfirmedPayload>::failure(
        schema_error("confirmed block is internally incomplete"));
  }
  return Result<MempoolConfirmedPayload>::success(payload);
}

template <typename Payload, typename Decode>
[[nodiscard]] Result<Payload> decode_object_text(const std::string_view object, Decode decode) {
  if (object.empty() || object.size() >= kMaximumMempoolObjectBytes) {
    return Result<Payload>::failure(
        Error::make(ErrorCode::PayloadTooLarge, "mempool_schema",
                    "first response object exceeds its fixed byte limit"));
  }
  if (!json_object_keys_are_unique(object, 8U, 32U)) {
    return Result<Payload>::failure(
        schema_error("response object has duplicate, escaped, or excessive property keys"));
  }
  if (!fixed_json_is_valid(object)) {
    return Result<Payload>::failure(
        schema_error("response object is malformed or exceeds nesting limits"));
  }
  return decode(object);
}

template <typename Payload, typename Decode>
[[nodiscard]] Result<Payload> decode_array_text(const std::string_view payload,
                                                const bool allow_empty,
                                                const Payload& empty_payload, Decode decode) {
  if (payload.size() > kMaximumMempoolResponseBytes) {
    return Result<Payload>::failure(Error::make(ErrorCode::PayloadTooLarge, "mempool_framing",
                                                "response exceeds its total byte limit"));
  }
  std::array<char, kMaximumMempoolObjectBytes> object{};
  FirstObjectArrayFramer framer(object.data(), object.size(), kMaximumMempoolResponseBytes);
  for (const char byte : payload) {
    const ArrayFrameStatus status = framer.push(byte);
    if (status != ArrayFrameStatus::Reading) {
      if (status == ArrayFrameStatus::TooLarge) {
        return Result<Payload>::failure(
            Error::make(ErrorCode::PayloadTooLarge, "mempool_framing",
                        "response or first object exceeds its fixed byte limit"));
      }
      return Result<Payload>::failure(
          schema_error("response is not a valid top-level object array"));
    }
  }
  const ArrayFrameStatus status = framer.finish();
  if (status == ArrayFrameStatus::Empty && allow_empty) {
    return Result<Payload>::success(empty_payload);
  }
  if (status != ArrayFrameStatus::Complete) {
    const ErrorCode code = status == ArrayFrameStatus::TooLarge ? ErrorCode::PayloadTooLarge
                                                                : ErrorCode::MalformedPayload;
    return Result<Payload>::failure(
        Error::make(code, "mempool_framing",
                    status == ArrayFrameStatus::Empty
                        ? "confirmed-block response is empty"
                        : "response array is malformed, truncated, or exceeds its limit"));
  }
  return decode(std::string_view(object.data(), framer.first_object_size()));
}

} // namespace

bool mempool_projection_is_complete(const MempoolProjectionPayload& payload) {
  return !payload.empty && payload.valid && payload.block_size_bytes != 0U &&
         payload.block_size_bytes <= kMaximumBlockWeight && payload.block_vsize != 0U &&
         payload.block_vsize <= kMaximumBlockVBytes && payload.transaction_count != 0U &&
         payload.transaction_count <= kMaximumTransactionCount &&
         payload.total_fees_satoshi <= kMaximumSatoshis &&
         payload.median_fee_millisatoshi_per_vbyte <= kMaximumFeeRateMilli &&
         payload.fee_bands.count == kMempoolFeeBandCount;
}

bool mempool_projection_is_empty(const MempoolProjectionPayload& payload) {
  if (!payload.empty || payload.valid || payload.block_size_bytes != 0U ||
      payload.block_vsize != 0U || payload.transaction_count != 0U ||
      payload.total_fees_satoshi != 0U || payload.median_fee_millisatoshi_per_vbyte != 0U ||
      payload.fee_bands.count != 0U) {
    return false;
  }
  return std::all_of(payload.fee_bands.values.begin(), payload.fee_bands.values.end(),
                     [](const FeeRate rate) { return rate.milli_sats_per_vbyte == 0U; });
}

bool mempool_confirmed_is_complete(const MempoolConfirmedPayload& payload) {
  const auto hash = BlockHash::parse(payload.hash_hex);
  return payload.valid && hash && !hash.value().is_zero() && payload.height != 0U &&
         payload.height <= 10'000'000U && payload.source_timestamp >= kBitcoinGenesisTimestamp &&
         payload.transaction_count != 0U && payload.transaction_count <= kMaximumTransactionCount &&
         payload.size_bytes != 0U && payload.size_bytes <= kMaximumBlockWeight &&
         payload.weight_units != 0U && payload.weight_units <= kMaximumBlockWeight &&
         payload.total_fees_satoshi <= kMaximumSatoshis &&
         payload.median_fee_millisatoshi_per_vbyte <= kMaximumFeeRateMilli &&
         payload.fee_bands.count <= kMempoolFeeBandCount;
}

Result<MempoolProjectionPayload> decode_mempool_projection_value(const JsonValue& object) {
  if (object.type != JsonValue::Type::Object) {
    return Result<MempoolProjectionPayload>::failure(
        schema_error("first projection item must be an object"));
  }
  const auto block_size = required_unsigned(object, "blockSize");
  const auto block_vsize = required_projected_vbytes(object, "blockVSize");
  const auto transaction_count = required_unsigned(object, "nTx");
  const auto total_fees = required_unsigned(object, "totalFees");
  const auto median_fee = required_fee_rate(object, "medianFee");
  const auto bands = decode_fee_range(object.find("feeRange"), true);
  if (!block_size || !block_vsize || !transaction_count || !total_fees || !median_fee || !bands) {
    if (!block_size)
      return Result<MempoolProjectionPayload>::failure(block_size.error());
    if (!block_vsize)
      return Result<MempoolProjectionPayload>::failure(block_vsize.error());
    if (!transaction_count)
      return Result<MempoolProjectionPayload>::failure(transaction_count.error());
    if (!total_fees)
      return Result<MempoolProjectionPayload>::failure(total_fees.error());
    if (!median_fee)
      return Result<MempoolProjectionPayload>::failure(median_fee.error());
    return Result<MempoolProjectionPayload>::failure(bands.error());
  }
  if (block_size.value() == 0U || block_size.value() > kMaximumBlockWeight ||
      transaction_count.value() == 0U || transaction_count.value() > kMaximumTransactionCount ||
      total_fees.value() > kMaximumSatoshis) {
    return Result<MempoolProjectionPayload>::failure(
        schema_error("projected block contains an out-of-range value"));
  }

  MempoolProjectionPayload payload;
  payload.block_size_bytes = static_cast<std::uint32_t>(block_size.value());
  payload.block_vsize = block_vsize.value();
  payload.transaction_count = static_cast<std::uint32_t>(transaction_count.value());
  payload.total_fees_satoshi = total_fees.value();
  payload.median_fee_millisatoshi_per_vbyte = median_fee.value();
  payload.fee_bands = bands.value();
  payload.valid = true;
  if (!mempool_projection_is_complete(payload)) {
    return Result<MempoolProjectionPayload>::failure(
        schema_error("projected block is internally incomplete"));
  }
  return Result<MempoolProjectionPayload>::success(payload);
}

Result<MempoolConfirmedPayload> decode_mempool_confirmed_value(const JsonValue& object) {
  if (object.type != JsonValue::Type::Object) {
    return Result<MempoolConfirmedPayload>::failure(
        schema_error("first confirmed item must be an object"));
  }
  const JsonValue* id = object.find("id");
  const auto height = required_unsigned(object, "height");
  const auto timestamp = required_unsigned(object, "timestamp");
  const auto transaction_count = required_unsigned(object, "tx_count");
  const auto size = required_unsigned(object, "size");
  const auto weight = required_unsigned(object, "weight");
  if (id == nullptr || id->type != JsonValue::Type::String || !height || !timestamp ||
      !transaction_count || !size || !weight) {
    return Result<MempoolConfirmedPayload>::failure(
        schema_error("confirmed block is missing a required field"));
  }
  if (height.value() == 0U || height.value() > 10'000'000U ||
      timestamp.value() < kBitcoinGenesisTimestamp || timestamp.value() > kMaximumSourceTimestamp ||
      transaction_count.value() == 0U || transaction_count.value() > kMaximumTransactionCount ||
      size.value() == 0U || size.value() > kMaximumBlockWeight || weight.value() == 0U ||
      weight.value() > kMaximumBlockWeight) {
    return Result<MempoolConfirmedPayload>::failure(
        schema_error("confirmed block contains an out-of-range value"));
  }

  MempoolConfirmedPayload payload;
  if (!strict_hash(id->string, payload.hash_hex)) {
    return Result<MempoolConfirmedPayload>::failure(
        schema_error("confirmed block id is not a nonzero block hash"));
  }
  if (const JsonValue* parent = object.find("previousblockhash"); parent != nullptr) {
    if (parent->type != JsonValue::Type::String ||
        !strict_hash(parent->string, payload.previous_hash_hex)) {
      return Result<MempoolConfirmedPayload>::failure(
          schema_error("previousblockhash is not a nonzero block hash"));
    }
  }
  payload.height = static_cast<std::uint32_t>(height.value());
  payload.source_timestamp = static_cast<std::uint32_t>(timestamp.value());
  payload.transaction_count = static_cast<std::uint32_t>(transaction_count.value());
  payload.size_bytes = static_cast<std::uint32_t>(size.value());
  payload.weight_units = static_cast<std::uint32_t>(weight.value());

  if (const JsonValue* extras = object.find("extras"); extras != nullptr) {
    if (extras->type != JsonValue::Type::Object) {
      return Result<MempoolConfirmedPayload>::failure(
          schema_error("extras must be an object when present"));
    }
    if (const JsonValue* fees = extras->find("totalFees"); fees != nullptr) {
      if (fees->type != JsonValue::Type::Number) {
        return Result<MempoolConfirmedPayload>::failure(
            schema_error("extras.totalFees is not numeric"));
      }
      const auto parsed = fees->number.as_uint64();
      if (!parsed || parsed.value() > kMaximumSatoshis) {
        return Result<MempoolConfirmedPayload>::failure(
            schema_error("extras.totalFees is invalid"));
      }
      payload.has_total_fees = true;
      payload.total_fees_satoshi = parsed.value();
    }
    if (const JsonValue* median = extras->find("medianFee"); median != nullptr) {
      if (median->type != JsonValue::Type::Number) {
        return Result<MempoolConfirmedPayload>::failure(
            schema_error("extras.medianFee is not numeric"));
      }
      const auto parsed = median->number.as_scaled_uint64(3U);
      if (!parsed || parsed.value() > kMaximumFeeRateMilli) {
        return Result<MempoolConfirmedPayload>::failure(
            schema_error("extras.medianFee is invalid"));
      }
      payload.has_median_fee = true;
      payload.median_fee_millisatoshi_per_vbyte = parsed.value();
    }
    if (const JsonValue* fee_range = extras->find("feeRange"); fee_range != nullptr) {
      const auto parsed = decode_fee_range(fee_range, false);
      if (!parsed) {
        return Result<MempoolConfirmedPayload>::failure(parsed.error());
      }
      payload.fee_bands = parsed.value();
    }
    if (const JsonValue* pool = extras->find("pool"); pool != nullptr) {
      if (pool->type != JsonValue::Type::Object) {
        return Result<MempoolConfirmedPayload>::failure(
            schema_error("extras.pool must be an object when present"));
      }
      const JsonValue* slug = pool->find("slug");
      const JsonValue* name = pool->find("name");
      if ((slug != nullptr && slug->type != JsonValue::Type::String) ||
          (name != nullptr && name->type != JsonValue::Type::String) ||
          (slug != nullptr && !copy_bounded_printable(slug->string, payload.pool_slug)) ||
          (name != nullptr && !copy_bounded_printable(name->string, payload.pool_name))) {
        return Result<MempoolConfirmedPayload>::failure(
            schema_error("pool identity is invalid or exceeds its bound"));
      }
    }
  }
  payload.valid = true;
  if (!mempool_confirmed_is_complete(payload)) {
    return Result<MempoolConfirmedPayload>::failure(
        schema_error("confirmed block is internally incomplete"));
  }
  return Result<MempoolConfirmedPayload>::success(payload);
}

Result<MempoolProjectionPayload> decode_mempool_projection_object(const std::string_view object) {
  return decode_object_text<MempoolProjectionPayload>(object, decode_projection_fixed);
}

Result<MempoolConfirmedPayload> decode_mempool_confirmed_object(const std::string_view object) {
  return decode_object_text<MempoolConfirmedPayload>(object, decode_confirmed_fixed);
}

Result<MempoolProjectionPayload> decode_mempool_projection_array(const std::string_view payload) {
  MempoolProjectionPayload empty;
  empty.empty = true;
  return decode_array_text<MempoolProjectionPayload>(payload, true, empty,
                                                     decode_mempool_projection_object);
}

Result<MempoolConfirmedPayload> decode_mempool_confirmed_array(const std::string_view payload) {
  return decode_array_text<MempoolConfirmedPayload>(payload, false, MempoolConfirmedPayload{},
                                                    decode_mempool_confirmed_object);
}

Result<CandidateBlock> normalize_mempool_projection(const MempoolProjectionPayload& payload,
                                                    const ConfirmedBlock* confirmed_tip,
                                                    const std::string_view source_identity) {
  if (mempool_projection_is_empty(payload)) {
    return Result<CandidateBlock>::success(CandidateBlock{});
  }
  if (!mempool_projection_is_complete(payload)) {
    return Result<CandidateBlock>::failure(schema_error("projection payload is incomplete"));
  }

  CandidateBlock candidate;
  candidate.kind = CandidateKind::MempoolProjection;
  candidate.virtual_size = VirtualBytes{payload.block_vsize};
  candidate.transaction_count = TransactionCount{payload.transaction_count};
  candidate.total_fees = Satoshis{payload.total_fees_satoshi};
  candidate.median_fee_rate = FeeRate{payload.median_fee_millisatoshi_per_vbyte};
  candidate.fee_bands = payload.fee_bands;
  candidate.freshness = Freshness::Fresh;
  if (!candidate.source_identity.set(source_identity)) {
    return Result<CandidateBlock>::failure(
        schema_error("source identity exceeds its fixed rendering bound"));
  }
  candidate.capabilities.add(Capability::VirtualSize);
  candidate.capabilities.add(Capability::Fullness);
  candidate.capabilities.add(Capability::TransactionCount);
  candidate.capabilities.add(Capability::TotalFees);
  candidate.capabilities.add(Capability::MedianFeeRate);
  candidate.capabilities.add(Capability::FeeDistribution);
  if (const auto derived_height = derive_projected_height(confirmed_tip)) {
    candidate.height = derived_height;
    candidate.capabilities.add(Capability::Height);
  }
  build_candidate_raster(candidate);
  const auto validated = validate_candidate(candidate);
  if (!validated) {
    return Result<CandidateBlock>::failure(validated.error());
  }
  return Result<CandidateBlock>::success(candidate);
}

Result<ConfirmedBlock> normalize_mempool_confirmed(const MempoolConfirmedPayload& payload) {
  if (!mempool_confirmed_is_complete(payload)) {
    return Result<ConfirmedBlock>::failure(schema_error("confirmed payload is incomplete"));
  }
  const auto hash = BlockHash::parse(payload.hash_hex);
  if (!hash) {
    return Result<ConfirmedBlock>::failure(hash.error());
  }

  ConfirmedBlock confirmed;
  confirmed.hash = hash.value();
  if (payload.previous_hash_hex[0] != '\0') {
    const auto parent = BlockHash::parse(payload.previous_hash_hex);
    if (!parent || parent.value().is_zero()) {
      return Result<ConfirmedBlock>::failure(schema_error("confirmed parent hash is invalid"));
    }
    confirmed.parent_hash = parent.value();
  }
  confirmed.height = BlockHeight{payload.height};
  confirmed.timestamp = UnixSeconds{payload.source_timestamp};
  confirmed.transaction_count = TransactionCount{payload.transaction_count};
  confirmed.size_bytes = payload.size_bytes;
  confirmed.weight = WeightUnits{payload.weight_units};
  confirmed.valid = true;
  confirmed.freshness = Freshness::Fresh;
  confirmed.capabilities.add(Capability::Hash);
  confirmed.capabilities.add(Capability::Height);
  confirmed.capabilities.add(Capability::Timestamp);
  confirmed.capabilities.add(Capability::TransactionCount);
  confirmed.capabilities.add(Capability::Weight);
  if (payload.has_total_fees) {
    confirmed.total_fees = Satoshis{payload.total_fees_satoshi};
    confirmed.capabilities.add(Capability::TotalFees);
  }
  if (payload.has_median_fee) {
    confirmed.median_fee_rate = FeeRate{payload.median_fee_millisatoshi_per_vbyte};
    confirmed.capabilities.add(Capability::MedianFeeRate);
  }
  confirmed.fee_bands = payload.fee_bands;
  if (confirmed.fee_bands.count != 0U) {
    confirmed.capabilities.add(Capability::FeeDistribution);
  }
  if (payload.pool_slug[0] != '\0') {
    if (!confirmed.pool_slug.set(payload.pool_slug) ||
        !confirmed.pool_name.set(payload.pool_name)) {
      return Result<ConfirmedBlock>::failure(
          schema_error("pool identity exceeds its domain bound"));
    }
    confirmed.capabilities.add(Capability::PoolAttribution);
  }
  build_confirmed_raster(confirmed);
  const auto validated = validate_confirmed(confirmed);
  if (!validated) {
    return Result<ConfirmedBlock>::failure(validated.error());
  }
  return Result<ConfirmedBlock>::success(confirmed);
}

} // namespace chainwatcher::net
