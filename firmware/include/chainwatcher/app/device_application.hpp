#pragma once

#include <atomic>
#include <cstdint>

#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>

#include "chainwatcher/board/headless_board.hpp"
#include "chainwatcher/config/device_config.hpp"
#include "chainwatcher/config/preferences_config_store.hpp"
#include "chainwatcher/config/tls_clock.hpp"
#include "chainwatcher/diag/device_diagnostics.hpp"
#include "chainwatcher/model/state_engine.hpp"
#include "chainwatcher/net/device_mempool_client.hpp"
#include "chainwatcher/net/device_poll_flight.hpp"
#include "chainwatcher/net/device_retry.hpp"
#include "chainwatcher/net/wifi_manager.hpp"
#include "chainwatcher/provisioning/probe_gate.hpp"
#include "chainwatcher/provisioning/provisioning_portal.hpp"
#include "chainwatcher/render/renderer.hpp"

namespace chainwatcher::app {

class DeviceMonotonicClock final : public IMonotonicClock {
public:
  MonotonicMillis now() const override;

private:
  mutable std::uint32_t previous_low_{0U};
  mutable std::uint64_t high_{0U};
};

class DeviceApplication final : public provisioning::IProvisioningDelegate {
public:
  DeviceApplication();

  void begin();
  void loop();

  bool active_configuration(config::DeviceConfig& output) const override;
  bool request_probe(const config::DeviceConfig& proposal) override;
  provisioning::ProbeReport probe_report() const override;
  bool promote_probed_configuration() override;

private:
  enum class Mode : std::uint8_t {
    Boot,
    Provisioning,
    Connecting,
    Running,
    RestartPending,
    Fatal,
  };

  enum class ProbePhase : std::uint8_t {
    Idle,
    WaitingForWifi,
    WaitingForTime,
    WaitingForNetwork,
    Passed,
    Failed,
  };

  struct NetworkCommand {
    config::MempoolApiConfig configuration{};
    std::uint64_t order{0U};
    bool projection{false};
    bool confirmed{false};
    bool probe{false};
    std::uint32_t probe_generation{0U};
    std::uint32_t runtime_generation{0U};
    std::uint32_t cancellation_generation{0U};
  };

  struct NetworkResult {
    net::DevicePollResult result{};
    std::uint64_t order{0U};
    bool probe{false};
    std::uint32_t probe_generation{0U};
    std::uint32_t runtime_generation{0U};
  };

  static void network_task_entry(void* context);
  void network_task();
  bool start_network_worker();
  bool submit_network_request(bool projection, bool confirmed, bool probe);
  void process_network_results(std::uint32_t now_ms);
  void process_result(const NetworkResult& result, std::uint32_t now_ms);
  void process_probe_result(const NetworkResult& result);
  void process_runtime_result(const NetworkResult& result, std::uint32_t now_ms);
  void update_probe(std::uint32_t now_ms);
  void update_connection(std::uint32_t now_ms);
  void update_running(std::uint32_t now_ms);
  void enter_provisioning();
  void publish_connection(SourceHealth work, SourceHealth chain, ConnectionStage stage,
                          const char* error_category);
  bool publish_projection(const net::DeviceProjectedBlock& projected, std::uint64_t order);
  bool publish_confirmed(const net::DeviceConfirmedBlock& confirmed, std::uint64_t order);
  void print_serial_state(bool force);
  void update_probe_stages_for_error(const net::DevicePollResult& result);
  void mark_probe_passed();
  void mark_probe_failed(const char* message);
  void schedule_retry(net::DevicePollKind kind, const net::DevicePollResult& result,
                      std::uint32_t now_ms);

  board::HeadlessBoard board_{};
  diag::DeviceDiagnostics diagnostics_{};
  config::PreferencesConfigStore storage_{};
  net::WifiManager wifi_{};
  net::DeviceMempoolClient mempool_client_{};
  DeviceMonotonicClock clock_{};
  StateEngine state_engine_;
  AnimationController animation_{};
  PresentationStateObserver presentation_observer_{};
  provisioning::ProvisioningPortal portal_;

  config::DeviceConfig active_config_{};
  config::DeviceConfig staged_config_{};
  bool has_active_config_{false};
  bool has_staged_config_{false};
  Mode mode_{Mode::Boot};
  ProbePhase probe_phase_{ProbePhase::Idle};
  provisioning::ProbeReport probe_report_{};
  provisioning::ProbeGenerationGate probe_gate_{};
  bool probe_projection_ok_{false};
  bool probe_confirmed_ok_{false};
  std::uint32_t probe_started_ms_{0U};
  std::uint32_t restart_at_ms_{0U};

  QueueHandle_t command_queue_{nullptr};
  QueueHandle_t result_queue_{nullptr};
  TaskHandle_t network_task_handle_{nullptr};
  std::uint64_t next_order_{1U};
  std::uint32_t next_projection_poll_ms_{0U};
  std::uint32_t next_confirmed_poll_ms_{0U};
  net::DevicePollFlightTracker poll_flight_{};
  net::DeviceRuntimeGenerationGate runtime_gate_{};
  std::atomic<std::uint32_t> network_cancellation_generation_{1U};
  std::uint8_t projection_failures_{0U};
  std::uint8_t confirmed_failures_{0U};
  std::uint8_t projection_successes_{0U};
  std::uint8_t confirmed_successes_{0U};
  std::uint32_t dropped_coalescible_updates_{0U};
  std::uint32_t last_payload_bytes_{0U};
  std::uint64_t last_printed_sequence_{0U};
  std::uint32_t last_metrics_ms_{0U};
  std::uint32_t active_tls_clock_checkpoint_epoch_{0U};
  config::TlsClockReference tls_clock_reference_{};
  SourceHealth work_health_{SourceHealth::Disabled};
  SourceHealth chain_health_{SourceHealth::Disabled};
};

} // namespace chainwatcher::app
