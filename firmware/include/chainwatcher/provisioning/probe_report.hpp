// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstdint>

namespace chainwatcher::provisioning {

enum class ProbeStatus : std::uint8_t {
  Idle,
  Pending,
  Running,
  Passed,
  Failed,
};

enum class ProbeStageStatus : std::uint8_t {
  Pending,
  Passed,
  Failed,
  NotApplicable,
};

struct ProbeStage {
  const char* name;
  ProbeStageStatus status;
};

struct ProbeReport {
  ProbeStatus status{ProbeStatus::Idle};
  ProbeStage stages[7]{
      {"validation", ProbeStageStatus::Pending}, {"dns", ProbeStageStatus::Pending},
      {"tcp", ProbeStageStatus::Pending},        {"tls", ProbeStageStatus::Pending},
      {"http", ProbeStageStatus::Pending},       {"schema", ProbeStageStatus::Pending},
      {"capability", ProbeStageStatus::Pending},
  };
  const char* message{"not_started"};
};

} // namespace chainwatcher::provisioning
