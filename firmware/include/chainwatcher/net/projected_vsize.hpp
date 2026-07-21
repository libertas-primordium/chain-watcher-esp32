// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cmath>
#include <cstdint>

namespace chainwatcher::net {

// Mempool-compatible APIs may expose blockVSize as weight / 4, including a
// fractional final virtual byte. Normalize that wire value conservatively:
// accept only finite positive values within the configured block limit, then
// round upward so integral domain storage never understates projected fullness.
[[nodiscard]] inline bool normalize_projected_vbytes(const double wire_value,
                                                     const std::uint32_t maximum,
                                                     std::uint32_t& output) {
  if (!std::isfinite(wire_value) || wire_value <= 0.0 ||
      wire_value > static_cast<double>(maximum)) {
    return false;
  }
  const double rounded = std::ceil(wire_value);
  if (rounded > static_cast<double>(maximum)) {
    return false;
  }
  output = static_cast<std::uint32_t>(rounded);
  return true;
}

} // namespace chainwatcher::net
