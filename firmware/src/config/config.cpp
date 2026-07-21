// SPDX-License-Identifier: Apache-2.0
#include "chainwatcher/config/config.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <sstream>
#include <type_traits>

namespace chainwatcher {
namespace {

[[nodiscard]] Error config_error(std::string message) {
  return Error::make(ErrorCode::InvalidConfiguration, "configuration", std::move(message));
}

void crc_byte(std::uint32_t& crc, const std::uint8_t byte) {
  crc ^= byte;
  for (std::uint8_t bit = 0; bit < 8U; ++bit) {
    crc = (crc >> 1U) ^ (0xedb88320U & (0U - (crc & 1U)));
  }
}

void crc_text(std::uint32_t& crc, const std::string_view value) {
  for (const char character : value) {
    crc_byte(crc, static_cast<std::uint8_t>(character));
  }
  crc_byte(crc, 0U);
}

template <typename Integer> void crc_integer(std::uint32_t& crc, const Integer value) {
  if constexpr (std::is_same_v<Integer, bool>) {
    crc_byte(crc, value ? 1U : 0U);
  } else {
    using Unsigned = std::make_unsigned_t<Integer>;
    const auto unsigned_value = static_cast<Unsigned>(value);
    for (std::size_t shift = 0; shift < sizeof(Integer); ++shift) {
      crc_byte(crc, static_cast<std::uint8_t>(unsigned_value >> (shift * 8U)));
    }
  }
}

[[nodiscard]] bool supported_composition(const DeviceConfiguration& configuration) {
  if (configuration.preset != Preset::MempoolApi && configuration.preset != Preset::Advanced) {
    return false;
  }
  return configuration.composition.work == SourceType::MempoolApi &&
         configuration.composition.chain == SourceType::MempoolApi &&
         (configuration.composition.events == SourceType::MempoolApi ||
          configuration.composition.events == SourceType::None);
}

[[nodiscard]] bool valid_pool_slug(const std::string_view slug) {
  if (slug.empty())
    return true;
  if (slug.size() > 48U || !(std::islower(static_cast<unsigned char>(slug.front())) != 0 ||
                             std::isdigit(static_cast<unsigned char>(slug.front())) != 0)) {
    return false;
  }
  return std::all_of(slug.begin(), slug.end(), [](const char character) {
    const auto byte = static_cast<unsigned char>(character);
    return std::islower(byte) != 0 || std::isdigit(byte) != 0 || character == '_' ||
           character == '.' || character == '-';
  });
}

[[nodiscard]] bool begins_with_https(const std::string_view value) {
  constexpr std::string_view prefix = "https://";
  if (value.size() < prefix.size())
    return false;
  for (std::size_t index = 0U; index < prefix.size(); ++index) {
    if (std::tolower(static_cast<unsigned char>(value[index])) != prefix[index]) {
      return false;
    }
  }
  return true;
}

[[nodiscard]] bool is_trusted_lan_host(const ParsedUrl& endpoint) {
  if (endpoint.bracketed_ipv6) {
    return endpoint.host == "::1" || endpoint.host.rfind("fc", 0U) == 0U ||
           endpoint.host.rfind("fd", 0U) == 0U || endpoint.host.rfind("fe8", 0U) == 0U ||
           endpoint.host.rfind("fe9", 0U) == 0U || endpoint.host.rfind("fea", 0U) == 0U ||
           endpoint.host.rfind("feb", 0U) == 0U;
  }
  if (endpoint.host == "localhost" ||
      (endpoint.host.size() > 4U && endpoint.host.substr(endpoint.host.size() - 4U) == ".lan") ||
      (endpoint.host.size() > 6U && endpoint.host.substr(endpoint.host.size() - 6U) == ".local")) {
    return true;
  }
  if (!is_valid_ipv4(endpoint.host)) {
    return false;
  }
  std::array<unsigned, 4> parts{};
  std::size_t start = 0;
  for (std::size_t index = 0; index < parts.size(); ++index) {
    const auto end = endpoint.host.find('.', start);
    const auto part =
        std::string_view(endpoint.host)
            .substr(start, end == std::string::npos ? endpoint.host.size() - start : end - start);
    const auto converted = std::from_chars(part.data(), part.data() + part.size(), parts[index]);
    if (converted.ec != std::errc{} || converted.ptr != part.data() + part.size()) {
      return false;
    }
    start = end == std::string::npos ? endpoint.host.size() : end + 1U;
  }
  return parts[0] == 10U || parts[0] == 127U || (parts[0] == 169U && parts[1] == 254U) ||
         (parts[0] == 172U && parts[1] >= 16U && parts[1] <= 31U) ||
         (parts[0] == 192U && parts[1] == 168U);
}

} // namespace

Result<ConfigurationValidation> validate_configuration(const DeviceConfiguration& configuration) {
  if (configuration.schema_version != kConfigurationSchemaVersion) {
    return Result<ConfigurationValidation>::failure(
        config_error("configuration schema is unsupported"));
  }
  if (configuration.friendly_name.empty() || configuration.friendly_name.size() > 32U) {
    return Result<ConfigurationValidation>::failure(
        config_error("friendly name must contain 1 to 32 characters"));
  }
  if (configuration.wifi.ssid.empty() || configuration.wifi.ssid.size() > 32U ||
      configuration.wifi.password.size() > 64U) {
    return Result<ConfigurationValidation>::failure(
        config_error("Wi-Fi fields exceed their allowed lengths"));
  }
  if (!configuration.wifi.use_dhcp && (!is_valid_ipv4(configuration.wifi.static_ipv4) ||
                                       !is_valid_ipv4(configuration.wifi.gateway_ipv4))) {
    return Result<ConfigurationValidation>::failure(
        config_error("static Wi-Fi configuration requires valid IPv4 address fields"));
  }
  if (configuration.display.rotation_degrees != 0U &&
      configuration.display.rotation_degrees != 90U &&
      configuration.display.rotation_degrees != 180U &&
      configuration.display.rotation_degrees != 270U) {
    return Result<ConfigurationValidation>::failure(
        config_error("display rotation must be 0, 90, 180, or 270 degrees"));
  }
  if (configuration.display.brightness_percent == 0U ||
      configuration.display.brightness_percent > 100U) {
    return Result<ConfigurationValidation>::failure(
        config_error("display brightness must be between 1 and 100 percent"));
  }
  if (!supported_composition(configuration)) {
    return Result<ConfigurationValidation>::failure(Error::make(
        ErrorCode::UnsupportedInPrototype, "configuration",
        "only the mempool API work/chain composition is operational in this prototype"));
  }
  if (configuration.mempool.tip_poll_seconds < 15U ||
      configuration.mempool.tip_poll_seconds > 3'600U ||
      configuration.mempool.projection_poll_seconds < 60U ||
      configuration.mempool.projection_poll_seconds > 3'600U) {
    return Result<ConfigurationValidation>::failure(
        config_error("poll intervals violate conservative prototype bounds"));
  }
  if (!valid_pool_slug(configuration.mempool.expected_pool_slug)) {
    return Result<ConfigurationValidation>::failure(
        config_error("expected pool slug is not a bounded lowercase slug"));
  }
  if (configuration.mempool.base_url.size() > 192U) {
    return Result<ConfigurationValidation>::failure(
        config_error("mempool API base URL exceeds 192 characters"));
  }
  const auto parsed = parse_endpoint_url(configuration.mempool.base_url, "https", "http");
  if (!parsed) {
    return Result<ConfigurationValidation>::failure(parsed.error());
  }
  if (!parsed.value().secure && !configuration.mempool.trusted_lan_http_acknowledged) {
    return Result<ConfigurationValidation>::failure(
        config_error("plain HTTP requires an explicit trusted-LAN acknowledgement"));
  }
  if (!parsed.value().secure && !is_trusted_lan_host(parsed.value())) {
    return Result<ConfigurationValidation>::failure(
        config_error("plain HTTP is restricted to local/private hosts"));
  }
  if (configuration.mempool.public_service_selected && parsed.value().host != "mempool.space") {
    return Result<ConfigurationValidation>::failure(config_error(
        "the public-service selection flag is valid only for the explicit mempool.space preset"));
  }
  if (configuration.mempool.public_service_selected && !parsed.value().secure) {
    return Result<ConfigurationValidation>::failure(
        config_error("the public mempool.space preset requires verified HTTPS"));
  }
  if (!configuration.mempool.public_service_selected && parsed.value().host == "mempool.space") {
    return Result<ConfigurationValidation>::failure(
        config_error("contacting mempool.space requires explicit public-service selection"));
  }
  ConfigurationValidation validation;
  validation.mempool_url = parsed.value();
  validation.insecure_lan_transport = !parsed.value().secure;
  return Result<ConfigurationValidation>::success(std::move(validation));
}

std::string redacted_configuration_summary(const DeviceConfiguration& configuration) {
  std::ostringstream output;
  output << "schema=" << configuration.schema_version << " generation=" << configuration.generation
         << " preset=" << static_cast<unsigned>(configuration.preset)
         << " wifi_configured=" << (!configuration.wifi.ssid.empty() ? "yes" : "no")
         << " mempool_network=" << static_cast<unsigned>(configuration.mempool.network)
         << " transport="
         << (begins_with_https(configuration.mempool.base_url) ? "https" : "trusted-lan-http")
         << " secrets=<redacted>";
  return output.str();
}

std::uint32_t configuration_integrity(const DeviceConfiguration& configuration) {
  std::uint32_t crc = 0xffffffffU;
  crc_integer(crc, configuration.schema_version);
  crc_integer(crc, configuration.generation);
  crc_text(crc, configuration.friendly_name);
  crc_integer(crc, configuration.display.rotation_degrees);
  crc_integer(crc, configuration.display.brightness_percent);
  crc_integer(crc, static_cast<std::uint8_t>(configuration.display.theme));
  crc_integer(crc, configuration.display.reduced_animation);
  crc_text(crc, configuration.wifi.ssid);
  crc_text(crc, configuration.wifi.password.boundary_view());
  crc_integer(crc, configuration.wifi.use_dhcp);
  crc_text(crc, configuration.wifi.static_ipv4);
  crc_text(crc, configuration.wifi.gateway_ipv4);
  crc_text(crc, configuration.mempool.base_url);
  crc_integer(crc, static_cast<std::uint8_t>(configuration.mempool.network));
  crc_integer(crc, configuration.mempool.tip_poll_seconds);
  crc_integer(crc, configuration.mempool.projection_poll_seconds);
  crc_text(crc, configuration.mempool.expected_pool_slug);
  crc_integer(crc, configuration.mempool.public_service_selected);
  crc_integer(crc, configuration.mempool.trusted_lan_http_acknowledged);
  crc_text(crc, configuration.mempool.provider_token.boundary_view());
  crc_text(crc, configuration.rpc.endpoint);
  crc_integer(crc, static_cast<std::uint8_t>(configuration.rpc.auth_mode));
  crc_text(crc, configuration.rpc.username);
  crc_text(crc, configuration.rpc.password.boundary_view());
  crc_integer(crc, static_cast<std::uint8_t>(configuration.rpc.tls_mode));
  crc_text(crc, configuration.rpc.custom_ca_pem.boundary_view());
  crc_integer(crc, configuration.rpc.trusted_lan_http_acknowledged);
  crc_text(crc, configuration.stratum.endpoint);
  crc_text(crc, configuration.stratum.observer_worker);
  crc_text(crc, configuration.stratum.password.boundary_view());
  crc_integer(crc, configuration.stratum.tls_required);
  crc_integer(crc, configuration.stratum.allow_same_origin_reconnect);
  crc_byte(crc, static_cast<std::uint8_t>(configuration.preset));
  crc_byte(crc, static_cast<std::uint8_t>(configuration.composition.work));
  crc_byte(crc, static_cast<std::uint8_t>(configuration.composition.chain));
  crc_byte(crc, static_cast<std::uint8_t>(configuration.composition.events));
  crc_byte(crc, static_cast<std::uint8_t>(configuration.celebration_threshold));
  crc_byte(crc, static_cast<std::uint8_t>(configuration.diagnostics));
  return ~crc;
}

Result<DeviceConfiguration> migrate_configuration(const std::uint32_t stored_schema_version,
                                                  const DeviceConfiguration& stored) {
  if (stored_schema_version == kConfigurationSchemaVersion &&
      stored.schema_version == kConfigurationSchemaVersion) {
    return Result<DeviceConfiguration>::success(stored);
  }
  return Result<DeviceConfiguration>::failure(
      Error::make(ErrorCode::Incompatible, "configuration_migration",
                  "no implicit migration path exists for this configuration schema"));
}

Result<StoredConfigurationSlot> InMemoryConfigurationStorage::read_active() const {
  return Result<StoredConfigurationSlot>::success(active_);
}

Result<StoredConfigurationSlot> InMemoryConfigurationStorage::read_staged() const {
  return Result<StoredConfigurationSlot>::success(staged_);
}

Result<void> InMemoryConfigurationStorage::write_staged(const StoredConfigurationSlot& slot) {
  staged_ = slot;
  return Result<void>::success();
}

Result<void> InMemoryConfigurationStorage::promote_staged() {
  if (fail_promotion_) {
    fail_promotion_ = false;
    return Result<void>::failure(
        Error::make(ErrorCode::Storage, "configuration", "injected promotion failure"));
  }
  if (!staged_.populated) {
    return Result<void>::failure(
        Error::make(ErrorCode::Storage, "configuration", "no staged configuration exists"));
  }
  active_ = staged_;
  staged_ = {};
  return Result<void>::success();
}

Result<void> InMemoryConfigurationStorage::purge() {
  active_ = {};
  staged_ = {};
  return Result<void>::success();
}

Result<DeviceConfiguration> ConfigurationManager::load_active() const {
  const auto active = storage_.read_active();
  if (!active) {
    return Result<DeviceConfiguration>::failure(active.error());
  }
  if (!active.value().populated) {
    return Result<DeviceConfiguration>::failure(
        Error::make(ErrorCode::Storage, "configuration", "no active configuration exists"));
  }
  if (active.value().integrity != configuration_integrity(active.value().configuration)) {
    return Result<DeviceConfiguration>::failure(
        Error::make(ErrorCode::Storage, "configuration", "active configuration integrity failed"));
  }
  const auto validated = validate_configuration(active.value().configuration);
  if (!validated) {
    return Result<DeviceConfiguration>::failure(validated.error());
  }
  return Result<DeviceConfiguration>::success(active.value().configuration);
}

Result<void> ConfigurationManager::stage(const DeviceConfiguration& proposed) {
  DeviceConfiguration merged = proposed;
  const auto active = storage_.read_active();
  if (!active) {
    return Result<void>::failure(active.error());
  }
  if (active.value().populated) {
    if (proposed.generation <= active.value().configuration.generation) {
      return Result<void>::failure(
          config_error("staged configuration generation must advance the active generation"));
    }
    if (merged.wifi.password.empty()) {
      merged.wifi.password = active.value().configuration.wifi.password;
    }
    if (merged.mempool.provider_token.empty()) {
      merged.mempool.provider_token = active.value().configuration.mempool.provider_token;
    }
    if (merged.rpc.password.empty()) {
      merged.rpc.password = active.value().configuration.rpc.password;
    }
    if (merged.rpc.custom_ca_pem.empty()) {
      merged.rpc.custom_ca_pem = active.value().configuration.rpc.custom_ca_pem;
    }
    if (merged.stratum.password.empty()) {
      merged.stratum.password = active.value().configuration.stratum.password;
    }
  }
  const auto validation = validate_configuration(merged);
  if (!validation) {
    return Result<void>::failure(validation.error());
  }
  StoredConfigurationSlot slot;
  slot.configuration = merged;
  slot.integrity = configuration_integrity(merged);
  slot.populated = true;
  return storage_.write_staged(slot);
}

Result<void> ConfigurationManager::promote_after_probe(const bool probe_succeeded,
                                                       const bool safe_override) {
  if (!probe_succeeded && !safe_override) {
    return Result<void>::failure(
        Error::make(ErrorCode::InvalidConfiguration, "probe",
                    "staged configuration was retained but not promoted after a failed probe"));
  }
  const auto staged = storage_.read_staged();
  if (!staged) {
    return Result<void>::failure(staged.error());
  }
  if (!staged.value().populated ||
      staged.value().integrity != configuration_integrity(staged.value().configuration)) {
    return Result<void>::failure(
        Error::make(ErrorCode::Storage, "configuration", "staged configuration integrity failed"));
  }
  return storage_.promote_staged();
}

Result<void> ConfigurationManager::factory_reset() {
  return storage_.purge();
}

} // namespace chainwatcher
