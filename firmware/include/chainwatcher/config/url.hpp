// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstdint>
#include <string>
#include <string_view>

#include "chainwatcher/model/result.hpp"

namespace chainwatcher {

struct ParsedUrl {
  std::string scheme;
  std::string host;
  std::uint16_t port{0};
  std::string path;
  bool bracketed_ipv6{false};
  bool secure{false};
};

[[nodiscard]] Result<ParsedUrl> parse_endpoint_url(std::string_view input,
                                                   std::string_view allowed_scheme_a,
                                                   std::string_view allowed_scheme_b = {});
[[nodiscard]] bool is_valid_dns_name(std::string_view host);
[[nodiscard]] bool is_valid_ipv4(std::string_view host);

} // namespace chainwatcher
