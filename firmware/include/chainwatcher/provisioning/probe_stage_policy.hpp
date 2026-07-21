// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "chainwatcher/net/device_mempool_client.hpp"
#include "chainwatcher/provisioning/probe_report.hpp"

namespace chainwatcher::provisioning {

// Records only stages proven to have completed by the transport. In
// particular, a TLS-side transport timeout never claims TCP/TLS success merely
// because its error category is generic.
void apply_device_poll_failure(ProbeReport& report, net::DevicePollStage failure_stage,
                               bool secure_transport);

} // namespace chainwatcher::provisioning
