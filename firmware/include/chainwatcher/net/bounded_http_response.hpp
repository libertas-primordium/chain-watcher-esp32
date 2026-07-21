// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace chainwatcher::net {

inline constexpr std::size_t kMaximumHttpResponseLineStorage = 512U;
inline constexpr std::size_t kMaximumRetryAfterStorage = 40U;
inline constexpr std::size_t kMaximumHttpDateStorage = 40U;

struct HttpResponseHeadLimits {
  std::size_t maximum_head_bytes{2'048U};
  std::size_t maximum_line_bytes{384U};
  std::size_t maximum_header_count{32U};
  std::size_t maximum_body_bytes{std::size_t{128U} * 1024U};
};

enum class HttpResponseHeadStatus : std::uint8_t {
  Reading,
  Complete,
  InvalidLimits,
  Malformed,
  Truncated,
  HeadTooLarge,
  LineTooLong,
  TooManyHeaders,
  DuplicateCriticalHeader,
  UnsupportedTransferCoding,
  ConflictingBodyFraming,
  InvalidContentLength,
  BodyTooLarge,
  FieldTooLong,
};

struct BoundedHttpResponseHead {
  std::uint16_t status_code{0U};
  bool has_content_length{false};
  std::size_t content_length{0U};
  bool chunked_transfer{false};
  std::array<char, kMaximumRetryAfterStorage> retry_after{};
  std::array<char, kMaximumHttpDateStorage> date{};
};

class BoundedHttpResponseHeadParser {
public:
  explicit BoundedHttpResponseHeadParser(HttpResponseHeadLimits limits = {});

  [[nodiscard]] HttpResponseHeadStatus push(char byte);
  [[nodiscard]] HttpResponseHeadStatus finish();
  [[nodiscard]] HttpResponseHeadStatus status() const {
    return status_;
  }
  [[nodiscard]] const BoundedHttpResponseHead& head() const {
    return head_;
  }
  [[nodiscard]] std::size_t bytes_seen() const {
    return bytes_seen_;
  }

private:
  [[nodiscard]] HttpResponseHeadStatus fail(HttpResponseHeadStatus status);
  [[nodiscard]] HttpResponseHeadStatus process_line();

  HttpResponseHeadLimits limits_{};
  BoundedHttpResponseHead head_{};
  std::array<char, kMaximumHttpResponseLineStorage> line_{};
  std::size_t bytes_seen_{0U};
  std::size_t line_size_{0U};
  std::size_t header_count_{0U};
  bool status_line_seen_{false};
  bool pending_carriage_return_{false};
  bool content_length_seen_{false};
  bool transfer_encoding_seen_{false};
  bool retry_after_seen_{false};
  bool date_seen_{false};
  HttpResponseHeadStatus status_{HttpResponseHeadStatus::Reading};
};

} // namespace chainwatcher::net
