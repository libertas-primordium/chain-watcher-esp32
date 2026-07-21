// SPDX-License-Identifier: Apache-2.0
#include "chainwatcher/net/bounded_json.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <limits>

namespace chainwatcher {
namespace {

[[nodiscard]] Error json_error(const ErrorCode code, std::string message) {
  return Error::make(code, "json", std::move(message));
}

[[nodiscard]] bool is_digit(const char character) {
  return character >= '0' && character <= '9';
}

[[nodiscard]] Result<std::uint64_t> parse_unsigned_scaled(std::string_view lexical,
                                                          const std::uint32_t decimal_places) {
  if (lexical.empty() || lexical.front() == '-') {
    return Result<std::uint64_t>::failure(
        json_error(ErrorCode::MalformedPayload, "number is not unsigned"));
  }
  std::size_t cursor = lexical.front() == '+' ? 1U : 0U;
  std::string digits;
  digits.reserve(lexical.size());
  std::int64_t fractional_digits = 0;
  bool decimal_seen = false;
  bool any_digit = false;
  while (cursor < lexical.size() && lexical[cursor] != 'e' && lexical[cursor] != 'E') {
    const char character = lexical[cursor++];
    if (character == '.') {
      if (decimal_seen) {
        return Result<std::uint64_t>::failure(
            json_error(ErrorCode::MalformedPayload, "number contains two decimal points"));
      }
      decimal_seen = true;
      continue;
    }
    if (!is_digit(character)) {
      return Result<std::uint64_t>::failure(
          json_error(ErrorCode::MalformedPayload, "number contains an invalid character"));
    }
    any_digit = true;
    digits.push_back(character);
    if (decimal_seen) {
      ++fractional_digits;
    }
  }
  if (!any_digit) {
    return Result<std::uint64_t>::failure(
        json_error(ErrorCode::MalformedPayload, "number contains no digits"));
  }

  std::int64_t exponent = 0;
  if (cursor < lexical.size()) {
    ++cursor;
    bool negative_exponent = false;
    if (cursor < lexical.size() && (lexical[cursor] == '+' || lexical[cursor] == '-')) {
      negative_exponent = lexical[cursor] == '-';
      ++cursor;
    }
    if (cursor == lexical.size()) {
      return Result<std::uint64_t>::failure(
          json_error(ErrorCode::MalformedPayload, "number exponent is empty"));
    }
    while (cursor < lexical.size()) {
      if (!is_digit(lexical[cursor])) {
        return Result<std::uint64_t>::failure(
            json_error(ErrorCode::MalformedPayload, "number exponent is invalid"));
      }
      if (exponent > 1'000) {
        return Result<std::uint64_t>::failure(
            json_error(ErrorCode::LimitExceeded, "number exponent exceeds its limit"));
      }
      exponent = exponent * 10 + (lexical[cursor++] - '0');
    }
    if (negative_exponent) {
      exponent = -exponent;
    }
  }

  const std::int64_t adjusted_exponent =
      exponent - fractional_digits + static_cast<std::int64_t>(decimal_places);
  std::size_t retained_digits = digits.size();
  std::size_t appended_zeros = 0;
  if (adjusted_exponent < 0) {
    const auto removed = static_cast<std::uint64_t>(-adjusted_exponent);
    if (removed >= retained_digits) {
      return Result<std::uint64_t>::success(0U);
    }
    retained_digits -= static_cast<std::size_t>(removed);
  } else {
    appended_zeros = static_cast<std::size_t>(adjusted_exponent);
  }

  while (retained_digits > 1U && digits[0] == '0') {
    digits.erase(digits.begin());
    --retained_digits;
  }
  if (retained_digits + appended_zeros > 20U) {
    return Result<std::uint64_t>::failure(
        json_error(ErrorCode::LimitExceeded, "number overflows uint64"));
  }
  std::uint64_t value = 0;
  for (std::size_t index = 0; index < retained_digits; ++index) {
    const auto digit = static_cast<std::uint64_t>(digits[index] - '0');
    if (value > (std::numeric_limits<std::uint64_t>::max() - digit) / 10ULL) {
      return Result<std::uint64_t>::failure(
          json_error(ErrorCode::LimitExceeded, "number overflows uint64"));
    }
    value = value * 10ULL + digit;
  }
  for (std::size_t index = 0; index < appended_zeros; ++index) {
    if (value > std::numeric_limits<std::uint64_t>::max() / 10ULL) {
      return Result<std::uint64_t>::failure(
          json_error(ErrorCode::LimitExceeded, "number overflows uint64"));
    }
    value *= 10ULL;
  }
  return Result<std::uint64_t>::success(value);
}

class Parser {
public:
  Parser(const std::string_view input, const JsonLimits& limits) : input_(input), limits_(limits) {}

