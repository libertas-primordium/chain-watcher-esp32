// SPDX-License-Identifier: Apache-2.0
// Build with libFuzzer on a sanitizer-enabled host in the parser-hardening pass.
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "chainwatcher/net/bounded_json.hpp"
#include "chainwatcher/sources/mempool_api.hpp"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, const std::size_t size) {
  const std::string_view input(reinterpret_cast<const char*>(data), size);
  chainwatcher::JsonLimits limits;
  limits.maximum_bytes = 65'536U;
  (void)chainwatcher::parse_bounded_json(input, limits);
  (void)chainwatcher::parse_mempool_projection(input, nullptr, "fuzzer");
  (void)chainwatcher::parse_mempool_confirmed_blocks(input);
  return 0;
}
