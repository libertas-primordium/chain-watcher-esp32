// SPDX-License-Identifier: Apache-2.0
#include "chainwatcher/net/array_object_framer.hpp"

#include <array>
#include <cstdint>

namespace chainwatcher::net {
namespace {

bool whitespace(char byte) {
  return byte == ' ' || byte == '\t' || byte == '\r' || byte == '\n';
}

std::uint64_t hash_key(std::string_view key) {
  std::uint64_t hash = 1469598103934665603ULL;
  for (const char byte : key) {
    hash ^= static_cast<std::uint8_t>(byte);
    hash *= 1099511628211ULL;
  }
  return hash;
}

} // namespace

FirstObjectArrayFramer::FirstObjectArrayFramer(char* first_object,
                                               std::size_t first_object_capacity,
                                               std::size_t maximum_total_bytes)
    : first_object_(first_object), first_object_capacity_(first_object_capacity),
      maximum_total_bytes_(maximum_total_bytes) {
  if (first_object_ == nullptr || first_object_capacity_ < 3U || maximum_total_bytes_ < 2U) {
    status_ = ArrayFrameStatus::Invalid;
    state_ = State::Failed;
  } else {
    first_object_[0] = '\0';
  }
}

ArrayFrameStatus FirstObjectArrayFramer::fail(ArrayFrameStatus status) {
  status_ = status;
  state_ = State::Failed;
  return status_;
}

ArrayFrameStatus FirstObjectArrayFramer::start_object(bool capture) {
  object_validator_.reset();
  if (capture) {
    first_object_size_ = 0U;
    first_object_[first_object_size_++] = '{';
    state_ = State::InFirst;
  } else {
    state_ = State::InSkipped;
  }
  return status_;
}

ArrayFrameStatus FirstObjectArrayFramer::push_object_byte(char byte, bool capture) {
  if (capture) {
    if (first_object_size_ + 1U >= first_object_capacity_) {
      return fail(ArrayFrameStatus::TooLarge);
    }
    first_object_[first_object_size_++] = byte;
  }

  const StreamingJsonStatus validated = object_validator_.push(byte);
  if (validated == StreamingJsonStatus::Complete) {
    if (capture)
      first_object_[first_object_size_] = '\0';
    state_ = State::AfterElement;
  } else if (validated == StreamingJsonStatus::TooDeep) {
    return fail(ArrayFrameStatus::TooDeep);
  } else if (validated != StreamingJsonStatus::Reading) {
    return fail(ArrayFrameStatus::Invalid);
  }
  return status_;
}

ArrayFrameStatus FirstObjectArrayFramer::push(char byte) {
  if (status_ != ArrayFrameStatus::Reading)
    return status_;
  ++bytes_seen_;
  if (bytes_seen_ > maximum_total_bytes_) {
    return fail(ArrayFrameStatus::TooLarge);
  }

  switch (state_) {
  case State::Leading:
    if (whitespace(byte))
      return status_;
    if (byte != '[')
      return fail(ArrayFrameStatus::Invalid);
    state_ = State::BeforeFirst;
    return status_;
  case State::BeforeFirst:
    if (whitespace(byte))
      return status_;
    if (byte == ']') {
      empty_ = true;
      state_ = State::AfterArray;
      return status_;
    }
    if (byte != '{')
      return fail(ArrayFrameStatus::Invalid);
    return start_object(true);
  case State::InFirst:
    return push_object_byte(byte, true);
  case State::AfterElement:
    if (whitespace(byte))
      return status_;
    if (byte == ',') {
      state_ = State::BeforeNext;
      return status_;
    }
    if (byte == ']') {
      state_ = State::AfterArray;
      return status_;
    }
    return fail(ArrayFrameStatus::Invalid);
  case State::BeforeNext:
    if (whitespace(byte))
      return status_;
    if (byte != '{')
      return fail(ArrayFrameStatus::Invalid);
    return start_object(false);
  case State::InSkipped:
    return push_object_byte(byte, false);
  case State::AfterArray:
    if (whitespace(byte))
      return status_;
    return fail(ArrayFrameStatus::Invalid);
  case State::Failed:
    return status_;
  }
  return fail(ArrayFrameStatus::Invalid);
}

ArrayFrameStatus FirstObjectArrayFramer::finish() {
  if (status_ != ArrayFrameStatus::Reading)
    return status_;
  if (state_ != State::AfterArray) {
    return fail(ArrayFrameStatus::Truncated);
  }
  status_ = empty_ ? ArrayFrameStatus::Empty : ArrayFrameStatus::Complete;
  return status_;
}

bool json_object_keys_are_unique(std::string_view object, std::size_t maximum_depth,
                                 std::size_t maximum_keys_per_object) {
  struct Scope {
    char close{'\0'};
    std::array<std::uint64_t, 32> key_hashes{};
    std::size_t key_count{0U};
  };
  if (maximum_depth == 0U || maximum_depth > 8U || maximum_keys_per_object == 0U ||
      maximum_keys_per_object > Scope{}.key_hashes.size()) {
    return false;
  }
  std::array<Scope, 8> scopes{};
  std::size_t depth = 0U;

  for (std::size_t index = 0U; index < object.size();) {
    const char byte = object[index];
    if (byte == '{' || byte == '[') {
      if (depth >= maximum_depth)
        return false;
      scopes[depth] = {};
      scopes[depth].close = byte == '{' ? '}' : ']';
      ++depth;
      ++index;
      continue;
    }
    if (byte == '}' || byte == ']') {
      if (depth == 0U || scopes[depth - 1U].close != byte)
        return false;
      --depth;
      ++index;
      continue;
    }
    if (byte != '"') {
      ++index;
      continue;
    }

    const std::size_t content_begin = ++index;
    bool escaped = false;
    bool saw_escape = false;
    while (index < object.size()) {
      const char string_byte = object[index];
      if (static_cast<unsigned char>(string_byte) < 0x20U)
        return false;
      if (escaped) {
        escaped = false;
      } else if (string_byte == '\\') {
        escaped = true;
        saw_escape = true;
      } else if (string_byte == '"') {
        break;
      }
      ++index;
    }
    if (index >= object.size() || escaped)
      return false;
    const std::size_t content_end = index;
    ++index;
    std::size_t lookahead = index;
    while (lookahead < object.size() && whitespace(object[lookahead])) {
      ++lookahead;
    }
    if (lookahead < object.size() && object[lookahead] == ':') {
      if (depth == 0U || scopes[depth - 1U].close != '}' || saw_escape) {
        return false;
      }
      Scope& object_scope = scopes[depth - 1U];
      if (object_scope.key_count >= maximum_keys_per_object)
        return false;
      const std::uint64_t key = hash_key(object.substr(content_begin, content_end - content_begin));
      for (std::size_t existing = 0U; existing < object_scope.key_count; ++existing) {
        if (object_scope.key_hashes[existing] == key)
          return false;
      }
      object_scope.key_hashes[object_scope.key_count++] = key;
    }
  }
  return depth == 0U;
}

} // namespace chainwatcher::net
