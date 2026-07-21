#pragma once

#include <cstddef>
#include <cstdint>

#include <DNSServer.h>
#include <WiFi.h>

#include "chainwatcher/config/device_config.hpp"
#include "chainwatcher/provisioning/bounded_http_request.hpp"
#include "chainwatcher/provisioning/probe_report.hpp"

namespace chainwatcher::provisioning {

class IProvisioningDelegate {
public:
  virtual ~IProvisioningDelegate() = default;
  virtual bool active_configuration(config::DeviceConfig& output) const = 0;
  virtual bool request_probe(const config::DeviceConfig& proposal) = 0;
  virtual ProbeReport probe_report() const = 0;
  virtual bool promote_probed_configuration() = 0;
};

class ProvisioningPortal {
public:
  explicit ProvisioningPortal(IProvisioningDelegate& delegate);

  bool begin(const char* ssid, const char* password);
  void handle();
  void stop();
  bool active() const {
    return active_;
  }

private:
  static constexpr std::uint32_t kMutationRateLimitMs = 2000U;
  static constexpr std::uint32_t kRequestInactivityTimeoutMs = 3000U;
  static constexpr std::uint32_t kRequestTotalTimeoutMs = 8000U;

  enum class ReadState : std::uint8_t {
    Idle,
    Headers,
    Body,
  };

  void accept_client(std::uint32_t now_ms);
  void read_client(std::uint32_t now_ms);
  void dispatch_request();
  void reset_client();
  void send_response(int status, const char* content_type, const char* body);
  void send_fixed_portal_redirect();
  void send_asset(const char* content_type, const char* content);
  void send_json(int status, const char* body);
  void send_error(int status, const char* code, const char* message);
  bool mutation_request_allowed();
  bool same_origin();
  bool valid_host(const char* host) const;
  bool parse_proposal(const char* body, config::DeviceConfig& output,
                      config::ValidationResult& validation);
  void handle_session();
  void handle_config();
  void handle_probe();
  void handle_probe_status();
  void handle_promote();
  void handle_not_found();
  void make_csrf_token();

  IProvisioningDelegate& delegate_;
  DNSServer dns_{};
  WiFiServer server_{80, 2U};
  WiFiClient client_{};
  PortalRequestHeaders request_{};
  char header_buffer_[kPortalHeaderLimitBytes + 1U]{};
  char body_buffer_[kPortalBodyLimitBytes + 1U]{};
  std::size_t header_size_{0U};
  std::size_t body_size_{0U};
  std::uint32_t request_started_ms_{0U};
  std::uint32_t last_progress_ms_{0U};
  ReadState read_state_{ReadState::Idle};
  char csrf_token_[33]{};
  char allowed_host_[24]{"192.168.4.1"};
  bool active_{false};
  std::uint32_t last_mutation_ms_{0U};
};

const char* probe_status_name(ProbeStatus status);
const char* probe_stage_status_name(ProbeStageStatus status);

} // namespace chainwatcher::provisioning
