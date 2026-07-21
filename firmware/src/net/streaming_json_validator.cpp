// SPDX-License-Identifier: Apache-2.0
#include "chainwatcher/net/streaming_json_validator.hpp"

#include <cstdint>
#include <cstring>

namespace chainwatcher::net {
namespace {

bool whitespace(char byte) {
  return byte == ' ' || byte == '\t' || byte == '\r' || byte == '\n';
}

bool hex_digit(char byte) {
  return (byte >= '0' && byte <= '9') || (byte >= 'a' && byte <= 'f') ||
         (byte >= 'A' && byte <= 'F');
}

} // namespace

void StreamingJsonObjectValidator::reset() {
  frames_ = {};
  depth_ = 1U;
  frames_[0].container = Container::Object;
  frames_[0].expect = Expect::ObjectKeyOrEnd;
  status_ = StreamingJsonStatus::Reading;
  lex_ = Lex::Normal;
  literal_ = nullptr;
  literal_index_ = 0U;
  unicode_remaining_ = 0U;
  token_length_ = 0U;
  key_hash_ = 1469598103934665603ULL;
}

StreamingJsonStatus StreamingJsonObjectValidator::fail(StreamingJsonStatus status) {
  status_ = status;
  return status_;
}

bool StreamingJsonObjectValidator::push_frame(Container container, Expect expect) {
  if (depth_ >= frames_.size())
    return false;
  frames_[depth_] = {};
  frames_[depth_].container = container;
  frames_[depth_].expect = expect;
  ++depth_;
  return true;
}

StreamingJsonStatus StreamingJsonObjectValidator::complete_value() {
  if (depth_ == 0U)
    return fail(StreamingJsonStatus::Invalid);
  Frame& frame = frames_[depth_ - 1U];
  if (frame.expect != Expect::ObjectValue && frame.expect != Expect::ArrayValue &&
      frame.expect != Expect::ArrayValueOrEnd) {
    return fail(StreamingJsonStatus::Invalid);
  }
  frame.expect = Expect::CommaOrEnd;
  return status_;
}

StreamingJsonStatus StreamingJsonObjectValidator::close_container(Container expected) {
  if (depth_ == 0U || frames_[depth_ - 1U].container != expected) {
    return fail(StreamingJsonStatus::Invalid);
  }
  --depth_;
  if (depth_ == 0U) {
    status_ = StreamingJsonStatus::Complete;
    return status_;
  }
  return complete_value();
}

StreamingJsonStatus StreamingJsonObjectValidator::finish_key() {
  if (depth_ == 0U)
    return fail(StreamingJsonStatus::Invalid);
  Frame& frame = frames_[depth_ - 1U];
  if (frame.container != Container::Object ||
      (frame.expect != Expect::ObjectKeyOrEnd && frame.expect != Expect::ObjectKey)) {
    return fail(StreamingJsonStatus::Invalid);
  }
  if (frame.key_count >= frame.key_hashes.size()) {
    return fail(StreamingJsonStatus::TooManyKeys);
  }
  for (std::size_t index = 0U; index < frame.key_count; ++index) {
    if (frame.key_hashes[index] == key_hash_) {
      return fail(StreamingJsonStatus::Invalid);
    }
  }
  frame.key_hashes[frame.key_count++] = key_hash_;
  frame.expect = Expect::ObjectColon;
  return status_;
}

StreamingJsonStatus StreamingJsonObjectValidator::start_value(char byte) {
  if (byte == '{') {
    return push_frame(Container::Object, Expect::ObjectKeyOrEnd)
               ? status_
               : fail(StreamingJsonStatus::TooDeep);
  }
  if (byte == '[') {
    return push_frame(Container::Array, Expect::ArrayValueOrEnd)
               ? status_
               : fail(StreamingJsonStatus::TooDeep);
  }
  if (byte == '"') {
    lex_ = Lex::ValueString;
    token_length_ = 0U;
    return status_;
  }
  if (byte == 't' || byte == 'f' || byte == 'n') {
    literal_ = byte == 't' ? "true" : byte == 'f' ? "false" : "null";
    literal_index_ = 1U;
    lex_ = Lex::Literal;
    return status_;
  }
  if (byte == '-') {
    number_state_ = NumberState::Minus;
  } else if (byte == '0') {
    number_state_ = NumberState::Zero;
  } else if (byte >= '1' && byte <= '9') {
    number_state_ = NumberState::Integer;
  } else {
    return fail(StreamingJsonStatus::Invalid);
  }
  lex_ = Lex::Number;
  token_length_ = 1U;
  return status_;
}

StreamingJsonStatus StreamingJsonObjectValidator::push_normal(char byte) {
  if (whitespace(byte))
    return status_;
  if (depth_ == 0U)
    return fail(StreamingJsonStatus::Invalid);
  Frame& frame = frames_[depth_ - 1U];
  switch (frame.expect) {
  case Expect::ObjectKeyOrEnd:
    if (byte == '}')
      return close_container(Container::Object);
    if (byte != '"')
      return fail(StreamingJsonStatus::Invalid);
    key_hash_ = 1469598103934665603ULL;
    token_length_ = 0U;
    lex_ = Lex::KeyString;
    return status_;
  case Expect::ObjectKey:
    if (byte != '"')
      return fail(StreamingJsonStatus::Invalid);
    key_hash_ = 1469598103934665603ULL;
    token_length_ = 0U;
    lex_ = Lex::KeyString;
    return status_;
  case Expect::ObjectColon:
    if (byte != ':')
      return fail(StreamingJsonStatus::Invalid);
    frame.expect = Expect::ObjectValue;
    return status_;
  case Expect::ObjectValue:
  case Expect::ArrayValue:
    return start_value(byte);
  case Expect::ArrayValueOrEnd:
    if (byte == ']')
      return close_container(Container::Array);
    return start_value(byte);
  case Expect::CommaOrEnd:
    if (frame.container == Container::Object) {
      if (byte == '}')
        return close_container(Container::Object);
      if (byte == ',') {
        frame.expect = Expect::ObjectKey;
        return status_;
      }
    } else {
      if (byte == ']')
        return close_container(Container::Array);
      if (byte == ',') {
        frame.expect = Expect::ArrayValue;
        return status_;
      }
    }
    return fail(StreamingJsonStatus::Invalid);
  }
  return fail(StreamingJsonStatus::Invalid);
}

StreamingJsonStatus StreamingJsonObjectValidator::push_number(char byte) {
  if (++token_length_ > 32U) {
    return fail(StreamingJsonStatus::TokenTooLong);
  }
  switch (number_state_) {
  case NumberState::Minus:
    if (byte == '0') {
      number_state_ = NumberState::Zero;
      return status_;
    }
    if (byte >= '1' && byte <= '9') {
      number_state_ = NumberState::Integer;
      return status_;
    }
    break;
  case NumberState::Zero:
    if (byte == '.') {
      number_state_ = NumberState::DecimalPoint;
      return status_;
    }
    if (byte == 'e' || byte == 'E') {
      number_state_ = NumberState::ExponentMark;
      return status_;
    }
    break;
  case NumberState::Integer:
    if (byte >= '0' && byte <= '9')
      return status_;
    if (byte == '.') {
      number_state_ = NumberState::DecimalPoint;
      return status_;
    }
    if (byte == 'e' || byte == 'E') {
      number_state_ = NumberState::ExponentMark;
      return status_;
    }
    break;
  case NumberState::DecimalPoint:
    if (byte >= '0' && byte <= '9') {
      number_state_ = NumberState::Fraction;
      return status_;
    }
    break;
  case NumberState::Fraction:
    if (byte >= '0' && byte <= '9')
      return status_;
    if (byte == 'e' || byte == 'E') {
      number_state_ = NumberState::ExponentMark;
      return status_;
    }
    break;
  case NumberState::ExponentMark:
    if (byte == '+' || byte == '-') {
      number_state_ = NumberState::ExponentSign;
      return status_;
    }
    if (byte >= '0' && byte <= '9') {
      number_state_ = NumberState::ExponentDigits;
      return status_;
    }
    break;
  case NumberState::ExponentSign:
    if (byte >= '0' && byte <= '9') {
      number_state_ = NumberState::ExponentDigits;
      return status_;
    }
    break;
  case NumberState::ExponentDigits:
    if (byte >= '0' && byte <= '9')
      return status_;
    break;
  }

  const bool complete =
      number_state_ == NumberState::Zero || number_state_ == NumberState::Integer ||
      number_state_ == NumberState::Fraction || number_state_ == NumberState::ExponentDigits;
  if (!complete)
    return fail(StreamingJsonStatus::Invalid);
  --token_length_;
  lex_ = Lex::Normal;
  if (complete_value() != StreamingJsonStatus::Reading)
    return status_;
  return push_normal(byte);
}

StreamingJsonStatus StreamingJsonObjectValidator::push(char byte) {
  if (status_ != StreamingJsonStatus::Reading)
    return status_;
  switch (lex_) {
  case Lex::Normal:
    return push_normal(byte);
  case Lex::KeyString:
    if (static_cast<unsigned char>(byte) < 0x20U || byte == '\\') {
      return fail(StreamingJsonStatus::Invalid);
    }
    if (byte == '"') {
      lex_ = Lex::Normal;
      return finish_key();
    }
    if (++token_length_ > 128U) {
      return fail(StreamingJsonStatus::TokenTooLong);
    }
    key_hash_ ^= static_cast<std::uint8_t>(byte);
    key_hash_ *= 1099511628211ULL;
    return status_;
  case Lex::ValueString:
    if (static_cast<unsigned char>(byte) < 0x20U) {
      return fail(StreamingJsonStatus::Invalid);
    }
    if (byte == '"') {
      lex_ = Lex::Normal;
      return complete_value();
    }
    if (byte == '\\') {
      lex_ = Lex::ValueEscape;
    }
    if (++token_length_ > 8192U) {
      return fail(StreamingJsonStatus::TokenTooLong);
    }
    return status_;
  case Lex::ValueEscape:
    if (byte == 'u') {
      unicode_remaining_ = 4U;
      lex_ = Lex::ValueUnicode;
    } else if (byte == '"' || byte == '\\' || byte == '/' || byte == 'b' || byte == 'f' ||
               byte == 'n' || byte == 'r' || byte == 't') {
      lex_ = Lex::ValueString;
    } else {
      return fail(StreamingJsonStatus::Invalid);
    }
    return status_;
  case Lex::ValueUnicode:
    if (!hex_digit(byte))
      return fail(StreamingJsonStatus::Invalid);
    if (--unicode_remaining_ == 0U)
      lex_ = Lex::ValueString;
    return status_;
  case Lex::Literal:
    if (literal_ == nullptr || byte != literal_[literal_index_]) {
      return fail(StreamingJsonStatus::Invalid);
    }
    ++literal_index_;
    if (literal_[literal_index_] == '\0') {
      lex_ = Lex::Normal;
      return complete_value();
    }
    return status_;
  case Lex::Number:
    return push_number(byte);
  }
  return fail(StreamingJsonStatus::Invalid);
}

} // namespace chainwatcher::net
