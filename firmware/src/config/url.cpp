// SPDX-License-Identifier: Apache-2.0
#include "chainwatcher/config/url.hpp"

#include <cctype>
#include <charconv>

namespace chainwatcher {
namespace {

[[nodiscard]] Error url_error(std::string message) {
  return Error::make(ErrorCode::InvalidConfiguration, "url", std::move(message));
}

[[nodiscard]] bool valid_scheme(const std::string_view scheme) {
  if (scheme.empty() || !std::isalpha(static_cast<unsigned char>(scheme.front()))) {
    return false;
  }
  for (const char character : scheme) {
    if (!std::isalnum(static_cast<unsigned char>(character)) && character != '+' &&
        character != '-' && character != '.') {
      return false;
    }
  }
  return true;
}

[[nodiscard]] bool valid_ipv6_literal(const std::string_view host) {
  const auto contraction = host.find("::");
  if (host.empty() || host.find(':') == std::string_view::npos ||
      host.find(":::") != std::string_view::npos ||
      (contraction != std::string_view::npos &&
       host.find("::", contraction + 2U) != std::string_view::npos)) {
    return false;
  }
  std::size_t components = 0;
  std::size_t start = 0;
  while (start <= host.size()) {
    const auto end = host.find(':', start);
    const auto part =
        host.substr(start, end == std::string_view::npos ? host.size() - start : end - start);
    if (!part.empty()) {
      if (part.find('.') != std::string_view::npos) {
        if (end != std::string_view::npos || !is_valid_ipv4(part)) {
          return false;
        }
        components += 2U;
      } else {
        if (part.size() > 4U) {
          return false;
        }
        for (const char character : part) {
          if (!std::isxdigit(static_cast<unsigned char>(character))) {
            return false;
          }
        }
        ++components;
      }
    }
    if (end == std::string_view::npos) {
      break;
    }
    start = end + 1U;
  }
  return contraction == std::string_view::npos ? components == 8U : components < 8U;
}

} // namespace

bool is_valid_ipv4(const std::string_view host) {
  std::size_t start = 0;
  std::size_t components = 0;
  while (start <= host.size()) {
    const auto end = host.find('.', start);
    const auto component =
        host.substr(start, end == std::string_view::npos ? host.size() - start : end - start);
    if (component.empty() || component.size() > 3U ||
        (component.size() > 1U && component.front() == '0')) {
      return false;
    }
    unsigned value = 0;
    const auto parsed =
        std::from_chars(component.data(), component.data() + component.size(), value);
    if (parsed.ec != std::errc{} || parsed.ptr != component.data() + component.size() ||
        value > 255U) {
      return false;
    }
    ++components;
    if (end == std::string_view::npos) {
      break;
    }
    start = end + 1U;
  }
  return components == 4U;
}

bool is_valid_dns_name(const std::string_view host) {
  if (host.empty() || host.size() > 253U || host.front() == '.' || host.back() == '.') {
    return false;
  }
  std::size_t label_size = 0;
  char previous = '\0';
  for (const char character : host) {
    if (character == '.') {
      if (label_size == 0U || previous == '-') {
        return false;
      }
      label_size = 0;
      previous = character;
      continue;
    }
    if (!std::isalnum(static_cast<unsigned char>(character)) && character != '-') {
      return false;
    }
    if (label_size == 0U && character == '-') {
      return false;
    }
    if (++label_size > 63U) {
      return false;
    }
    previous = character;
  }
  return label_size > 0U && previous != '-';
}

Result<ParsedUrl> parse_endpoint_url(const std::string_view input,
                                     const std::string_view allowed_scheme_a,
                                     const std::string_view allowed_scheme_b) {
  if (input.empty() || input.size() > 384U) {
    return Result<ParsedUrl>::failure(url_error("endpoint URL length is invalid"));
  }
  for (const char character : input) {
    if (static_cast<unsigned char>(character) <= 0x20U ||
        static_cast<unsigned char>(character) >= 0x7fU) {
      return Result<ParsedUrl>::failure(url_error("endpoint URL contains unsafe characters"));
    }
  }
  const auto separator = input.find("://");
  if (separator == std::string_view::npos) {
    return Result<ParsedUrl>::failure(url_error("endpoint URL must include a scheme"));
  }
  const auto scheme = input.substr(0U, separator);
  std::string normalized_scheme;
  normalized_scheme.reserve(scheme.size());
  for (const char character : scheme) {
    normalized_scheme.push_back(
        static_cast<char>(std::tolower(static_cast<unsigned char>(character))));
  }
  if (!valid_scheme(scheme) ||
      (normalized_scheme != allowed_scheme_a && normalized_scheme != allowed_scheme_b)) {
    return Result<ParsedUrl>::failure(url_error("endpoint URL uses an unsupported scheme"));
  }
  const auto authority_start = separator + 3U;
  const auto path_start = input.find('/', authority_start);
  const auto authority = input.substr(authority_start, path_start == std::string_view::npos
                                                           ? input.size() - authority_start
                                                           : path_start - authority_start);
  if (authority.empty() || authority.find('@') != std::string_view::npos) {
    return Result<ParsedUrl>::failure(
        url_error("endpoint authority is empty or embeds credentials"));
  }
  const auto suffix =
      path_start == std::string_view::npos ? std::string_view{"/"} : input.substr(path_start);
  if (suffix.find('#') != std::string_view::npos || suffix.find('?') != std::string_view::npos ||
      suffix.size() > 160U || suffix.find("//") != std::string_view::npos) {
    return Result<ParsedUrl>::failure(
        url_error("endpoint path contains a query, fragment, or ambiguous separator"));
  }

  ParsedUrl result;
  result.scheme = normalized_scheme;
  result.secure = normalized_scheme == "https" || normalized_scheme == "wss" ||
                  normalized_scheme == "stratum+ssl";
  result.path = std::string(suffix);

  std::string_view port_text;
  if (authority.front() == '[') {
    const auto closing = authority.find(']');
    if (closing == std::string_view::npos || closing == 1U) {
      return Result<ParsedUrl>::failure(url_error("bracketed IPv6 host is malformed"));
    }
    result.bracketed_ipv6 = true;
    result.host = std::string(authority.substr(1U, closing - 1U));
    if (!valid_ipv6_literal(result.host)) {
      return Result<ParsedUrl>::failure(url_error("IPv6 host is malformed"));
    }
    if (closing + 1U < authority.size()) {
      if (authority[closing + 1U] != ':') {
        return Result<ParsedUrl>::failure(url_error("IPv6 host suffix is malformed"));
      }
      port_text = authority.substr(closing + 2U);
    }
  } else {
    const auto colon = authority.rfind(':');
    if (colon != std::string_view::npos) {
      if (authority.find(':') != colon) {
        return Result<ParsedUrl>::failure(url_error("IPv6 literals must use square brackets"));
      }
      result.host = std::string(authority.substr(0U, colon));
      port_text = authority.substr(colon + 1U);
    } else {
      result.host = std::string(authority);
    }
    for (char& character : result.host) {
      character = static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
    }
    if (!is_valid_ipv4(result.host) && !is_valid_dns_name(result.host) &&
        result.host != "localhost") {
      return Result<ParsedUrl>::failure(url_error("host is not a valid DNS name or IPv4 address"));
    }
  }
  if (result.host.empty() || result.host.size() > 253U) {
    return Result<ParsedUrl>::failure(url_error("endpoint host length is invalid"));
  }
  if (port_text.empty()) {
    if (normalized_scheme == "https" || normalized_scheme == "wss") {
      result.port = 443U;
    } else if (normalized_scheme == "http" || normalized_scheme == "ws") {
      result.port = 80U;
    } else {
      return Result<ParsedUrl>::failure(
          url_error("this endpoint scheme requires an explicit port"));
    }
  } else {
    unsigned port = 0;
    const auto parsed =
        std::from_chars(port_text.data(), port_text.data() + port_text.size(), port);
    if (parsed.ec != std::errc{} || parsed.ptr != port_text.data() + port_text.size() ||
        port == 0U || port > 65'535U) {
      return Result<ParsedUrl>::failure(url_error("endpoint port is invalid"));
    }
    result.port = static_cast<std::uint16_t>(port);
  }
  return Result<ParsedUrl>::success(std::move(result));
}

} // namespace chainwatcher
