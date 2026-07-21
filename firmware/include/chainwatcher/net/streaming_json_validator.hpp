// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace chainwatcher::net {

enum class StreamingJsonStatus : std::uint8_t {
  Reading,
  Complete,
  Invalid,
  TooDeep,
  TooManyKeys,
  TokenTooLong,
};

// Validates one JSON object from the byte after its opening '{' through its
// matching '}'. Storage is fixed, property names may not use escapes, and
// duplicate property names are rejected independently in every object scope.
class StreamingJsonObjectValidator {
public:
  void reset();
  StreamingJsonStatus push(char byte);
  StreamingJsonStatus status() const {
    return status_;
  }

private:
  enum class Container : std::uint8_t { Object, Array };
  enum class Expect : std::uint8_t {
    ObjectKeyOrEnd,
    ObjectKey,
    ObjectColon,
    ObjectValue,
    ArrayValueOrEnd,
    ArrayValue,
    CommaOrEnd,
  };
  enum class Lex : std::uint8_t {
    Normal,
    KeyString,
    ValueString,
    ValueEscape,
    ValueUnicode,
    Literal,
    Number,
  };
  enum class NumberState : std::uint8_t {
    Minus,
    Zero,
    Integer,
    DecimalPoint,
    Fraction,
    ExponentMark,
    ExponentSign,
    ExponentDigits,
  };
  struct Frame {
    Container container{Container::Object};
    Expect expect{Expect::ObjectKeyOrEnd};
    std::array<std::uint64_t, 32> key_hashes{};
    std::size_t key_count{0U};
  };

  StreamingJsonStatus fail(StreamingJsonStatus status);
  StreamingJsonStatus push_normal(char byte);
  StreamingJsonStatus start_value(char byte);
  StreamingJsonStatus close_container(Container expected);
  StreamingJsonStatus complete_value();
  StreamingJsonStatus finish_key();
  StreamingJsonStatus push_number(char byte);
  bool push_frame(Container container, Expect expect);

  std::array<Frame, 8> frames_{};
  std::size_t depth_{0U};
  StreamingJsonStatus status_{StreamingJsonStatus::Invalid};
  Lex lex_{Lex::Normal};
  NumberState number_state_{NumberState::Zero};
  const char* literal_{nullptr};
  std::size_t literal_index_{0U};
  std::size_t unicode_remaining_{0U};
  std::size_t token_length_{0U};
  std::uint64_t key_hash_{1469598103934665603ULL};
};

} // namespace chainwatcher::net