  [[nodiscard]] Result<JsonValue> parse() {
    if (input_.size() > limits_.maximum_bytes) {
      return Result<JsonValue>::failure(
          json_error(ErrorCode::PayloadTooLarge, "JSON body exceeds the byte limit"));
    }
    skip_space();
    auto result = parse_value(0U);
    if (!result) {
      return result;
    }
    skip_space();
    if (cursor_ != input_.size()) {
      return Result<JsonValue>::failure(
          json_error(ErrorCode::MalformedPayload, "trailing bytes follow the JSON value"));
    }
    return result;
  }

private:
  [[nodiscard]] Result<JsonValue> parse_value(const std::size_t depth) {
    if (depth > limits_.maximum_depth) {
      return Result<JsonValue>::failure(
          json_error(ErrorCode::LimitExceeded, "JSON nesting exceeds the depth limit"));
    }
    if (++values_ > limits_.maximum_values) {
      return Result<JsonValue>::failure(
          json_error(ErrorCode::LimitExceeded, "JSON value count exceeds the limit"));
    }
    skip_space();
    if (cursor_ >= input_.size()) {
      return Result<JsonValue>::failure(
          json_error(ErrorCode::MalformedPayload, "JSON value is truncated"));
    }
    const char marker = input_[cursor_];
    if (marker == '{') {
      return parse_object(depth + 1U);
    }
    if (marker == '[') {
      return parse_array(depth + 1U);
    }
    if (marker == '"') {
      auto text = parse_string();
      if (!text) {
        return Result<JsonValue>::failure(text.error());
      }
      JsonValue value;
      value.type = JsonValue::Type::String;
      value.string = std::move(text.value());
      return Result<JsonValue>::success(std::move(value));
    }
    if (marker == 't' || marker == 'f' || marker == 'n') {
      return parse_literal();
    }
    if (marker == '-' || is_digit(marker)) {
      return parse_number();
    }
    return Result<JsonValue>::failure(
        json_error(ErrorCode::MalformedPayload, "unexpected JSON token"));
  }

  [[nodiscard]] Result<JsonValue> parse_object(const std::size_t depth) {
    ++cursor_;
    JsonValue value;
    value.type = JsonValue::Type::Object;
    skip_space();
    if (consume('}')) {
      return Result<JsonValue>::success(std::move(value));
    }
    while (cursor_ < input_.size()) {
      if (value.object.size() >= limits_.maximum_object_members) {
        return Result<JsonValue>::failure(
            json_error(ErrorCode::LimitExceeded, "JSON object exceeds the member limit"));
      }
      auto key = parse_string();
      if (!key) {
        return Result<JsonValue>::failure(key.error());
      }
      if (limits_.reject_duplicate_keys) {
        for (const auto& existing : value.object) {
          if (existing.first == key.value()) {
            return Result<JsonValue>::failure(
                json_error(ErrorCode::MalformedPayload, "duplicate JSON object key"));
          }
        }
      }
      skip_space();
      if (!consume(':')) {
        return Result<JsonValue>::failure(
            json_error(ErrorCode::MalformedPayload, "JSON object key lacks a colon"));
      }
      auto child = parse_value(depth);
      if (!child) {
        return child;
      }
      value.object.emplace_back(std::move(key.value()), std::move(child.value()));
      skip_space();
      if (consume('}')) {
        return Result<JsonValue>::success(std::move(value));
      }
      if (!consume(',')) {
        return Result<JsonValue>::failure(
            json_error(ErrorCode::MalformedPayload, "JSON object is missing a comma"));
      }
      skip_space();
    }
    return Result<JsonValue>::failure(
        json_error(ErrorCode::MalformedPayload, "JSON object is truncated"));
  }

