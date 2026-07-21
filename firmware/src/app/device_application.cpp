#include "chainwatcher/app/device_application.hpp"

#include <Arduino.h>
#include <WiFi.h>
#include <esp_system.h>

#include <algorithm>
#include <cstring>
#include <string>
#include <string_view>

#include "chainwatcher/config/tls_clock.hpp"
#include "chainwatcher/net/device_payload_validation.hpp"
#include "chainwatcher/net/mempool_payload.hpp"
#include "chainwatcher/origin/policy.hpp"
#include "chainwatcher/provisioning/probe_stage_policy.hpp"

namespace chainwatcher::app {
namespace {

constexpr std::uint32_t kTlsClockWaitMs = 20000U;
// A full capability probe performs one confirmed and one projection request.
// Each request retains its own 45-second hard deadline, so the orchestration
// deadline must allow both plus Wi-Fi/TLS-clock setup.
constexpr std::uint32_t kProbeTotalTimeoutMs = 135000U;
constexpr std::uint32_t kMetricsIntervalMs = 60000U;

bool due(std::uint32_t now, std::uint32_t deadline) {
  return static_cast<std::int32_t>(now - deadline) >= 0;
}

bool secure_url(const char* value) {
  static constexpr char kPrefix[] = "https://";
  if (value == nullptr)
    return false;
  for (std::size_t index = 0U; index < sizeof(kPrefix) - 1U; ++index) {
    char actual = value[index];
    if (actual >= 'A' && actual <= 'Z') {
      actual = static_cast<char>(actual + ('a' - 'A'));
    }
    if (actual != kPrefix[index])
      return false;
  }
  return true;
}

ConnectionStage state_stage(const net::DevicePollStage stage) {
  switch (stage) {
  case net::DevicePollStage::Wifi:
    return ConnectionStage::Wifi;
  case net::DevicePollStage::Dns:
    return ConnectionStage::Dns;
  case net::DevicePollStage::Tcp:
    return ConnectionStage::Tcp;
  case net::DevicePollStage::Tls:
    return ConnectionStage::Tls;
  case net::DevicePollStage::Http:
    return ConnectionStage::Http;
  case net::DevicePollStage::Schema:
    return ConnectionStage::Schema;
  case net::DevicePollStage::Validation:
  case net::DevicePollStage::None:
    return ConnectionStage::Idle;
  }
  return ConnectionStage::Idle;
}

diag::ConnectionStage diagnostic_stage(const net::DevicePollStage stage) {
  switch (stage) {
  case net::DevicePollStage::Wifi:
    return diag::ConnectionStage::Wifi;
  case net::DevicePollStage::Dns:
    return diag::ConnectionStage::Dns;
  case net::DevicePollStage::Tcp:
    return diag::ConnectionStage::Tcp;
  case net::DevicePollStage::Tls:
    return diag::ConnectionStage::Tls;
  case net::DevicePollStage::Schema:
    return diag::ConnectionStage::Schema;
  case net::DevicePollStage::Http:
    return diag::ConnectionStage::Http;
  case net::DevicePollStage::Validation:
  case net::DevicePollStage::None:
    return diag::ConnectionStage::Idle;
  }
  return diag::ConnectionStage::Idle;
}

} // namespace

MonotonicMillis DeviceMonotonicClock::now() const {
  const std::uint32_t current = millis();
  if (current < previous_low_)
    high_ += (1ULL << 32U);
  previous_low_ = current;
  return MonotonicMillis{high_ | current};
}

DeviceApplication::DeviceApplication() : state_engine_(clock_), portal_(*this) {}

void DeviceApplication::begin() {
  board_.begin();
  diagnostics_.print_boot();
  if (storage_.begin() != config::StoreStatus::Ok || !start_network_worker()) {
    diagnostics_.log(diag::Severity::Error, "application", "initialization_failed");
    mode_ = Mode::Fatal;
    return;
  }

  const config::StoreStatus load_status = storage_.load_active(active_config_);
  has_active_config_ =
      load_status == config::StoreStatus::Ok && config::validate_device_config(active_config_).ok();
  if (!has_active_config_) {
    diagnostics_.log(diag::Severity::Info, "application", "no_valid_active_configuration");
    enter_provisioning();
    return;
  }
  active_tls_clock_checkpoint_epoch_ = active_config_.tls_clock_epoch_floor;
  tls_clock_reference_.reset(active_config_.tls_clock_epoch_floor, millis());

  diagnostics_.print_configuration_summary(active_config_);
  static_cast<void>(state_engine_.set_celebration_threshold(
      static_cast<BlockOriginEvidence>(active_config_.celebration_threshold)));
  work_health_ = SourceHealth::Connecting;
  chain_health_ = SourceHealth::Connecting;
  publish_connection(work_health_, chain_health_, ConnectionStage::Wifi, "");
  wifi_.begin(active_config_.wifi, millis(), active_config_.tls_clock_epoch_floor);
  mode_ = Mode::Connecting;
}

void DeviceApplication::loop() {
  const std::uint32_t now = millis();
  tls_clock_reference_.advance(now);
  board_.poll_serial_commands();
  if (board_.take_factory_reset_request()) {
    diagnostics_.log(diag::Severity::Warning, "configuration", "factory_reset");
    if (storage_.factory_reset() != config::StoreStatus::Ok) {
      diagnostics_.log(diag::Severity::Error, "configuration", "factory_reset_failed");
      mode_ = Mode::Fatal;
      return;
    }
    delay(30);
    ESP.restart();
  }
  if (board_.take_setup_request() && mode_ != Mode::Provisioning) {
    enter_provisioning();
  }

  portal_.handle();
  wifi_.tick(now);
  process_network_results(now);
  animation_.tick(now);
  if (mode_ == Mode::Provisioning) {
    update_probe(now);
  } else if (mode_ == Mode::Connecting) {
    update_connection(now);
  } else if (mode_ == Mode::Running) {
    update_running(now);
  } else if (mode_ == Mode::RestartPending && due(now, restart_at_ms_)) {
    portal_.stop();
    delay(20);
    ESP.restart();
  }
  print_serial_state(false);
  delay(2);
}

bool DeviceApplication::active_configuration(config::DeviceConfig& output) const {
  if (!has_active_config_)
    return false;
  output = active_config_;
  return true;
}

bool DeviceApplication::request_probe(const config::DeviceConfig& proposal) {
  if (probe_phase_ == ProbePhase::WaitingForWifi || probe_phase_ == ProbePhase::WaitingForTime ||
      probe_phase_ == ProbePhase::WaitingForNetwork) {
    return false;
  }
  config::DeviceConfig staged{};
  if (storage_.stage(proposal, staged) != config::StoreStatus::Ok) {
    return false;
  }
  staged_config_ = staged;
  has_staged_config_ = true;
  static_cast<void>(network_cancellation_generation_.fetch_add(1U));
  probe_report_ = {};
  probe_report_.status = provisioning::ProbeStatus::Running;
  probe_report_.stages[0].status = provisioning::ProbeStageStatus::Passed;
  probe_report_.message = "connecting_wifi";
  probe_projection_ok_ = false;
  probe_confirmed_ok_ = false;
  static_cast<void>(probe_gate_.begin());
  probe_started_ms_ = millis();
  tls_clock_reference_.reset(staged_config_.tls_clock_epoch_floor, probe_started_ms_);
  probe_phase_ = ProbePhase::WaitingForWifi;
  wifi_.begin(staged_config_.wifi, probe_started_ms_, staged_config_.tls_clock_epoch_floor,
              net::TlsClockSeedPolicy::ExplicitProvisioningRecovery);
  return true;
}

provisioning::ProbeReport DeviceApplication::probe_report() const {
  return probe_report_;
}

bool DeviceApplication::promote_probed_configuration() {
  if (!has_staged_config_ || probe_phase_ != ProbePhase::Passed) {
    return false;
  }
  config::DeviceConfig promoted{};
  const config::StoreStatus promotion_status = storage_.promote(promoted);
  if (!config::promotion_committed(promotion_status)) {
    return false;
  }
  if (promotion_status == config::StoreStatus::CommittedCleanupPending) {
    diagnostics_.log(diag::Severity::Warning, "configuration",
                     "promotion_committed_staged_cleanup_pending");
  }
  active_config_ = promoted;
  active_tls_clock_checkpoint_epoch_ = active_config_.tls_clock_epoch_floor;
  has_active_config_ = true;
  has_staged_config_ = false;
  probe_gate_.invalidate();
  mode_ = Mode::RestartPending;
  restart_at_ms_ = millis() + 1200U;
  return true;
}

void DeviceApplication::network_task_entry(void* context) {
  static_cast<DeviceApplication*>(context)->network_task();
}

void DeviceApplication::network_task() {
  NetworkCommand command{};
  for (;;) {
    if (xQueueReceive(command_queue_, &command, portMAX_DELAY) != pdTRUE) {
      continue;
    }
    if (network_cancellation_generation_.load() != command.cancellation_generation) {
      continue;
    }
    if (command.confirmed) {
      NetworkResult result{};
      result.order = command.order;
      result.probe = command.probe;
      result.probe_generation = command.probe_generation;
      result.runtime_generation = command.runtime_generation;
      result.result = mempool_client_.fetch_confirmed(command.configuration);
      if (network_cancellation_generation_.load() == command.cancellation_generation) {
        static_cast<void>(xQueueSend(result_queue_, &result, portMAX_DELAY));
      }
    }
    if (command.projection &&
        network_cancellation_generation_.load() == command.cancellation_generation) {
      NetworkResult result{};
      result.order = command.order + (command.confirmed ? 1U : 0U);
      result.probe = command.probe;
      result.probe_generation = command.probe_generation;
      result.runtime_generation = command.runtime_generation;
      result.result = mempool_client_.fetch_projection(command.configuration);
      if (network_cancellation_generation_.load() == command.cancellation_generation) {
        static_cast<void>(xQueueSend(result_queue_, &result, portMAX_DELAY));
      }
    }
  }
}

bool DeviceApplication::start_network_worker() {
  command_queue_ = xQueueCreate(2U, sizeof(NetworkCommand));
  result_queue_ = xQueueCreate(8U, sizeof(NetworkResult));
  if (command_queue_ == nullptr || result_queue_ == nullptr)
    return false;
  return xTaskCreatePinnedToCore(network_task_entry, "cw-network", 8192U, this, 1U,
                                 &network_task_handle_, 0U) == pdPASS;
}

bool DeviceApplication::submit_network_request(bool projection, bool confirmed, bool probe) {
  if (!projection && !confirmed)
    return false;
  NetworkCommand command{};
  command.configuration = probe ? staged_config_.mempool : active_config_.mempool;
  command.order = next_order_;
  command.projection = projection;
  command.confirmed = confirmed;
  command.probe = probe;
  command.probe_generation = probe ? probe_gate_.active() : 0U;
  command.runtime_generation = probe ? 0U : runtime_gate_.current();
  command.cancellation_generation = network_cancellation_generation_.load();
  if (xQueueSend(command_queue_, &command, 0U) != pdTRUE) {
    if (projection && !confirmed)
      ++dropped_coalescible_updates_;
    return false;
  }
  if (!probe) {
    poll_flight_.mark_submitted(projection, confirmed);
  }
  next_order_ += static_cast<std::uint64_t>(static_cast<unsigned int>(projection) +
                                            static_cast<unsigned int>(confirmed));
  return true;
}

void DeviceApplication::process_network_results(std::uint32_t now_ms) {
  NetworkResult result{};
  while (xQueueReceive(result_queue_, &result, 0U) == pdTRUE) {
    process_result(result, now_ms);
  }
}

void DeviceApplication::process_result(const NetworkResult& result, std::uint32_t now_ms) {
  if (result.probe && !probe_gate_.accepts(result.probe_generation)) {
    diagnostics_.log(diag::Severity::Warning, "probe", "stale_result_rejected");
    return;
  }
  if (!result.probe) {
    const bool runtime_mode = mode_ == Mode::Running || mode_ == Mode::Connecting;
    if (!runtime_mode || !runtime_gate_.accepts(result.runtime_generation)) {
      diagnostics_.log(diag::Severity::Warning, "network", "stale_runtime_result_rejected");
      return;
    }
    // Completion must happen before any persistence or normalization error can
    // return; otherwise one failed clock-floor write can wedge this source.
    poll_flight_.complete(result.result.kind);
  }
  const std::uint32_t authenticated_time = result.result.authenticated_time_unix;
  config::DeviceConfig* selected = result.probe ? &staged_config_ : &active_config_;
  const config::TlsClockUpdatePlan clock_plan = config::plan_tls_clock_update(
      authenticated_time, tls_clock_reference_.epoch(), wifi_.tls_clock_epoch_floor(),
      selected->tls_clock_epoch_floor,
      result.probe ? selected->tls_clock_epoch_floor : active_tls_clock_checkpoint_epoch_,
      result.probe ? config::TlsClockPersistenceMode::ImmediateProvisioning
                   : config::TlsClockPersistenceMode::RuntimeCheckpoint);
  if (clock_plan.excessive_forward_advance) {
    diagnostics_.log(result.probe ? diag::Severity::Error : diag::Severity::Warning, "tls_clock",
                     "authenticated_time_too_far_ahead");
    if (result.probe) {
      mark_probe_failed("tls_clock_authenticated_time_too_far_ahead");
      return;
    }
  }
  bool runtime_advance_succeeded = true;
  if (clock_plan.accepted && clock_plan.advance_runtime) {
    runtime_advance_succeeded = wifi_.advance_tls_clock_floor(authenticated_time);
  }
  if (!runtime_advance_succeeded) {
    diagnostics_.log(result.probe ? diag::Severity::Error : diag::Severity::Warning, "tls_clock",
                     "runtime_floor_advance_failed");
    if (result.probe) {
      mark_probe_failed("tls_clock_runtime_advance_failed");
      return;
    }
  }
  if (config::tls_clock_persistence_allowed(clock_plan, runtime_advance_succeeded)) {
    // A failed active write is itself a checkpoint attempt. Deferring another
    // attempt avoids turning every subsequent poll into an NVS write loop.
    if (!result.probe) {
      active_tls_clock_checkpoint_epoch_ = authenticated_time;
    }
    config::DeviceConfig updated{};
    const config::StoreStatus stored =
        result.probe ? storage_.advance_staged_tls_clock_floor(authenticated_time, updated)
                     : storage_.advance_active_tls_clock_floor(authenticated_time, updated);
    if (stored != config::StoreStatus::Ok) {
      diagnostics_.log(result.probe ? diag::Severity::Error : diag::Severity::Warning, "tls_clock",
                       "floor_persistence_failed");
      if (result.probe) {
        mark_probe_failed("tls_clock_floor_persistence_failed");
        return;
      }
    } else {
      *selected = updated;
    }
  }
  last_payload_bytes_ = result.result.bytes_read;
  if (result.probe) {
    process_probe_result(result);
  } else {
    process_runtime_result(result, now_ms);
  }
}

void DeviceApplication::process_probe_result(const NetworkResult& result) {
  if (probe_phase_ != ProbePhase::WaitingForNetwork)
    return;
  if (!result.result.ok()) {
    update_probe_stages_for_error(result.result);
    mark_probe_failed(net::DeviceMempoolClient::error_name(result.result.error));
    return;
  }
  if (result.result.kind == net::DevicePollKind::Projection) {
    probe_projection_ok_ =
        result.result.projection.valid || net::device_projection_is_empty(result.result.projection);
  } else {
    probe_confirmed_ok_ = result.result.confirmed.valid;
  }
  if (probe_projection_ok_ && probe_confirmed_ok_) {
    mark_probe_passed();
  }
}

void DeviceApplication::process_runtime_result(const NetworkResult& result, std::uint32_t now_ms) {
  if (!result.result.ok()) {
    const bool work = result.result.kind == net::DevicePollKind::Projection;
    const SourceHealth health = result.result.error == net::DevicePollError::RateLimited
                                    ? SourceHealth::RateLimited
                                    : SourceHealth::Failed;
    if (work) {
      work_health_ = health;
    } else {
      chain_health_ = health;
    }
    state_engine_.mark_source_failure(work, health,
                                      net::DeviceMempoolClient::error_name(result.result.error));
    schedule_retry(result.result.kind, result.result, now_ms);
    diagnostics_.log_connection(result.result.error == net::DevicePollError::RateLimited
                                    ? diag::ConnectionStage::RateLimited
                                    : diagnostic_stage(result.result.failure_stage),
                                net::DeviceMempoolClient::error_name(result.result.error), false);
    publish_connection(work_health_, chain_health_, state_stage(result.result.failure_stage),
                       net::DeviceMempoolClient::error_name(result.result.error));
    print_serial_state(true);
    return;
  }
  bool published = false;
  if (result.result.kind == net::DevicePollKind::Projection) {
    published = publish_projection(result.result.projection, result.order);
    if (!published) {
      diagnostics_.log(diag::Severity::Warning, "state", "candidate_publication_rejected");
      next_projection_poll_ms_ =
          now_ms +
          static_cast<std::uint32_t>(active_config_.mempool.projection_poll_seconds) * 1000U;
      return;
    }
    work_health_ = SourceHealth::Healthy;
    projection_successes_ =
        static_cast<std::uint8_t>(std::min<unsigned int>(projection_successes_ + 1U, 3U));
    if (projection_successes_ >= 3U)
      projection_failures_ = 0U;
    next_projection_poll_ms_ =
        now_ms + static_cast<std::uint32_t>(active_config_.mempool.projection_poll_seconds) * 1000U;
  } else {
    published = publish_confirmed(result.result.confirmed, result.order);
    if (!published) {
      diagnostics_.log(diag::Severity::Warning, "state", "confirmed_publication_rejected");
      next_confirmed_poll_ms_ =
          now_ms + static_cast<std::uint32_t>(active_config_.mempool.tip_poll_seconds) * 1000U;
      return;
    }
    chain_health_ = SourceHealth::Healthy;
    confirmed_successes_ =
        static_cast<std::uint8_t>(std::min<unsigned int>(confirmed_successes_ + 1U, 3U));
    if (confirmed_successes_ >= 3U)
      confirmed_failures_ = 0U;
    next_confirmed_poll_ms_ =
        now_ms + static_cast<std::uint32_t>(active_config_.mempool.tip_poll_seconds) * 1000U;
  }
  publish_connection(work_health_, chain_health_, ConnectionStage::Ready, "");
  presentation_observer_.observe(state_engine_.snapshot(), now_ms, active_config_.reduced_animation,
                                 animation_);
  diagnostics_.log_connection(diag::ConnectionStage::Ready, "ok", true);
  print_serial_state(true);
}

void DeviceApplication::update_probe(std::uint32_t now_ms) {
  if (probe_phase_ == ProbePhase::Idle || probe_phase_ == ProbePhase::Passed ||
      probe_phase_ == ProbePhase::Failed) {
    return;
  }
  if (static_cast<std::uint32_t>(now_ms - probe_started_ms_) > kProbeTotalTimeoutMs) {
    probe_report_.stages[1].status = provisioning::ProbeStageStatus::Failed;
    mark_probe_failed("probe_timeout");
    return;
  }
  if (probe_phase_ == ProbePhase::WaitingForWifi) {
    if (wifi_.state() == net::WifiConnectionState::TimedOut ||
        wifi_.state() == net::WifiConnectionState::Disconnected) {
      probe_report_.stages[1].status = provisioning::ProbeStageStatus::Failed;
      mark_probe_failed("wifi_connection_failed_before_dns");
      return;
    }
    if (!wifi_.connected())
      return;
    const bool secure = secure_url(staged_config_.mempool.base_url);
    if (secure && !wifi_.tls_clock_ready()) {
      probe_phase_ = ProbePhase::WaitingForTime;
      probe_report_.message = "waiting_for_provisioned_tls_clock";
      return;
    }
    probe_phase_ = ProbePhase::WaitingForNetwork;
    probe_report_.message = "probing_http_schema_and_capabilities";
    static_cast<void>(submit_network_request(true, true, true));
    return;
  }
  if (probe_phase_ == ProbePhase::WaitingForTime) {
    if (wifi_.tls_clock_ready()) {
      probe_phase_ = ProbePhase::WaitingForNetwork;
      probe_report_.message = "probing_http_schema_and_capabilities";
      static_cast<void>(submit_network_request(true, true, true));
    } else if (static_cast<std::uint32_t>(now_ms - wifi_.connected_since_ms()) > kTlsClockWaitMs) {
      probe_report_.stages[3].status = provisioning::ProbeStageStatus::Failed;
      mark_probe_failed("tls_clock_not_provisioned");
    }
  }
}

void DeviceApplication::update_connection(std::uint32_t now_ms) {
  if (wifi_.state() == net::WifiConnectionState::TimedOut ||
      wifi_.state() == net::WifiConnectionState::Disconnected) {
    publish_connection(SourceHealth::Failed, SourceHealth::Failed, ConnectionStage::Wifi,
                       "wifi_unavailable");
    diagnostics_.log_connection(diag::ConnectionStage::Wifi, "wifi_unavailable", false);
    // Previously valid configurations remain in normal retry mode. Setup is
    // never reopened just because Wi-Fi or the source is temporarily down.
    if (due(now_ms, next_confirmed_poll_ms_)) {
      wifi_.begin(active_config_.wifi, now_ms, active_config_.tls_clock_epoch_floor);
      next_confirmed_poll_ms_ = now_ms + 30000U;
    }
    return;
  }
  if (!wifi_.connected())
    return;
  const bool secure = secure_url(active_config_.mempool.base_url);
  if (secure && !wifi_.tls_clock_ready()) {
    if (static_cast<std::uint32_t>(now_ms - wifi_.connected_since_ms()) >= kTlsClockWaitMs) {
      publish_connection(SourceHealth::Failed, SourceHealth::Failed, ConnectionStage::Tls,
                         "tls_clock_not_provisioned");
    }
    return;
  }
  mode_ = Mode::Running;
  work_health_ = SourceHealth::Connecting;
  chain_health_ = SourceHealth::Connecting;
  next_confirmed_poll_ms_ = now_ms;
  next_projection_poll_ms_ = now_ms;
  publish_connection(work_health_, chain_health_,
                     secure ? ConnectionStage::Tls : ConnectionStage::Http, "");
}

void DeviceApplication::update_running(std::uint32_t now_ms) {
  if (!wifi_.connected()) {
    mode_ = Mode::Connecting;
    work_health_ = SourceHealth::Failed;
    chain_health_ = SourceHealth::Failed;
    next_confirmed_poll_ms_ = now_ms;
    state_engine_.mark_source_failure(true, SourceHealth::Failed, "wifi_unavailable");
    state_engine_.mark_source_failure(false, SourceHealth::Failed, "wifi_unavailable");
    return;
  }
  const bool confirmed_due =
      !poll_flight_.confirmed_in_flight() && due(now_ms, next_confirmed_poll_ms_);
  const bool projection_due =
      !poll_flight_.projection_in_flight() && due(now_ms, next_projection_poll_ms_);
  if ((confirmed_due || projection_due) &&
      !submit_network_request(projection_due, confirmed_due, false)) {
    // Queue saturation is bounded. Delay the next enqueue attempt without
    // pretending that either source poll completed.
    if (confirmed_due)
      next_confirmed_poll_ms_ = now_ms + 1000U;
    if (projection_due)
      next_projection_poll_ms_ = now_ms + 1000U;
  }
  state_engine_.refresh_freshness(
      static_cast<std::uint64_t>(active_config_.mempool.projection_poll_seconds) * 3000ULL,
      static_cast<std::uint64_t>(active_config_.mempool.tip_poll_seconds) * 3000ULL);
  if (static_cast<std::uint32_t>(now_ms - last_metrics_ms_) >= kMetricsIntervalMs) {
    const BlockClockState& snapshot = state_engine_.snapshot();
    diag::RuntimeMetrics metrics{};
    metrics.state_sequence = snapshot.sequence;
    const std::uint64_t monotonic_now = clock_.now().value;
    metrics.candidate_age_ms = static_cast<std::uint32_t>(
        monotonic_now >= snapshot.candidate.received_at.value
            ? std::min<std::uint64_t>(monotonic_now - snapshot.candidate.received_at.value,
                                      0xffffffffULL)
            : 0U);
    metrics.confirmed_age_ms = static_cast<std::uint32_t>(
        monotonic_now >= snapshot.confirmed.received_at.value
            ? std::min<std::uint64_t>(monotonic_now - snapshot.confirmed.received_at.value,
                                      0xffffffffULL)
            : 0U);
    metrics.queue_depth = static_cast<std::uint32_t>(uxQueueMessagesWaiting(command_queue_));
    metrics.dropped_coalescible_updates = dropped_coalescible_updates_;
    metrics.last_payload_bytes = last_payload_bytes_;
    metrics.main_stack_high_water_words =
        static_cast<std::uint32_t>(uxTaskGetStackHighWaterMark(nullptr));
    metrics.network_stack_high_water_words =
        network_task_handle_ == nullptr
            ? 0U
            : static_cast<std::uint32_t>(uxTaskGetStackHighWaterMark(network_task_handle_));
    diagnostics_.print_runtime_metrics(metrics);
    last_metrics_ms_ = now_ms;
  }
}

void DeviceApplication::enter_provisioning() {
  // Remove work that has not started and invalidate any command already owned
  // by the network task. A late old-config result then cannot mutate state,
  // the trusted clock, or NVS while a staged probe is active.
  runtime_gate_.invalidate();
  static_cast<void>(network_cancellation_generation_.fetch_add(1U));
  if (command_queue_ != nullptr) {
    static_cast<void>(xQueueReset(command_queue_));
  }
  poll_flight_.reset();
  wifi_.stop();
  char ssid[32]{};
  char password[20]{};
  board_.make_setup_ssid(ssid, sizeof(ssid));
  if (!board_.make_setup_password(password, sizeof(password)) || !portal_.begin(ssid, password)) {
    diagnostics_.log(diag::Severity::Error, "provisioning", "setup_ap_start_failed");
    mode_ = Mode::Fatal;
    std::memset(password, 0, sizeof(password));
    return;
  }
  board_.show_setup_credentials(ssid, password);
  std::memset(password, 0, sizeof(password));
  probe_phase_ = ProbePhase::Idle;
  probe_gate_.invalidate();
  probe_report_ = {};
  mode_ = Mode::Provisioning;
}

void DeviceApplication::publish_connection(SourceHealth work, SourceHealth chain,
                                           ConnectionStage stage, const char* error_category) {
  ConnectionSummary connection;
  connection.stage = stage;
  connection.wifi_connected = wifi_.connected();
  static_cast<void>(connection.error_category.set(error_category));
  SourceSummary sources;
  sources.work = work;
  sources.chain = chain;
  sources.events = active_config_.advanced.event == config::SourceKind::MempoolPoolAttribution
                       ? SourceHealth::Healthy
                       : SourceHealth::Disabled;
  static_cast<void>(sources.work_name.set(
      config::is_mempool_space_url(active_config_.mempool.base_url) ? "mempool.space projection"
                                                                    : "compatible API projection"));
  static_cast<void>(sources.chain_name.set("mempool-compatible blocks"));
  static_cast<void>(state_engine_.publish_connection(connection, sources));
}

bool DeviceApplication::publish_projection(const net::DeviceProjectedBlock& projected,
                                           std::uint64_t order) {
  const BlockClockState& snapshot = state_engine_.snapshot();
  const ConfirmedBlock* tip = snapshot.confirmed.valid ? &snapshot.confirmed : nullptr;
  const auto normalized = net::normalize_mempool_projection(
      projected, tip,
      config::is_mempool_space_url(active_config_.mempool.base_url) ? "mempool.space"
                                                                    : "compatible API");
  if (!normalized) {
    return false;
  }
  return state_engine_.publish_candidate(order, normalized.value()).ok();
}

bool DeviceApplication::publish_confirmed(const net::DeviceConfirmedBlock& confirmed,
                                          std::uint64_t order) {
  const auto normalized = net::normalize_mempool_confirmed(confirmed);
  if (!normalized) {
    state_engine_.mark_source_failure(false, SourceHealth::Failed, "normalization_failed");
    return false;
  }
  const ConfirmedBlock& block = normalized.value();
  const auto published = state_engine_.publish_confirmed(order, block);
  if (!published)
    return false;
  if (active_config_.mempool.expected_pool_slug[0] == '\0') {
    static_cast<void>(state_engine_.clear_origin_for_active_tip(block.hash));
    return true;
  }
  MempoolPoolAttributionDetector detector(std::string(active_config_.mempool.expected_pool_slug));
  const OriginAssessment assessment = detector.evaluate(block);
  if (assessment.valid) {
    static_cast<void>(state_engine_.publish_origin(assessment));
  } else {
    static_cast<void>(state_engine_.clear_origin_for_active_tip(block.hash));
  }
  return true;
}

void DeviceApplication::print_serial_state(bool force) {
  const BlockClockState& snapshot = state_engine_.snapshot();
  if (!force && snapshot.sequence == last_printed_sequence_)
    return;
  last_printed_sequence_ = snapshot.sequence;

  Serial.print("CHAIN WATCHER | ");
  Serial.print(candidate_source_label(snapshot.candidate).data());
  if (snapshot.candidate.height) {
    Serial.printf(" height=%lu", static_cast<unsigned long>(snapshot.candidate.height->value));
  }
  if (snapshot.candidate.transaction_count) {
    Serial.printf(" tx=%lu",
                  static_cast<unsigned long>(snapshot.candidate.transaction_count->value));
  }
  if (snapshot.candidate.median_fee_rate) {
    const std::uint64_t milli = snapshot.candidate.median_fee_rate->milli_sats_per_vbyte;
    Serial.printf(" median=%llu.%01llu_sat/vB", static_cast<unsigned long long>(milli / 1000ULL),
                  static_cast<unsigned long long>((milli % 1000ULL) / 100ULL));
  }
  switch (snapshot.candidate.freshness) {
  case Freshness::Missing:
    Serial.print(" MISSING");
    break;
  case Freshness::Fresh:
    Serial.print(" FRESH");
    break;
  case Freshness::Stale:
    Serial.print(" STALE");
    break;
  }
  Serial.print(" || CONFIRMED");
  if (snapshot.confirmed.valid) {
    Serial.printf(" height=%lu tx=%lu", static_cast<unsigned long>(snapshot.confirmed.height.value),
                  static_cast<unsigned long>(snapshot.confirmed.transaction_count
                                                 ? snapshot.confirmed.transaction_count->value
                                                 : 0U));
    switch (snapshot.confirmed.freshness) {
    case Freshness::Missing:
      Serial.print(" MISSING");
      break;
    case Freshness::Fresh:
      Serial.print(" FRESH");
      break;
    case Freshness::Stale:
      Serial.print(" STALE");
      break;
    }
  } else {
    Serial.print(" missing");
  }
  if (snapshot.origin.valid && snapshot.confirmed.valid &&
      snapshot.origin.block_hash == snapshot.confirmed.hash) {
    Serial.print(" | THIRD-PARTY ATTRIBUTION=");
    Serial.write(reinterpret_cast<const std::uint8_t*>(snapshot.origin.identity.view().data()),
                 snapshot.origin.identity.view().size());
  }
  if (!snapshot.connection.error_category.empty()) {
    Serial.print(" | error=");
    Serial.write(
        reinterpret_cast<const std::uint8_t*>(snapshot.connection.error_category.view().data()),
        snapshot.connection.error_category.view().size());
  }
  Serial.println();
}

void DeviceApplication::update_probe_stages_for_error(const net::DevicePollResult& result) {
  provisioning::apply_device_poll_failure(probe_report_, result.failure_stage,
                                          secure_url(staged_config_.mempool.base_url));
}

void DeviceApplication::mark_probe_passed() {
  for (provisioning::ProbeStage& stage : probe_report_.stages) {
    stage.status = provisioning::ProbeStageStatus::Passed;
  }
  if (!secure_url(staged_config_.mempool.base_url)) {
    probe_report_.stages[3].status = provisioning::ProbeStageStatus::NotApplicable;
  }
  probe_report_.status = provisioning::ProbeStatus::Passed;
  probe_report_.message = "mempool_projection_and_confirmed_capabilities_available";
  probe_phase_ = ProbePhase::Passed;
  probe_gate_.invalidate();
}

void DeviceApplication::mark_probe_failed(const char* message) {
  probe_report_.status = provisioning::ProbeStatus::Failed;
  probe_report_.message = message;
  probe_phase_ = ProbePhase::Failed;
  probe_gate_.invalidate();
  static_cast<void>(network_cancellation_generation_.fetch_add(1U));
}

void DeviceApplication::schedule_retry(net::DevicePollKind kind,
                                       const net::DevicePollResult& result, std::uint32_t now_ms) {
  if (kind == net::DevicePollKind::Projection) {
    projection_successes_ = 0U;
    projection_failures_ =
        static_cast<std::uint8_t>(std::min<unsigned int>(projection_failures_ + 1U, 10U));
    const net::DeviceRetryDecision retry = net::device_retry_decision(
        kind, result.error, result.http_status, projection_failures_, result.retry_after_seconds,
        active_config_.mempool.projection_poll_seconds, esp_random() % 1001U);
    next_projection_poll_ms_ = now_ms + retry.delay_ms;
  } else {
    confirmed_successes_ = 0U;
    confirmed_failures_ =
        static_cast<std::uint8_t>(std::min<unsigned int>(confirmed_failures_ + 1U, 10U));
    const net::DeviceRetryDecision retry = net::device_retry_decision(
        kind, result.error, result.http_status, confirmed_failures_, result.retry_after_seconds,
        active_config_.mempool.tip_poll_seconds, esp_random() % 1001U);
    next_confirmed_poll_ms_ = now_ms + retry.delay_ms;
  }
}

} // namespace chainwatcher::app
