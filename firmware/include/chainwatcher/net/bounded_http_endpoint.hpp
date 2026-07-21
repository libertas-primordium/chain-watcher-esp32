// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <array>
#include <cstdint>
#include <string_view>

namespace chainwatcher::net {

inline constexpr std::size_t kHttpEndpointHostCapacity = 254U;
inline constexpr std::size_t kHttpEndpointAuthorityCapacity = 262U;
inline constexpr std::size_t kHttpEndpointTargetCapacity = 256U;

enum class HttpEndpointParseStatus : std::uint8_t {
  Ok,
  TooLong,
  UnsafeCharacter,
  UnsupportedScheme,
  CredentialsForbidden,
  InvalidAuthority,
  InvalidHost,
  InvalidPort,
  InvalidTarget,
};

struct BoundedHttpEndpoint {
  bool secure{false};
  bool bracketed_ipv6{false};
  std::uint16_t port{0U};
  std::array<char, kHttpEndpointHostCapacity> host{};
  std::array<char, kHttpEndpointAuthorityCapacity> authority{};
  std::array<char, kHttpEndpointTargetCapacity> target{};
};

// Parses only absolute HTTP(S) request URLs into fixed storage. Explicit ports
// are strictly decimal and must be in 1..65535 for DNS names, IPv4 addresses,
// and bracketed IPv6 literals.
[[nodiscard]] HttpEndpointParseStatus parse_bounded_http_endpoint(std::string_view url,
                                                                  BoundedHttpEndpoint& output);

// Plain HTTP is permitted only to loopback, RFC1918, or IPv4 link-local
// destinations. Callers must apply this check to the address actually used by
// connect(), not merely to the configured hostname, to resist DNS rebinding.
[[nodiscard]] bool is_trusted_lan_ipv4(std::uint8_t first, std::uint8_t second, std::uint8_t third,
                                       std::uint8_t fourth);

} // namespace chainwatcher::net
