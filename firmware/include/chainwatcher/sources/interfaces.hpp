// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "chainwatcher/model/result.hpp"
#include "chainwatcher/model/types.hpp"

namespace chainwatcher {

struct ProbeStage {
  std::string name;
  bool passed{false};
  ErrorCode error{ErrorCode::None};
  std::string explanation;
};

struct ProbeResult {
  bool supported{false};
  bool usable{false};
  std::vector<ProbeStage> stages;
  Capabilities capabilities;
};

class IWorkSource {
public:
  [[nodiscard]] virtual ProbeResult probe() = 0;
  [[nodiscard]] virtual Result<CandidateBlock>
  fetch_candidate(const ConfirmedBlock* confirmed_tip) = 0;
  [[nodiscard]] virtual SourceHealth health() const = 0;
  virtual void stop() = 0;
  virtual ~IWorkSource() = default;
};

class IChainSource {
public:
  [[nodiscard]] virtual ProbeResult probe() = 0;
  [[nodiscard]] virtual Result<ConfirmedBlock> fetch_tip() = 0;
  [[nodiscard]] virtual SourceHealth health() const = 0;
  virtual void stop() = 0;
  virtual ~IChainSource() = default;
};

class IMiningEventSource {
public:
  [[nodiscard]] virtual ProbeResult probe() = 0;
  virtual void stop() = 0;
  virtual ~IMiningEventSource() = default;
};

class IBlockOriginDetector {
public:
  [[nodiscard]] virtual OriginAssessment evaluate(const ConfirmedBlock& block) const = 0;
  virtual ~IBlockOriginDetector() = default;
};

} // namespace chainwatcher
