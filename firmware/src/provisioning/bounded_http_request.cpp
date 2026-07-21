// SPDX-License-Identifier: Apache-2.0
#include "chainwatcher/provisioning/bounded_http_request.hpp"

#include <cctype>
#include <cstring>
#include <limits>

namespace chainwatcher::provisioning {
namespace {

bool equal_case_insensitive(std::string_view left, std::string_view right) {
  if (left.size() != right.size())
    return false;
  for (std::size_t index = 0U; index < left.size(); ++index) {
    const auto lhs = static_cast<unsigned char>(left[index]);
    const auto rhs = static_cast<unsigned char>(right[index]);
    if (std::tolower(lhs) != std::tolower(rhs))
      return false;
  }
  return true;
}

std::string_view trim_ows(std::string_view value) {
  while (!value.empty() && (value.front() == ' ' || value.front() == '\t')) {
    value.remove_prefix(1U);
  }
  while (!value.empty() && (value.back() == ' ' || value.back() == '\t')) {
    value.remove_suffix(1U);
  }
  return value;
}

template <std::size_t Capacity>
bool copy_value(std::string_view value, std::array<char, Capacity>& destination) {
  if (value.empty() || value.size() >= destination.size())
    return false;
  for (const char byte : value) {
    const auto character = static_cast<unsigned char>(byte);
    if (character < 0x20U || character == 0x7fU)
      return false;
  }
  std::memcpy(destination.data(), value.data(), value.size());
  destination[value.size()] = '\0';
  return true;
}

bool parse_length(std::string_view value, std::size_t& output) {
  if (value.empty() || value.size() > 10U)
    return false;
  output = 0U;
  for (const char byte : value) {
    if (byte < '0' || byte > '9')
      return false;
    const std::size_t digit = static_cast<std::size_t>(byte - '0');
    if (output > (std::numeric_limits<std::size_t>::max() - digit) / 10U) {
      return false;
    }
    output = output * 10U + digit;
    if (output > kPortalBodyLimitBytes)
      return false;
  }
  return true;
}

template <std::size_t Capacity>
bool set_once(bool& present, std::string_view value, std::array<char, Capacity>& destination) {
  if (present || !copy_value(value, destination))
    return false;
  present = true;
  return true;
}

} // namespace

PortalHeaderError parse_portal_request_headers(std::string_view header_block,
                                               PortalRequestHeaders& output) {
  output = {};
  if (header_block.size() > kPortalHeaderLimitBytes) {
    return PortalHeaderError::HeaderTooLarge;
  }
  if (header_block.size() < 4U || header_block.substr(header_block.size() - 4U) != "\r\n\r\n" ||
      header_block.find('\0') != std::string_view::npos) {
    return PortalHeaderError::Malformed;
  }

  const std::size_t request_line_end = header_block.find("\r\n");
  if (request_line_end == std::string_view::npos) {
    return PortalHeaderError::Malformed;
  }
  const std::string_view request_line = header_block.substr(0U, request_line_end);
  const std::size_t first_space = request_line.find(' ');
  const std::size_t second_space = first_space == std::string_view::npos
                                       ? std::string_view::npos
                                       : request_line.find(' ', first_space + 1U);
  if (first_space == std::string_view::npos || second_space == std::string_view::npos ||
      request_line.find(' ', second_space + 1U) != std::string_view::npos) {
    return PortalHeaderError::Malformed;
  }
  const std::string_view method = request_line.substr(0U, first_space);
  const std::string_view uri =
      request_line.substr(first_space + 1U, second_space - first_space - 1U);
  const std::string_view version = request_line.substr(second_space + 1U);
  if (version != "HTTP/1.1")
    return PortalHeaderError::UnsupportedVersion;
  output.method = method == "GET"    ? PortalHttpMethod::Get
                  : method == "POST" ? PortalHttpMethod::Post
                                     : PortalHttpMethod::Unsupported;
  if (!copy_value(uri, output.uri) || uri.front() != '/' ||
      uri.find_first_of(" \t\r\n") != std::string_view::npos) {
    return PortalHeaderError::Malformed;
  }

  bool transfer_encoding = false;
  std::size_t cursor = request_line_end + 2U;
  std::size_t header_count = 0U;
  while (cursor + 2U < header_block.size()) {
    const std::size_t line_end = header_block.find("\r\n", cursor);
    if (line_end == std::string_view::npos) {
      return PortalHeaderError::Malformed;
    }
    if (line_end == cursor)
      break;
    if (++header_count > 32U)
      return PortalHeaderError::TooManyHeaders;
    const std::string_view line = header_block.substr(cursor, line_end - cursor);
    if (line.front() == ' ' || line.front() == '\t') {
      return PortalHeaderError::Malformed;
    }
    const std::size_t colon = line.find(':');
    if (colon == std::string_view::npos || colon == 0U) {
      return PortalHeaderError::Malformed;
    }
    const std::string_view name = line.substr(0U, colon);
    const std::string_view value = trim_ows(line.substr(colon + 1U));
    for (const char byte : name) {
      const auto character = static_cast<unsigned char>(byte);
      if (!(std::isalnum(character) != 0 || byte == '-')) {
        return PortalHeaderError::Malformed;
      }
    }
    if (equal_case_insensitive(name, "Host")) {
      if (!set_once(output.has_host, value, output.host)) {
        return PortalHeaderError::DuplicateHeader;
      }
    } else if (equal_case_insensitive(name, "Origin")) {
      if (!set_once(output.has_origin, value, output.origin)) {
        return PortalHeaderError::DuplicateHeader;
      }
    } else if (equal_case_insensitive(name, "Content-Type")) {
      if (!set_once(output.has_content_type, value, output.content_type)) {
        return PortalHeaderError::DuplicateHeader;
      }
    } else if (equal_case_insensitive(name, "X-CSRF-Token")) {
      if (!set_once(output.has_csrf_token, value, output.csrf_token)) {
        return PortalHeaderError::DuplicateHeader;
      }
    } else if (equal_case_insensitive(name, "Content-Length")) {
      if (output.has_content_length) {
        return PortalHeaderError::DuplicateHeader;
      }
      output.has_content_length = true;
      if (!parse_length(value, output.content_length)) {
        return PortalHeaderError::BodyTooLarge;
      }
    } else if (equal_case_insensitive(name, "Transfer-Encoding")) {
      if (transfer_encoding)
        return PortalHeaderError::DuplicateHeader;
      transfer_encoding = true;
    }
    cursor = line_end + 2U;
  }

  if (transfer_encoding) {
    return PortalHeaderError::TransferEncodingRejected;
  }
  if (!output.has_host)
    return PortalHeaderError::Malformed;
  if (output.method == PortalHttpMethod::Post && !output.has_content_length) {
    return PortalHeaderError::LengthRequired;
  }
  if (output.method != PortalHttpMethod::Post && output.content_length != 0U) {
    return PortalHeaderError::Malformed;
  }
  return PortalHeaderError::None;
}

PortalHostPolicy classify_portal_host(const PortalHttpMethod method, const std::string_view uri,
                                      const bool host_is_local) {
  if (host_is_local)
    return PortalHostPolicy::Accept;
  const bool api_path = uri.size() >= 4U && uri.substr(0U, 4U) == "/api";
  if (method == PortalHttpMethod::Get && !api_path) {
    return PortalHostPolicy::RedirectToFixedPortal;
  }
  return PortalHostPolicy::Reject;
}

} // namespace chainwatcher::provisioning