  [[nodiscard]] Result<JsonValue> parse_array(const std::size_t depth) {
    ++cursor_;
    JsonValue value;
    value.type = JsonValue::Type::Array;
    skip_space();
    if (consume(']')) {
      return Result<JsonValue>::success(std::move(value));
    }
    while (cursor_ < input_.size()) {
      if (value.array.size() >= limits_.maximum_array_items) {
        return Result<JsonValue>::failure(
            json_error(ErrorCode::LimitExceeded, "JSON array exceeds the item limit"));
      }
      auto child = parse_value(depth);
      if (!child) {
        return child;
      }
      value.array.push_back(std::move(child.value()));
      skip_space();
      if (consume(']')) {
        return Result<JsonValue>::success(std::move(value));
      }
      if (!consume(',')) {
        return Result<JsonValue>::failure(
            json_error(ErrorCode::MalformedPayload, "JSON array is missing a comma"));
      }
      skip_space();
    }
    return Result<JsonValue>::failure(
        json_error(ErrorCode::MalformedPayload, "JSON array is truncated"));
  }

  [[nodiscard]] Result<std::string> parse_string() {
    skip_space();
    if (!consume('"')) {
      return Result<std::string>::failure(
          json_error(ErrorCode::MalformedPayload, "expected a JSON string"));
    }
    std::string output;
    output.reserve(std::min<std::size_t>(limits_.maximum_string_bytes, 32U));
    while (cursor_ < input_.size()) {
      const unsigned char byte = static_cast<unsigned char>(input_[cursor_++]);
      if (byte == '"') {
        return Result<std::string>::success(std::move(output));
      }
      if (byte < 0x20U) {
        return Result<std::string>::failure(
            json_error(ErrorCode::MalformedPayload, "JSON string contains a control byte"));
      }
      char decoded = static_cast<char>(byte);
      if (byte == '\\') {
        if (cursor_ >= input_.size()) {
          return Result<std::string>::failure(
              json_error(ErrorCode::MalformedPayload, "JSON escape is truncated"));
        }
        const char escape = input_[cursor_++];
        switch (escape) {
        case '"':
        case '\\':
        case '/':
          decoded = escape;
          break;
        case 'b':
          decoded = '\b';
          break;
        case 'f':
          decoded = '\f';
          break;
        case 'n':
          decoded = '\n';
          break;
        case 'r':
          decoded = '\r';
          break;
        case 't':
          decoded = '\t';
          break;
        case 'u':
          if (cursor_ + 4U > input_.size()) {
            return Result<std::string>::failure(
                json_error(ErrorCode::MalformedPayload, "Unicode escape is truncated"));
          }
          for (std::size_t index = 0; index < 4U; ++index) {
            if (!std::isxdigit(static_cast<unsigned char>(input_[cursor_ + index]))) {
              return Result<std::string>::failure(
                  json_error(ErrorCode::MalformedPayload, "Unicode escape is invalid"));
            }
          }
          cursor_ += 4U;
          // Boundary parsers need not retain arbitrary Unicode; the rendering boundary sanitizes
          // it.
          decoded = '?';
          break;
        default:
          return Result<std::string>::failure(
              json_error(ErrorCode::MalformedPayload, "JSON escape is invalid"));
        }
      }
      if (output.size() >= limits_.maximum_string_bytes) {
        return Result<std::string>::failure(
            json_error(ErrorCode::LimitExceeded, "JSON string exceeds the byte limit"));
      }
      output.push_back(decoded);
    }
    return Result<std::string>::failure(
        json_error(ErrorCode::MalformedPayload, "JSON string is truncated"));
  }

  [[nodiscard]] Result<JsonValue> parse_number() {
    const std::size_t start = cursor_;
    if (consume('-') && cursor_ >= input_.size()) {
      return Result<JsonValue>::failure(
          json_error(ErrorCode::MalformedPayload, "JSON number is truncated"));
    }
    if (consume('0')) {
      if (cursor_ < input_.size() && is_digit(input_[cursor_])) {
        return Result<JsonValue>::failure(
            json_error(ErrorCode::MalformedPayload, "JSON number has a leading zero"));
      }
    } else {
      if (cursor_ >= input_.size() || !is_digit(input_[cursor_])) {
        return Result<JsonValue>::failure(
            json_error(ErrorCode::MalformedPayload, "JSON number lacks an integer part"));
      }
      while (cursor_ < input_.size() && is_digit(input_[cursor_])) {
        ++cursor_;
      }
    }
    if (consume('.')) {
      if (cursor_ >= input_.size() || !is_digit(input_[cursor_])) {
        return Result<JsonValue>::failure(
            json_error(ErrorCode::MalformedPayload, "JSON number lacks fractional digits"));
      }
      while (cursor_ < input_.size() && is_digit(input_[cursor_])) {
        ++cursor_;
      }
    }
    if (cursor_ < input_.size() && (input_[cursor_] == 'e' || input_[cursor_] == 'E')) {
      ++cursor_;
      if (cursor_ < input_.size() && (input_[cursor_] == '+' || input_[cursor_] == '-')) {
        ++cursor_;
      }
      if (cursor_ >= input_.size() || !is_digit(input_[cursor_])) {
        return Result<JsonValue>::failure(
            json_error(ErrorCode::MalformedPayload, "JSON number lacks exponent digits"));
      }
      while (cursor_ < input_.size() && is_digit(input_[cursor_])) {
        ++cursor_;
      }
    }
    if (cursor_ - start > 40U) {
      return Result<JsonValue>::failure(
          json_error(ErrorCode::LimitExceeded, "JSON number exceeds the lexical limit"));
    }
    JsonValue value;
    value.type = JsonValue::Type::Number;
    value.number.lexical = std::string(input_.substr(start, cursor_ - start));
    return Result<JsonValue>::success(std::move(value));
  }

