// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstdint>

namespace chainwatcher::provisioning {

class ProbeGenerationGate {
public:
  std::uint32_t begin() {
    ++last_issued_;
    if (last_issued_ == 0U)
      ++last_issued_;
    active_ = last_issued_;
    return active_;
  }

  bool accepts(std::uint32_t generation) const {
    return active_ != 0U && generation == active_;
  }

  void invalidate() {
    active_ = 0U;
  }
  std::uint32_t active() const {
    return active_;
  }

private:
  std::uint32_t last_issued_{0U};
  std::uint32_t active_{0U};
};

} // namespace chainwatcher::provisioning
