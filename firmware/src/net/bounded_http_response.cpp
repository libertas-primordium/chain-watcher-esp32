// SPDX-License-Identifier: Apache-2.0
#include "chainwatcher/net/bounded_http_response.hpp"

#include <cctype>
#include <cstring>
#include <limits>

namespace chainwatcher::net {
namespace {

bool equal_header_name(const std::string_view lhs, const std::string_view rhs) {
  if (lhs.size() != rhs.size())
    return false;
  for (std::size_t index = 0U; index < lhs.size(); ++index) {
    if (std::tolower(static_cast<unsigned char>(lhs[index])) !=
        std::tolower(static_cast<unsigned char>(rhs[index]))) {
      return false;
    }
  }
  return true;
}

bool valid_header_name(std::string_view name) {
  if (name.empty())
    return false;
  for (const char byte : name) {
    const unsigned char value = static_cast<unsigned char>(byte);
    if (std::isalnum(value) == 0 && byte != '!' && byte != '#' && byte != '$' && byte != '%' &&
        byte != '&' && byte != '\'' && byte != '*' && byte != '+' && byte != '-' && byte != '.' &&
        byte != '^' && byte != '_' && byte != '`' && byte != '|' && byte != '~') {
      return false;
    }
  }
  return true;
}

std::string_view trim_optional_whitespace(std::string_view value) {
  while (!value.empty() && (value.front() == ' ' || value.front() == '\t')) {
    value.remove_prefix(1U);
  }
  while (!value.empty() && (value.back() == ' ' || value.back() == '\t')) {
    value.remove_suffix(1U);
  }
  return value;
}

bool copy_field(std::string_view value, char* output, std::size_t capacity) {
  if (value.size() >= capacity)
    return false;
  if (!value.empty())
    std::memcpy(output, value.data(), value.size());
  output[value.size()] = '\0';
  return true;
}

bool equal_token_case_insensitive(const std::string_view lhs, const std::string_view rhs) {
  return equal_header_name(trim_optional_whitespace(lhs), trim_optional_whitespace(rhs));
}

} // namespace

BoundedHttpResponseHeadParser::BoundedHttpResponseHeadParser(const HttpResponseHeadLimits limits)
    : limits_(limits) {
  if (limits_.maximum_head_bytes < 4U || limits_.maximum_line_bytes == 0U ||
      limits_.maximum_line_bytes >= line_.size() || limits_.maximum_header_count == 0U ||
      limits_.maximum_body_bytes == 0U) {
    status_ = HttpResponseHeadStatus::InvalidLimits;
  }
}

HttpResponseHeadStatus BoundedHttpResponseHeadParser::fail(const HttpResponseHeadStatus status) {
  status_ = status;
  return status_;
}

HttpResponseHeadStatus BoundedHttpResponseHeadParser::process_line() {
  line_[line_size_] = '\0';
  const std::string_view line(line_.data(), line_size_);
  if (!status_line_seen_) {
    status_line_seen_ = true;
    if (line.size() < 12U ||
        (line.substr(0U, 9U) != "HTTP/1.0 " && line.substr(0U, 9U) != "HTTP/1.1 ") ||
        line[9U] < '1' || line[9U] > '5' || line[10U] < '0' || line[10U] > '9' || line[11U] < '0' ||
        line[11U] > '9' || (line.size() > 12U && line[12U] != ' ')) {
      return fail(HttpResponseHeadStatus::Malformed);
    }
    head_.status_code =
        static_cast<std::uint16_t>(static_cast<unsigned int>(line[9U] - '0') * 100U +
                                   static_cast<unsigned int>(line[10U] - '0') * 10U +
                                   static_cast<unsigned int>(line[11U] - '0'));
    return status_;
  }

  if (line.empty()) {
    status_ = HttpResponseHeadStatus::Complete;
    return status_;
  }
  if (line.front() == ' ' || line.front() == '\t') {
    return fail(HttpResponseHeadStatus::Malformed);
  }
  ++header_count_;
  if (header_count_ > limits_.maximum_header_count) {
    return fail(HttpResponseHeadStatus::TooManyHeaders);
  }
  const std::size_t colon = line.find(':');
  if (colon == std::string_view::npos || !valid_header_name(line.substr(0U, colon))) {
    return fail(HttpResponseHeadStatus::Malformed);
  }
  const std::string_view name = line.substr(0U, colon);
  const std::string_view value = trim_optional_whitespace(line.substr(colon + 1U));

  if (equal_header_name(name, "Transfer-Encoding")) {
    if (transfer_encoding_seen_) {
      return fail(HttpResponseHeadStatus::DuplicateCriticalHeader);
    }
    transfer_encoding_seen_ = true;
    if (content_length_seen_) {
      return fail(HttpResponseHeadStatus::ConflictingBodyFraming);
    }
    if (!equal_token_case_insensitive(value, "chunked")) {
      return fail(HttpResponseHeadStatus::UnsupportedTransferCoding);
    }
    head_.chunked_transfer = true;
    return status_;
  }
  if (equal_header_name(name, "Content-Length")) {
    if (content_length_seen_) {
      return fail(HttpResponseHeadStatus::DuplicateCriticalHeader);
    }
    content_length_seen_ = true;
    if (transfer_encoding_seen_) {
      return fail(HttpResponseHeadStatus::ConflictingBodyFraming);
    }
    if (value.empty()) {
      return fail(HttpResponseHeadStatus::InvalidContentLength);
    }
    std::size_t parsed = 0U;
    for (const char byte : value) {
      if (byte < '0' || byte > '9') {
        return fail(HttpResponseHeadStatus::InvalidContentLength);
      }
      const std::size_t digit = static_cast<std::size_t>(byte - '0');
      if (parsed > (std::numeric_limits<std::size_t>::max() - digit) / 10U) {
        return fail(HttpResponseHeadStatus::InvalidContentLength);
      }
      parsed = parsed * 10U + digit;
      if (parsed > limits_.maximum_body_bytes) {
        return fail(HttpResponseHeadStatus::BodyTooLarge);
      }
    }
    head_.has_content_length = true;
    head_.content_length = parsed;
    return status_;
  }
  if (equal_header_name(name, "Retry-After")) {
    if (retry_after_seen_) {
      return fail(HttpResponseHeadStatus::DuplicateCriticalHeader);
    }
    retry_after_seen_ = true;
    if (!copy_field(value, head_.retry_after.data(), head_.retry_after.size())) {
      return fail(HttpResponseHeadStatus::FieldTooLong);
    }
    return status_;
  }
  if (equal_header_name(name, "Date")) {
    if (date_seen_) {
      return fail(HttpResponseHeadStatus::DuplicateCriticalHeader);
    }
    date_seen_ = true;
    if (!copy_field(value, head_.date.data(), head_.date.size())) {
      return fail(HttpResponseHeadStatus::FieldTooLong);
    }
  }
  return status_;
}

HttpResponseHeadStatus BoundedHttpResponseHeadParser::push(const char byte) {
  if (status_ != HttpResponseHeadStatus::Reading)
    return status_;
  ++bytes_seen_;
  if (bytes_seen_ > limits_.maximum_head_bytes) {
    return fail(HttpResponseHeadStatus::HeadTooLarge);
  }
  if (pending_carriage_return_) {
    if (byte != '\n')
      return fail(HttpResponseHeadStatus::Malformed);
    pending_carriage_return_ = false;
    const HttpResponseHeadStatus processed = process_line();
    line_size_ = 0U;
    return processed;
  }
  if (byte == '\r') {
    pending_carriage_return_ = true;
    return status_;
  }
  if (byte == '\n')
    return fail(HttpResponseHeadStatus::Malformed);
  const unsigned char value = static_cast<unsigned char>(byte);
  if ((value < 0x20U && byte != '\t') || value == 0x7fU) {
    return fail(HttpResponseHeadStatus::Malformed);
  }
  if (line_size_ >= limits_.maximum_line_bytes || line_size_ + 1U >= line_.size()) {
    return fail(HttpResponseHeadStatus::LineTooLong);
  }
  line_[line_size_++] = byte;
  return status_;
}

HttpResponseHeadStatus BoundedHttpResponseHeadParser::finish() {
  if (status_ != HttpResponseHeadStatus::Reading)
    return status_;
  return fail(HttpResponseHeadStatus::Truncated);
}

} // namespace chainwatcher::net
