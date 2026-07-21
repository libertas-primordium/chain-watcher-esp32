// SPDX-License-Identifier: Apache-2.0
#include "chainwatcher/net/bounded_http_endpoint.hpp"

#include <cctype>
#include <cstring>

namespace chainwatcher::net {
namespace {

bool equal_case_insensitive(const std::string_view lhs, const std::string_view rhs) {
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

bool copy_bounded(std::string_view value, char* output, std::size_t capacity) {
  if (value.empty() || value.size() >= capacity)
    return false;
  std::memcpy(output, value.data(), value.size());
  output[value.size()] = '\0';
  return true;
}

bool valid_dns_or_ipv4_host(std::string_view host) {
  if (host.empty())
    return false;
  for (const char byte : host) {
    const unsigned char value = static_cast<unsigned char>(byte);
    if (std::isalnum(value) == 0 && byte != '.' && byte != '-')
      return false;
  }
  return true;
}

bool valid_bracketed_ipv6_host(std::string_view host) {
  if (host.empty() || host.find(':') == std::string_view::npos)
    return false;
  for (const char byte : host) {
    const unsigned char value = static_cast<unsigned char>(byte);
    if (std::isxdigit(value) == 0 && byte != ':' && byte != '.')
      return false;
  }
  return true;
}

bool parse_port(std::string_view value, std::uint16_t& output) {
  if (value.empty())
    return false;
  std::uint32_t parsed = 0U;
  for (const char byte : value) {
    if (byte < '0' || byte > '9')
      return false;
    parsed = parsed * 10U + static_cast<std::uint32_t>(byte - '0');
    if (parsed > 65'535U)
      return false;
  }
  if (parsed == 0U)
    return false;
  output = static_cast<std::uint16_t>(parsed);
  return true;
}

} // namespace

HttpEndpointParseStatus parse_bounded_http_endpoint(const std::string_view url,
                                                    BoundedHttpEndpoint& output) {
  output = {};
  if (url.empty() || url.size() >= kHttpEndpointTargetCapacity * 2U) {
    return HttpEndpointParseStatus::TooLong;
  }
  for (const char byte : url) {
    const unsigned char value = static_cast<unsigned char>(byte);
    if (value <= 0x20U || value >= 0x7fU || byte == '\\') {
      return HttpEndpointParseStatus::UnsafeCharacter;
    }
  }

  const std::size_t scheme_end = url.find("://");
  if (scheme_end == std::string_view::npos) {
    return HttpEndpointParseStatus::UnsupportedScheme;
  }
  const std::string_view scheme = url.substr(0U, scheme_end);
  if (equal_case_insensitive(scheme, "https")) {
    output.secure = true;
    output.port = 443U;
  } else if (equal_case_insensitive(scheme, "http")) {
    output.secure = false;
    output.port = 80U;
  } else {
    return HttpEndpointParseStatus::UnsupportedScheme;
  }

  const std::size_t authority_begin = scheme_end + 3U;
  const std::size_t path_begin = url.find('/', authority_begin);
  const std::string_view authority = url.substr(
      authority_begin, path_begin == std::string_view::npos ? url.size() - authority_begin
                                                            : path_begin - authority_begin);
  if (authority.empty())
    return HttpEndpointParseStatus::InvalidAuthority;
  if (authority.find('@') != std::string_view::npos) {
    return HttpEndpointParseStatus::CredentialsForbidden;
  }
  if (!copy_bounded(authority, output.authority.data(), output.authority.size())) {
    return HttpEndpointParseStatus::TooLong;
  }

  const std::string_view target =
      path_begin == std::string_view::npos ? std::string_view{"/"} : url.substr(path_begin);
  if (target.empty() || target.front() != '/' || target.find('?') != std::string_view::npos ||
      target.find('#') != std::string_view::npos ||
      !copy_bounded(target, output.target.data(), output.target.size())) {
    return HttpEndpointParseStatus::InvalidTarget;
  }

  std::string_view host;
  std::string_view port_text;
  bool explicit_port = false;
  if (authority.front() == '[') {
    const std::size_t closing = authority.find(']');
    if (closing == std::string_view::npos || closing == 1U) {
      return HttpEndpointParseStatus::InvalidHost;
    }
    host = authority.substr(1U, closing - 1U);
    output.bracketed_ipv6 = true;
    if (!valid_bracketed_ipv6_host(host)) {
      return HttpEndpointParseStatus::InvalidHost;
    }
    if (closing + 1U < authority.size()) {
      if (authority[closing + 1U] != ':') {
        return HttpEndpointParseStatus::InvalidAuthority;
      }
      explicit_port = true;
      port_text = authority.substr(closing + 2U);
    }
  } else {
    const std::size_t colon = authority.find(':');
    if (colon == std::string_view::npos) {
      host = authority;
    } else {
      if (authority.find(':', colon + 1U) != std::string_view::npos) {
        return HttpEndpointParseStatus::InvalidHost;
      }
      host = authority.substr(0U, colon);
      explicit_port = true;
      port_text = authority.substr(colon + 1U);
    }
    if (!valid_dns_or_ipv4_host(host)) {
      return HttpEndpointParseStatus::InvalidHost;
    }
  }
  if (explicit_port && !parse_port(port_text, output.port)) {
    return HttpEndpointParseStatus::InvalidPort;
  }
  if (!copy_bounded(host, output.host.data(), output.host.size())) {
    return HttpEndpointParseStatus::TooLong;
  }
  return HttpEndpointParseStatus::Ok;
}

bool is_trusted_lan_ipv4(const std::uint8_t first, const std::uint8_t second,
                         const std::uint8_t third, const std::uint8_t fourth) {
  static_cast<void>(third);
  static_cast<void>(fourth);
  return first == 10U || first == 127U || (first == 172U && second >= 16U && second <= 31U) ||
         (first == 192U && second == 168U) || (first == 169U && second == 254U);
}

} // namespace chainwatcher::net
