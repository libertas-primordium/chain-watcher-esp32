// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace chainwatcher::provisioning {

inline constexpr std::size_t kPortalHeaderLimitBytes = 2048U;
inline constexpr std::size_t kPortalBodyLimitBytes = 4096U;

enum class PortalHttpMethod : std::uint8_t {
  Get,
  Post,
  Unsupported,
};

enum class PortalHeaderError : std::uint8_t {
  None,
  Malformed,
  UnsupportedVersion,
  HeaderTooLarge,
  TooManyHeaders,
  DuplicateHeader,
  TransferEncodingRejected,
  LengthRequired,
  BodyTooLarge,
};

enum class PortalHostPolicy : std::uint8_t {
  Accept,
  RedirectToFixedPortal,
  Reject,
};

struct PortalRequestHeaders {
  PortalHttpMethod method{PortalHttpMethod::Unsupported};
  std::array<char, 96> uri{};
  std::array<char, 64> host{};
  std::array<char, 96> origin{};
  std::array<char, 48> content_type{};
  std::array<char, 40> csrf_token{};
  std::size_t content_length{0U};
  bool has_host{false};
  bool has_origin{false};
  bool has_content_type{false};
  bool has_csrf_token{false};
  bool has_content_length{false};
};

[[nodiscard]] PortalHeaderError parse_portal_request_headers(std::string_view header_block,
                                                             PortalRequestHeaders& output);

// A foreign Host on a side-effect-free, non-API GET is normal during captive
// portal discovery. It may receive only a fixed local redirect. API paths,
// mutations, and unsupported methods retain strict Host enforcement.
[[nodiscard]] PortalHostPolicy classify_portal_host(PortalHttpMethod method, std::string_view uri,
                                                    bool host_is_local);

} // namespace chainwatcher::provisioning
