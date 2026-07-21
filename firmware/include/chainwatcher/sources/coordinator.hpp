// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstdint>

#include "chainwatcher/model/state_engine.hpp"
#include "chainwatcher/sources/interfaces.hpp"

namespace chainwatcher {

class SourceCoordinator {
public:
  SourceCoordinator(IWorkSource& work, IChainSource& chain,
                    const IBlockOriginDetector* origin_detector, StateEngine& state_engine)
      : work_(work), chain_(chain), origin_detector_(origin_detector), state_engine_(state_engine) {
  }

  [[nodiscard]] Result<void> poll_chain(std::uint64_t response_order);
  [[nodiscard]] Result<void> poll_work(std::uint64_t response_order);
  [[nodiscard]] Result<void> poll_once(std::uint64_t chain_response_order,
                                       std::uint64_t work_response_order);
  void stop();

private:
  IWorkSource& work_;
  IChainSource& chain_;
  const IBlockOriginDetector* origin_detector_;
  StateEngine& state_engine_;
};

} // namespace chainwatcher
