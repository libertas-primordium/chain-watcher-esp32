#include "chainwatcher/provisioning/provisioning_portal.hpp"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <WiFi.h>
#include <esp_system.h>
#include <lwip/sockets.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <string_view>

#include "build_info.hpp"
#include "chainwatcher/config/tls_clock.hpp"
#include "chainwatcher/net/array_object_framer.hpp"
#include "portal_assets.hpp"

namespace chainwatcher::provisioning {
namespace {

const IPAddress kPortalAddress(192, 168, 4, 1);
const IPAddress kPortalGateway(192, 168, 4, 1);
const IPAddress kPortalNetmask(255, 255, 255, 0);
constexpr std::uint32_t kPortalWriteTotalTimeoutMs = 3000U;
constexpr std::uint32_t kPortalWriteInactivityTimeoutMs = 1000U;

bool write_portal_bytes(WiFiClient& client, const char* data, const std::size_t size) {
  const int descriptor = client.fd();
  if (descriptor < 0 || data == nullptr) {
    return false;
  }
  const std::uint32_t started = millis();
  std::uint32_t last_progress = started;
  std::size_t written = 0U;
  while (written < size) {
    const std::uint32_t now = millis();
    const std::uint32_t total_elapsed = static_cast<std::uint32_t>(now - started);
    const std::uint32_t inactive = static_cast<std::uint32_t>(now - last_progress);
    if (total_elapsed >= kPortalWriteTotalTimeoutMs ||
        inactive >= kPortalWriteInactivityTimeoutMs) {
      return false;
    }
    const std::uint32_t wait_ms = std::min(kPortalWriteTotalTimeoutMs - total_elapsed,
                                           kPortalWriteInactivityTimeoutMs - inactive);
    fd_set writable;
    FD_ZERO(&writable);
    FD_SET(descriptor, &writable);
    timeval timeout{
        static_cast<time_t>(wait_ms / 1000U),
        static_cast<suseconds_t>((wait_ms % 1000U) * 1000U),
    };
    const int selected = select(descriptor + 1, nullptr, &writable, nullptr, &timeout);
    if (selected == 0) {
      return false;
    }
    if (selected < 0) {
      if (errno == EINTR) {
        continue;
      }
      return false;
    }
    const int sent = send(descriptor, data + written, size - written, MSG_DONTWAIT);
    if (sent > 0) {
      written += static_cast<std::size_t>(sent);
      last_progress = millis();
    } else if (sent < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
      return false;
    }
  }
  return true;
}

template <std::size_t N>
bool copy_json_string(JsonVariantConst value, char (&destination)[N], bool required) {
  if (!value.is<const char*>())
    return !required && value.isNull();
  const char* source = value.as<const char*>();
  if (source == nullptr)
    return false;
  const std::size_t length = std::strlen(source);
  if (length >= N)
    return false;
  std::memcpy(destination, source, length + 1U);
  return true;
}

template <std::size_t N>
bool has_only_keys(JsonObjectConst object, const char* const (&allowed)[N]) {
  for (JsonPairConst pair : object) {
    const char* key = pair.key().c_str();
    bool found = false;
    for (const char* candidate : allowed) {
      if (std::strcmp(key, candidate) == 0) {
        found = true;
        break;
      }
    }
    if (!found)
      return false;
  }
  return true;
}

bool parse_network(const char* value, config::BitcoinNetwork& output) {
  if (value == nullptr)
    return false;
  if (std::strcmp(value, "mainnet") == 0) {
    output = config::BitcoinNetwork::Mainnet;
  } else if (std::strcmp(value, "testnet") == 0) {
    output = config::BitcoinNetwork::Testnet;
  } else if (std::strcmp(value, "testnet4") == 0) {
    output = config::BitcoinNetwork::Testnet4;
  } else if (std::strcmp(value, "signet") == 0) {
    output = config::BitcoinNetwork::Signet;
  } else {
    return false;
  }
  return true;
}

bool parse_preset(const char* value, config::Preset& output) {
  if (value == nullptr)
    return false;
  if (std::strcmp(value, "mempool_api") == 0) {
    output = config::Preset::MempoolApi;
  } else if (std::strcmp(value, "bitcoin_rpc") == 0) {
    output = config::Preset::BitcoinRpc;
  } else if (std::strcmp(value, "mining_pool") == 0) {
    output = config::Preset::MiningPool;
  } else {
    return false;
  }
  return true;
}

bool parse_source(const char* value, config::SourceKind& output) {
  if (value == nullptr)
    return false;
  if (std::strcmp(value, "none") == 0) {
    output = config::SourceKind::None;
  } else if (std::strcmp(value, "mempool_api") == 0) {
    output = config::SourceKind::MempoolApi;
  } else if (std::strcmp(value, "bitcoin_rpc") == 0) {
    output = config::SourceKind::BitcoinRpc;
  } else if (std::strcmp(value, "stratum_v1") == 0) {
    output = config::SourceKind::StratumV1;
  } else if (std::strcmp(value, "mempool_pool_attribution") == 0) {
    output = config::SourceKind::MempoolPoolAttribution;
  } else {
    return false;
  }
  return true;
}

bool parse_theme(const char* value, config::DisplayTheme& output) {
  if (value == nullptr)
    return false;
  if (std::strcmp(value, "dark") == 0) {
    output = config::DisplayTheme::Dark;
  } else if (std::strcmp(value, "light") == 0) {
    output = config::DisplayTheme::Light;
  } else if (std::strcmp(value, "monochrome") == 0) {
    output = config::DisplayTheme::Monochrome;
  } else {
    return false;
  }
  return true;
}

bool parse_celebration(const char* value, config::CelebrationEvidence& output) {
  if (value == nullptr)
    return false;
  static constexpr const char* kNames[] = {
      "unknown",
      "mempool_pool_attribution",
      "pool_announcement",
      "coinbase_fingerprint_match",
      "exact_stratum_job_match",
      "local_submit_accepted",
  };
  for (std::size_t index = 0U; index < std::size(kNames); ++index) {
    if (std::strcmp(value, kNames[index]) == 0) {
      output = static_cast<config::CelebrationEvidence>(index);
      return true;
    }
  }
  return false;
}

bool parse_diagnostics(const char* value, config::DiagnosticsLevel& output) {
  if (value == nullptr)
    return false;
  if (std::strcmp(value, "error") == 0) {
    output = config::DiagnosticsLevel::Error;
  } else if (std::strcmp(value, "info") == 0) {
    output = config::DiagnosticsLevel::Info;
  } else if (std::strcmp(value, "debug") == 0) {
    output = config::DiagnosticsLevel::Debug;
  } else {
    return false;
  }
  return true;
}

const char* validation_code_name(config::ValidationCode code) {
  switch (code) {
  case config::ValidationCode::Ok:
    return "ok";
  case config::ValidationCode::UnsupportedSchema:
    return "unsupported_schema";
  case config::ValidationCode::InvalidFriendlyName:
    return "invalid_friendly_name";
  case config::ValidationCode::InvalidWifi:
    return "invalid_wifi";
  case config::ValidationCode::UnsupportedInPrototype:
    return "unsupported_in_prototype";
  case config::ValidationCode::InvalidSourceComposition:
    return "invalid_source_composition";
  case config::ValidationCode::InvalidUrl:
    return "invalid_url";
  case config::ValidationCode::CredentialsInUrl:
    return "credentials_in_url";
  case config::ValidationCode::InsecureTransportNotAcknowledged:
    return "insecure_transport_not_acknowledged";
  case config::ValidationCode::UntrustedHttpHost:
    return "untrusted_http_host";
  case config::ValidationCode::PublicServiceNotAcknowledged:
    return "public_service_not_acknowledged";
  case config::ValidationCode::PublicProviderMismatch:
    return "public_provider_mismatch";
  case config::ValidationCode::InvalidInterval:
    return "invalid_interval";
  case config::ValidationCode::InvalidPoolSlug:
    return "invalid_pool_slug";
  case config::ValidationCode::InvalidDisplaySetting:
    return "invalid_display_setting";
  case config::ValidationCode::InvalidTlsClock:
    return "invalid_tls_clock";
  case config::ValidationCode::UnexpectedField:
    return "unexpected_field";
  }
  return "invalid_configuration";
}

const char* status_text(int status) {
  switch (status) {
  case 200:
    return "200 OK";
  case 202:
    return "202 Accepted";
  case 302:
    return "302 Found";
  case 400:
    return "400 Bad Request";
  case 403:
    return "403 Forbidden";
  case 404:
    return "404 Not Found";
  case 405:
    return "405 Method Not Allowed";
  case 408:
    return "408 Request Timeout";
  case 409:
    return "409 Conflict";
  case 411:
    return "411 Length Required";
  case 413:
    return "413 Payload Too Large";
  case 415:
    return "415 Unsupported Media Type";
  case 422:
    return "422 Unprocessable Content";
  case 429:
    return "429 Too Many Requests";
  case 431:
    return "431 Request Header Fields Too Large";
  case 505:
    return "505 HTTP Version Not Supported";
  default:
    return "500 Internal Server Error";
  }
}

} // namespace

ProvisioningPortal::ProvisioningPortal(IProvisioningDelegate& delegate) : delegate_(delegate) {}

bool ProvisioningPortal::begin(const char* ssid, const char* password) {
  if (active_ || ssid == nullptr || password == nullptr || std::strlen(password) < 8U) {
    return false;
  }
  WiFi.mode(WIFI_AP_STA);
  if (!WiFi.softAPConfig(kPortalAddress, kPortalGateway, kPortalNetmask) ||
      !WiFi.softAP(ssid, password, 1, false, 4)) {
    return false;
  }
  std::snprintf(allowed_host_, sizeof(allowed_host_), "%s", WiFi.softAPIP().toString().c_str());
  make_csrf_token();
  server_.begin();
  server_.setNoDelay(true);
  if (!server_) {
    WiFi.softAPdisconnect(true);
    return false;
  }
  dns_.setErrorReplyCode(DNSReplyCode::NoError);
  if (!dns_.start(53U, "*", WiFi.softAPIP())) {
    server_.end();
    WiFi.softAPdisconnect(true);
    return false;
  }
  reset_client();
  active_ = true;
  return true;
}

void ProvisioningPortal::handle() {
  if (!active_)
    return;
  dns_.processNextRequest();
  const std::uint32_t now = millis();
  if (read_state_ == ReadState::Idle) {
    accept_client(now);
  }
  if (read_state_ != ReadState::Idle) {
    read_client(now);
  }
}

void ProvisioningPortal::stop() {
  if (!active_)
    return;
  reset_client();
  dns_.stop();
  server_.end();
  WiFi.softAPdisconnect(true);
  std::memset(csrf_token_, 0, sizeof(csrf_token_));
  active_ = false;
}

void ProvisioningPortal::accept_client(std::uint32_t now_ms) {
  WiFiClient incoming = server_.available();
  if (!incoming)
    return;
  client_ = incoming;
  client_.setNoDelay(true);
  request_ = {};
  header_size_ = 0U;
  body_size_ = 0U;
  header_buffer_[0] = '\0';
  body_buffer_[0] = '\0';
  request_started_ms_ = now_ms;
  last_progress_ms_ = now_ms;
  read_state_ = ReadState::Headers;
}

void ProvisioningPortal::read_client(std::uint32_t now_ms) {
  std::size_t budget = 512U;
  while (budget-- > 0U && client_.available() > 0) {
    const int input = client_.read();
    if (input < 0)
      break;
    last_progress_ms_ = now_ms;
    const char byte = static_cast<char>(input);
    if (read_state_ == ReadState::Headers) {
      if (header_size_ >= kPortalHeaderLimitBytes) {
        send_error(431, "headers_too_large", "request headers exceed the setup limit");
        reset_client();
        return;
      }
      header_buffer_[header_size_++] = byte;
      header_buffer_[header_size_] = '\0';
      if (header_size_ >= 4U &&
          std::memcmp(header_buffer_ + header_size_ - 4U, "\r\n\r\n", 4U) == 0) {
        const PortalHeaderError parsed =
            parse_portal_request_headers(std::string_view(header_buffer_, header_size_), request_);
        if (parsed != PortalHeaderError::None) {
          switch (parsed) {
          case PortalHeaderError::HeaderTooLarge:
          case PortalHeaderError::TooManyHeaders:
            send_error(431, "headers_too_large", "request headers exceed the setup limit");
            break;
          case PortalHeaderError::UnsupportedVersion:
            send_error(505, "http_version_rejected", "setup requires HTTP/1.1");
            break;
          case PortalHeaderError::LengthRequired:
            send_error(411, "content_length_required", "POST requires Content-Length");
            break;
          case PortalHeaderError::BodyTooLarge:
            send_error(413, "body_too_large", "request body exceeds the setup limit");
            break;
          case PortalHeaderError::DuplicateHeader:
          case PortalHeaderError::TransferEncodingRejected:
          case PortalHeaderError::Malformed:
          case PortalHeaderError::None:
            send_error(400, "malformed_request", "request framing or headers were rejected");
            break;
          }
          reset_client();
          return;
        }
        if (request_.content_length == 0U) {
          dispatch_request();
          reset_client();
          return;
        }
        read_state_ = ReadState::Body;
      }
    } else if (read_state_ == ReadState::Body) {
      if (body_size_ >= request_.content_length || body_size_ >= kPortalBodyLimitBytes ||
          byte == '\0') {
        send_error(400, "malformed_request", "request body framing was rejected");
        reset_client();
        return;
      }
      body_buffer_[body_size_++] = byte;
      if (body_size_ == request_.content_length) {
        body_buffer_[body_size_] = '\0';
        dispatch_request();
        std::memset(body_buffer_, 0, body_size_);
        reset_client();
        return;
      }
    }
  }

  if ((!client_.connected() && client_.available() == 0) ||
      static_cast<std::uint32_t>(now_ms - last_progress_ms_) >= kRequestInactivityTimeoutMs ||
      static_cast<std::uint32_t>(now_ms - request_started_ms_) >= kRequestTotalTimeoutMs) {
    if (client_.connected()) {
      send_error(408, "request_timeout", "setup request was incomplete");
    }
    reset_client();
  }
}

void ProvisioningPortal::dispatch_request() {
  const bool get = request_.method == PortalHttpMethod::Get;
  const bool post = request_.method == PortalHttpMethod::Post;
  const char* uri = request_.uri.data();
  const PortalHostPolicy host_policy =
      classify_portal_host(request_.method, uri, valid_host(request_.host.data()));
  if (host_policy == PortalHostPolicy::RedirectToFixedPortal) {
    send_fixed_portal_redirect();
  } else if (host_policy == PortalHostPolicy::Reject) {
    send_error(403, "host_rejected", "request host was rejected");
  } else if (request_.method == PortalHttpMethod::Unsupported) {
    send_error(405, "method_not_allowed", "only GET and POST are supported");
  } else if (std::strcmp(uri, "/") == 0 && get) {
    send_asset("text/html; charset=utf-8", generated::kPortalHtml);
  } else if (std::strcmp(uri, "/styles.css") == 0 && get) {
    send_asset("text/css; charset=utf-8", generated::kPortalCss);
  } else if (std::strcmp(uri, "/app.js") == 0 && get) {
    send_asset("application/javascript; charset=utf-8", generated::kPortalJs);
  } else if (std::strcmp(uri, "/api/session") == 0 && get) {
    handle_session();
  } else if (std::strcmp(uri, "/api/config") == 0 && get) {
    handle_config();
  } else if (std::strcmp(uri, "/api/probe") == 0 && post) {
    handle_probe();
  } else if (std::strcmp(uri, "/api/probe/status") == 0 && get) {
    handle_probe_status();
  } else if (std::strcmp(uri, "/api/promote") == 0 && post) {
    handle_promote();
  } else if (std::strcmp(uri, "/api/session") == 0 || std::strcmp(uri, "/api/config") == 0 ||
             std::strcmp(uri, "/api/probe") == 0 || std::strcmp(uri, "/api/probe/status") == 0 ||
             std::strcmp(uri, "/api/promote") == 0) {
    send_error(405, "method_not_allowed", "request method was rejected");
  } else {
    handle_not_found();
  }
}

void ProvisioningPortal::reset_client() {
  if (client_)
    client_.stop();
  if (body_size_ != 0U) {
    std::memset(body_buffer_, 0, body_size_);
  }
  request_ = {};
  header_size_ = 0U;
  body_size_ = 0U;
  request_started_ms_ = 0U;
  last_progress_ms_ = 0U;
  header_buffer_[0] = '\0';
  body_buffer_[0] = '\0';
  read_state_ = ReadState::Idle;
}

void ProvisioningPortal::send_asset(const char* content_type, const char* content) {
  send_response(200, content_type, content);
}

void ProvisioningPortal::send_json(int status, const char* body) {
  send_response(status, "application/json; charset=utf-8", body);
}

void ProvisioningPortal::send_response(int status, const char* content_type, const char* body) {
  const std::size_t length = body == nullptr ? 0U : std::strlen(body);
  std::array<char, 640U> header{};
  const int header_size =
      std::snprintf(header.data(), header.size(),
                    "HTTP/1.1 %s\r\n"
                    "Content-Type: %s\r\n"
                    "Content-Length: %u\r\n"
                    "Connection: close\r\n"
                    "Content-Security-Policy: default-src 'self'; script-src 'self'; "
                    "style-src 'self'; connect-src 'self'; img-src 'self' data:; "
                    "frame-ancestors 'none'; form-action 'self'; base-uri 'none'\r\n"
                    "X-Content-Type-Options: nosniff\r\n"
                    "X-Frame-Options: DENY\r\n"
                    "Referrer-Policy: no-referrer\r\n"
                    "Cache-Control: no-store\r\n\r\n",
                    status_text(status), content_type, static_cast<unsigned int>(length));
  if (header_size <= 0 || static_cast<std::size_t>(header_size) >= header.size() ||
      !write_portal_bytes(client_, header.data(), static_cast<std::size_t>(header_size)) ||
      (length != 0U && !write_portal_bytes(client_, body, length))) {
    client_.stop();
  }
}

void ProvisioningPortal::send_fixed_portal_redirect() {
  static constexpr char kBody[] = "Open http://192.168.4.1/ to configure Chain Watcher.";
  std::array<char, 320U> header{};
  const int header_size = std::snprintf(header.data(), header.size(),
                                        "HTTP/1.1 302 Found\r\n"
                                        "Location: http://192.168.4.1/\r\n"
                                        "Content-Type: text/plain; charset=utf-8\r\n"
                                        "Content-Length: %u\r\n"
                                        "Connection: close\r\n"
                                        "Cache-Control: no-store\r\n"
                                        "X-Content-Type-Options: nosniff\r\n"
                                        "Referrer-Policy: no-referrer\r\n\r\n",
                                        static_cast<unsigned int>(sizeof(kBody) - 1U));
  if (header_size <= 0 || static_cast<std::size_t>(header_size) >= header.size() ||
      !write_portal_bytes(client_, header.data(), static_cast<std::size_t>(header_size)) ||
      !write_portal_bytes(client_, kBody, sizeof(kBody) - 1U)) {
    client_.stop();
  }
}

void ProvisioningPortal::send_error(int status, const char* code, const char* message) {
  JsonDocument document;
  document["error"] = code;
  document["message"] = message;
  String body;
  serializeJson(document, body);
  send_json(status, body.c_str());
}

bool ProvisioningPortal::mutation_request_allowed() {
  if (request_.method != PortalHttpMethod::Post) {
    send_error(405, "method_not_allowed", "POST is required");
    return false;
  }
  if (!request_.has_content_type ||
      std::strcmp(request_.content_type.data(), "application/json") != 0) {
    send_error(415, "unsupported_media_type", "Content-Type must be application/json");
    return false;
  }
  if (!same_origin()) {
    send_error(403, "same_origin_required", "request origin was rejected");
    return false;
  }
  if (!request_.has_csrf_token || std::strcmp(request_.csrf_token.data(), csrf_token_) != 0) {
    send_error(403, "csrf_rejected", "setup session token was rejected");
    return false;
  }
  if (!request_.has_content_length || request_.content_length != body_size_ ||
      body_size_ > kPortalBodyLimitBytes) {
    send_error(413, "body_too_large", "request body exceeds the setup limit");
    return false;
  }
  const std::uint32_t now = millis();
  if (last_mutation_ms_ != 0U &&
      static_cast<std::uint32_t>(now - last_mutation_ms_) < kMutationRateLimitMs) {
    send_error(429, "rate_limited", "wait before another setup mutation");
    return false;
  }
  last_mutation_ms_ = now;
  return true;
}

bool ProvisioningPortal::same_origin() {
  if (!request_.has_host || !request_.has_origin || !valid_host(request_.host.data())) {
    return false;
  }
  char expected[104]{};
  const int written = std::snprintf(expected, sizeof(expected), "http://%s", request_.host.data());
  return written > 0 && static_cast<std::size_t>(written) < sizeof(expected) &&
         std::strcmp(request_.origin.data(), expected) == 0;
}

bool ProvisioningPortal::valid_host(const char* host) const {
  if (host == nullptr)
    return false;
  if (std::strcmp(host, allowed_host_) == 0) {
    return true;
  }
  char with_port[32]{};
  std::snprintf(with_port, sizeof(with_port), "%s:80", allowed_host_);
  return std::strcmp(host, with_port) == 0 || std::strcmp(host, "chainwatcher.local") == 0 ||
         std::strcmp(host, "chainwatcher.local:80") == 0;
}

bool ProvisioningPortal::parse_proposal(const char* body, config::DeviceConfig& output,
                                        config::ValidationResult& validation) {
  if (body == nullptr || !net::json_object_keys_are_unique(std::string_view(body), 8U, 32U)) {
    validation = {config::ValidationCode::UnexpectedField, false, false,
                  "configuration has duplicate or escaped property names"};
    return false;
  }
  JsonDocument document;
  const DeserializationError error =
      deserializeJson(document, body, DeserializationOption::NestingLimit(8));
  if (error) {
    validation = {config::ValidationCode::InvalidUrl, false, false,
                  "request JSON is malformed or truncated"};
    return false;
  }
  const JsonObjectConst root = document.as<JsonObjectConst>();
  static constexpr const char* kRootKeys[] = {
      "schemaVersion",
      "deviceFriendlyName",
      "display",
      "wifi",
      "preset",
      "advanced",
      "mempoolApi",
      "rpc",
      "stratum",
      "clockBootstrapUnixSeconds",
      "celebrationEvidenceThreshold",
      "diagnosticsLevel",
  };
  if (root.isNull() || !has_only_keys(root, kRootKeys)) {
    validation = {config::ValidationCode::UnexpectedField, false, false,
                  "configuration contains an unknown top-level field"};
    return false;
  }
  if (root.isNull() || !root["schemaVersion"].is<std::uint16_t>() ||
      root["schemaVersion"].as<std::uint16_t>() != config::kConfigurationSchemaVersion) {
    validation = {config::ValidationCode::UnsupportedSchema, false, false,
                  "schemaVersion must be 1"};
    return false;
  }

  config::DeviceConfig active = config::make_default_device_config();
  static_cast<void>(delegate_.active_configuration(active));
  output = active;
  output.schema_version = config::kConfigurationSchemaVersion;
  output.generation = 0U;

  const JsonObjectConst display = root["display"].as<JsonObjectConst>();
  static constexpr const char* kDisplayKeys[] = {"rotation", "brightness", "theme",
                                                 "reducedAnimation"};
  std::uint64_t rotation = 0U;
  std::uint64_t brightness = 0U;
  if (display.isNull() || !has_only_keys(display, kDisplayKeys) ||
      !display["rotation"].is<std::uint64_t>() || !display["brightness"].is<std::uint64_t>() ||
      !display["reducedAnimation"].is<bool>() ||
      !parse_theme(display["theme"] | nullptr, output.theme)) {
    validation = {config::ValidationCode::InvalidDisplaySetting, false, false,
                  "display fields are missing or invalid"};
    return false;
  }
  rotation = display["rotation"].as<std::uint64_t>();
  brightness = display["brightness"].as<std::uint64_t>();
  if (rotation > 65535U || brightness > 255U) {
    validation = {config::ValidationCode::InvalidDisplaySetting, false, false,
                  "display values exceed their representable range"};
    return false;
  }
  output.display_rotation_degrees = static_cast<std::uint16_t>(rotation);
  output.brightness_percent = static_cast<std::uint8_t>(brightness);
  output.reduced_animation = display["reducedAnimation"].as<bool>();

  if (!copy_json_string(root["deviceFriendlyName"], output.friendly_name, true) ||
      !parse_preset(root["preset"] | nullptr, output.preset) ||
      !parse_celebration(root["celebrationEvidenceThreshold"] | nullptr,
                         output.celebration_threshold) ||
      !parse_diagnostics(root["diagnosticsLevel"] | nullptr, output.diagnostics)) {
    validation = {config::ValidationCode::InvalidFriendlyName, false, false,
                  "required top-level configuration fields are invalid"};
    return false;
  }
  if (!root["rpc"].isNull() || !root["stratum"].isNull()) {
    validation = {config::ValidationCode::UnsupportedInPrototype, false, false,
                  "RPC and Stratum configuration are unsupported_in_prototype"};
    return false;
  }

  std::uint32_t build_epoch = 0U;
  std::uint64_t proposed_epoch = 0U;
  if (!config::parse_iso8601_utc(CHAINWATCHER_BUILD_TIMESTAMP, build_epoch) ||
      !root["clockBootstrapUnixSeconds"].is<std::uint64_t>()) {
    validation = {config::ValidationCode::InvalidTlsClock, false, false,
                  "a browser-provisioned TLS clock is required"};
    return false;
  }
  proposed_epoch = root["clockBootstrapUnixSeconds"].as<std::uint64_t>();
  if (proposed_epoch > config::kMaximumPlausibleTlsEpoch ||
      !config::is_valid_provisioned_tls_epoch(static_cast<std::uint32_t>(proposed_epoch),
                                              build_epoch)) {
    validation = {config::ValidationCode::InvalidTlsClock, false, false,
                  "browser time predates this build or is outside the safe range"};
    return false;
  }
  output.tls_clock_epoch_floor = static_cast<std::uint32_t>(proposed_epoch);

  const JsonObjectConst wifi = root["wifi"].as<JsonObjectConst>();
  static constexpr const char* kWifiKeys[] = {"ssid", "password", "networkMode", "staticIpv4"};
  char proposed_secret[config::kWifiSecretCapacity]{};
  const char* network_mode = wifi["networkMode"] | nullptr;
  if (wifi.isNull() || !has_only_keys(wifi, kWifiKeys) ||
      !copy_json_string(wifi["ssid"], output.wifi.ssid, true) ||
      !copy_json_string(wifi["password"], proposed_secret, false) || network_mode == nullptr ||
      !config::apply_blank_means_unchanged_secret(proposed_secret, active.wifi.secret,
                                                  output.wifi.secret, sizeof(output.wifi.secret))) {
    validation = {config::ValidationCode::InvalidWifi, false, false,
                  "Wi-Fi fields are missing or exceed their limits"};
    std::memset(proposed_secret, 0, sizeof(proposed_secret));
    return false;
  }
  std::memset(proposed_secret, 0, sizeof(proposed_secret));
  if (std::strcmp(network_mode, "dhcp") != 0 || !wifi["staticIpv4"].isNull()) {
    validation = {config::ValidationCode::UnsupportedInPrototype, false, false,
                  "static IPv4 configuration is schema-scaffolded but unsupported_in_prototype"};
    return false;
  }
  output.wifi.dhcp = true;

  const JsonObjectConst advanced = root["advanced"].as<JsonObjectConst>();
  static constexpr const char* kAdvancedKeys[] = {"workSource", "chainSource", "eventSource"};
  if (advanced.isNull() || !has_only_keys(advanced, kAdvancedKeys) ||
      !parse_source(advanced["workSource"] | nullptr, output.advanced.work) ||
      !parse_source(advanced["chainSource"] | nullptr, output.advanced.chain) ||
      !parse_source(advanced["eventSource"] | nullptr, output.advanced.event)) {
    validation = {config::ValidationCode::InvalidSourceComposition, false, false,
                  "advanced source composition is invalid"};
    return false;
  }

  const JsonObjectConst mempool = root["mempoolApi"].as<JsonObjectConst>();
  static constexpr const char* kMempoolKeys[] = {
      "baseUrl",
      "network",
      "transport",
      "tipPollSeconds",
      "projectionPollSeconds",
      "expectedPoolSlug",
      "trustedLanHttpAcknowledged",
      "publicServiceAcknowledged",
      "publicProvider",
  };
  const char* transport = mempool["transport"] | nullptr;
  std::uint64_t tip_interval = 0U;
  std::uint64_t projection_interval = 0U;
  if (mempool.isNull() || !has_only_keys(mempool, kMempoolKeys) ||
      !copy_json_string(mempool["baseUrl"], output.mempool.base_url, true) ||
      !parse_network(mempool["network"] | nullptr, output.mempool.network) ||
      transport == nullptr || std::strcmp(transport, "rest") != 0 ||
      !mempool["tipPollSeconds"].is<std::uint64_t>() ||
      !mempool["projectionPollSeconds"].is<std::uint64_t>() ||
      !mempool["trustedLanHttpAcknowledged"].is<bool>() ||
      !mempool["publicServiceAcknowledged"].is<bool>() || !mempool["publicProvider"].is<bool>() ||
      !copy_json_string(mempool["expectedPoolSlug"], output.mempool.expected_pool_slug, false)) {
    validation = {config::ValidationCode::InvalidUrl, false, false,
                  "mempool API fields are missing or have the wrong type"};
    return false;
  }
  tip_interval = mempool["tipPollSeconds"].as<std::uint64_t>();
  projection_interval = mempool["projectionPollSeconds"].as<std::uint64_t>();
  if (tip_interval > 65535U || projection_interval > 65535U) {
    validation = {config::ValidationCode::InvalidInterval, false, false,
                  "poll interval exceeds the representable range"};
    return false;
  }
  output.mempool.tip_poll_seconds = static_cast<std::uint16_t>(tip_interval);
  output.mempool.projection_poll_seconds = static_cast<std::uint16_t>(projection_interval);
  output.mempool.trusted_lan_http_acknowledged = mempool["trustedLanHttpAcknowledged"].as<bool>();
  output.mempool.public_service_acknowledged = mempool["publicServiceAcknowledged"].as<bool>();
  output.mempool.public_provider = mempool["publicProvider"].as<bool>();

  validation = config::validate_device_config(output);
  return validation.ok();
}

void ProvisioningPortal::handle_session() {
  JsonDocument document;
  document["csrfToken"] = csrf_token_;
  document["expires"] = "on_promotion_or_restart";
  String body;
  serializeJson(document, body);
  send_json(200, body.c_str());
}

void ProvisioningPortal::handle_config() {
  config::DeviceConfig active = config::make_default_device_config();
  const bool configured = delegate_.active_configuration(active);
  JsonDocument document;
  document["schemaVersion"] = config::kConfigurationSchemaVersion;
  document["configured"] = configured;
  document["deviceFriendlyName"] = active.friendly_name;
  document["preset"] = config::preset_name(active.preset);
  document["clockBootstrapUnixSeconds"] = active.tls_clock_epoch_floor;
  document["celebrationEvidenceThreshold"] =
      config::celebration_evidence_name(active.celebration_threshold);
  document["diagnosticsLevel"] = config::diagnostics_level_name(active.diagnostics);
  JsonObject display = document["display"].to<JsonObject>();
  display["rotation"] = active.display_rotation_degrees;
  display["brightness"] = active.brightness_percent;
  display["theme"] = config::display_theme_name(active.theme);
  display["reducedAnimation"] = active.reduced_animation;
  JsonObject wifi = document["wifi"].to<JsonObject>();
  wifi["ssid"] = active.wifi.ssid;
  wifi["hasStoredPassword"] = active.wifi.secret[0] != '\0';
  wifi["networkMode"] = "dhcp";
  JsonObject advanced = document["advanced"].to<JsonObject>();
  advanced["workSource"] = "mempool_api";
  advanced["chainSource"] = "mempool_api";
  advanced["eventSource"] = active.advanced.event == config::SourceKind::MempoolPoolAttribution
                                ? "mempool_pool_attribution"
                                : "none";
  JsonObject mempool = document["mempoolApi"].to<JsonObject>();
  mempool["baseUrl"] = active.mempool.base_url;
  mempool["network"] = config::network_name(active.mempool.network);
  mempool["tipPollSeconds"] = active.mempool.tip_poll_seconds;
  mempool["projectionPollSeconds"] = active.mempool.projection_poll_seconds;
  mempool["expectedPoolSlug"] = active.mempool.expected_pool_slug;
  mempool["trustedLanHttpAcknowledged"] = active.mempool.trusted_lan_http_acknowledged;
  mempool["publicServiceAcknowledged"] = active.mempool.public_service_acknowledged;
  mempool["publicProvider"] = active.mempool.public_provider;
  String body;
  serializeJson(document, body);
  send_json(200, body.c_str());
}

void ProvisioningPortal::handle_probe() {
  if (!mutation_request_allowed())
    return;
  config::DeviceConfig proposal{};
  config::ValidationResult validation{};
  if (!parse_proposal(body_buffer_, proposal, validation)) {
    send_error(422, validation_code_name(validation.code), validation.message);
    return;
  }
  if (!delegate_.request_probe(proposal)) {
    send_error(409, "probe_busy", "another configuration probe is active");
    return;
  }
  send_json(202, "{\"status\":\"pending\",\"message\":\"configuration probe scheduled\"}");
}

void ProvisioningPortal::handle_probe_status() {
  const ProbeReport report = delegate_.probe_report();
  JsonDocument document;
  document["status"] = probe_status_name(report.status);
  document["message"] = report.message;
  JsonArray stages = document["stages"].to<JsonArray>();
  for (const ProbeStage& stage : report.stages) {
    JsonObject item = stages.add<JsonObject>();
    item["name"] = stage.name;
    item["status"] = probe_stage_status_name(stage.status);
  }
  String body;
  serializeJson(document, body);
  send_json(200, body.c_str());
}

void ProvisioningPortal::handle_promote() {
  if (!mutation_request_allowed())
    return;
  if (std::strcmp(body_buffer_, "{}") != 0) {
    send_error(400, "invalid_request", "promote accepts only an empty JSON object");
    return;
  }
  if (!delegate_.promote_probed_configuration()) {
    send_error(409, "probe_not_passed", "a successful probe is required");
    return;
  }
  send_json(200, "{\"status\":\"promoted\",\"restart\":true}");
}

void ProvisioningPortal::handle_not_found() {
  if (std::strncmp(request_.uri.data(), "/api/", 5U) == 0) {
    send_error(404, "not_found", "unknown setup API route");
    return;
  }
  // Captive-portal probes receive the fixed local page directly. No caller-
  // controlled redirect destination is accepted.
  send_asset("text/html; charset=utf-8", generated::kPortalHtml);
}

void ProvisioningPortal::make_csrf_token() {
  static constexpr char kHex[] = "0123456789abcdef";
  std::uint8_t random[16]{};
  esp_fill_random(random, sizeof(random));
  for (std::size_t index = 0U; index < sizeof(random); ++index) {
    csrf_token_[index * 2U] = kHex[random[index] >> 4U];
    csrf_token_[index * 2U + 1U] = kHex[random[index] & 0x0fU];
  }
  csrf_token_[32] = '\0';
  std::memset(random, 0, sizeof(random));
}

const char* probe_status_name(ProbeStatus status) {
  switch (status) {
  case ProbeStatus::Idle:
    return "idle";
  case ProbeStatus::Pending:
    return "pending";
  case ProbeStatus::Running:
    return "running";
  case ProbeStatus::Passed:
    return "passed";
  case ProbeStatus::Failed:
    return "failed";
  }
  return "failed";
}

const char* probe_stage_status_name(ProbeStageStatus status) {
  switch (status) {
  case ProbeStageStatus::Pending:
    return "pending";
  case ProbeStageStatus::Passed:
    return "passed";
  case ProbeStageStatus::Failed:
    return "failed";
  case ProbeStageStatus::NotApplicable:
    return "not_applicable";
  }
  return "failed";
}

} // namespace chainwatcher::provisioning
