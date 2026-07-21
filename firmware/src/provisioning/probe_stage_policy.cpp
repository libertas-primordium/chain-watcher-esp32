// SPDX-License-Identifier: Apache-2.0
#include "chainwatcher/provisioning/probe_stage_policy.hpp"

namespace chainwatcher::provisioning {

void apply_device_poll_failure(ProbeReport& report, const net::DevicePollStage failure_stage,
                               const bool secure_transport) {
  for (std::size_t index = 1U; index < 7U; ++index) {
    report.stages[index].status = ProbeStageStatus::Pending;
  }
  if (!secure_transport) {
    report.stages[3].status = ProbeStageStatus::NotApplicable;
  }

  const auto pass_transport_before = [&](const std::size_t failed_index) {
    for (std::size_t index = 1U; index < failed_index; ++index) {
      if (index != 3U || secure_transport) {
        report.stages[index].status = ProbeStageStatus::Passed;
      }
    }
    report.stages[failed_index].status = ProbeStageStatus::Failed;
  };

  switch (failure_stage) {
  case net::DevicePollStage::Validation:
    report.stages[0].status = ProbeStageStatus::Failed;
    break;
  case net::DevicePollStage::Wifi:
  case net::DevicePollStage::Dns:
    report.stages[1].status = ProbeStageStatus::Failed;
    break;
  case net::DevicePollStage::Tcp:
    pass_transport_before(2U);
    break;
  case net::DevicePollStage::Tls:
    pass_transport_before(3U);
    break;
  case net::DevicePollStage::Http:
    pass_transport_before(4U);
    break;
  case net::DevicePollStage::Schema:
    pass_transport_before(5U);
    break;
  case net::DevicePollStage::None:
    break;
  }
}

} // namespace chainwatcher::provisioning
