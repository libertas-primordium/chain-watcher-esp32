// SPDX-License-Identifier: Apache-2.0
// Build with libFuzzer on a sanitizer-enabled host in the parser-hardening pass.
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "chainwatcher/sources/stratum_protocol.hpp"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, const std::size_t size) {
  const std::string_view input(reinterpret_cast<const char*>(data), size);
  (void)chainwatcher::parse_stratum_line(input);
  chainwatcher::CkpoolEventDecoder decoder;
  (void)decoder.decode(input);
  return 0;
}
