// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "chainwatcher/net/streaming_json_validator.hpp"

namespace chainwatcher::net {

enum class ArrayFrameStatus : std::uint8_t {
  Reading,
  Complete,
  Empty,
  Invalid,
  TooLarge,
  TooDeep,
  Truncated,
};

class FirstObjectArrayFramer {
public:
  FirstObjectArrayFramer(char* first_object, std::size_t first_object_capacity,
                         std::size_t maximum_total_bytes);

  ArrayFrameStatus push(char byte);
  ArrayFrameStatus finish();

  std::size_t bytes_seen() const {
    return bytes_seen_;
  }
  std::size_t first_object_size() const {
    return first_object_size_;
  }

private:
  enum class State : std::uint8_t {
    Leading,
    BeforeFirst,
    InFirst,
    AfterElement,
    BeforeNext,
    InSkipped,
    AfterArray,
    Failed,
  };

  ArrayFrameStatus fail(ArrayFrameStatus status);
  ArrayFrameStatus start_object(bool capture);
  ArrayFrameStatus push_object_byte(char byte, bool capture);

  char* first_object_;
  std::size_t first_object_capacity_;
  std::size_t maximum_total_bytes_;
  std::size_t bytes_seen_{0U};
  std::size_t first_object_size_{0U};
  StreamingJsonObjectValidator object_validator_{};
  State state_{State::Leading};
  ArrayFrameStatus status_{ArrayFrameStatus::Reading};
  bool empty_{false};
};

// Duplicate keys are rejected in every object scope. Escaped property names
// are rejected instead of attempting ambiguous normalization.
bool json_object_keys_are_unique(std::string_view object, std::size_t maximum_depth = 8U,
                                 std::size_t maximum_keys_per_object = 32U);

} // namespace chainwatcher::net