  [[nodiscard]] Result<JsonValue> parse_literal() {
    JsonValue value;
    if (input_.substr(cursor_, 4U) == "true") {
      cursor_ += 4U;
      value.type = JsonValue::Type::Boolean;
      value.boolean = true;
      return Result<JsonValue>::success(std::move(value));
    }
    if (input_.substr(cursor_, 5U) == "false") {
      cursor_ += 5U;
      value.type = JsonValue::Type::Boolean;
      value.boolean = false;
      return Result<JsonValue>::success(std::move(value));
    }
    if (input_.substr(cursor_, 4U) == "null") {
      cursor_ += 4U;
      value.type = JsonValue::Type::Null;
      return Result<JsonValue>::success(std::move(value));
    }
    return Result<JsonValue>::failure(
        json_error(ErrorCode::MalformedPayload, "invalid JSON literal"));
  }

  void skip_space() {
    while (cursor_ < input_.size()) {
      const char character = input_[cursor_];
      if (character != ' ' && character != '\n' && character != '\r' && character != '\t') {
        break;
      }
      ++cursor_;
    }
  }

  bool consume(const char expected) {
    if (cursor_ < input_.size() && input_[cursor_] == expected) {
      ++cursor_;
      return true;
    }
    return false;
  }

  std::string_view input_;
  const JsonLimits& limits_;
  std::size_t cursor_{0};
  std::size_t values_{0};
};

} // namespace

Result<std::int64_t> JsonNumber::as_int64() const {
  std::int64_t value = 0;
  const auto parsed = std::from_chars(lexical.data(), lexical.data() + lexical.size(), value);
  if (parsed.ec != std::errc{} || parsed.ptr != lexical.data() + lexical.size()) {
    return Result<std::int64_t>::failure(
        json_error(ErrorCode::MalformedPayload, "number is not an exact signed integer"));
  }
  return Result<std::int64_t>::success(value);
}

Result<std::uint64_t> JsonNumber::as_uint64() const {
  if (lexical.empty() || lexical.front() == '-') {
    return Result<std::uint64_t>::failure(
        json_error(ErrorCode::MalformedPayload, "number is not an unsigned integer"));
  }
  std::uint64_t value = 0;
  const auto parsed = std::from_chars(lexical.data(), lexical.data() + lexical.size(), value);
  if (parsed.ec != std::errc{} || parsed.ptr != lexical.data() + lexical.size()) {
    return Result<std::uint64_t>::failure(
        json_error(ErrorCode::MalformedPayload, "number is not an exact unsigned integer"));
  }
  return Result<std::uint64_t>::success(value);
}

Result<std::uint64_t> JsonNumber::as_scaled_uint64(const std::uint32_t decimal_places) const {
  if (decimal_places > 9U) {
    return Result<std::uint64_t>::failure(
        json_error(ErrorCode::InvalidArgument, "requested decimal scale is too large"));
  }
  return parse_unsigned_scaled(lexical, decimal_places);
}

const JsonValue* JsonValue::find(const std::string_view key) const {
  if (type != Type::Object) {
    return nullptr;
  }
  for (const auto& member : object) {
    if (member.first == key) {
      return &member.second;
    }
  }
  return nullptr;
}

Result<JsonValue> parse_bounded_json(const std::string_view input, const JsonLimits& limits) {
  return Parser(input, limits).parse();
}

} // namespace chainwatcher
