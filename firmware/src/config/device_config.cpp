#include "chainwatcher/config/device_config.hpp"

#include <cctype>
#include <cstring>

#include "chainwatcher/config/tls_clock.hpp"

namespace chainwatcher::config {
namespace {

template <std::size_t N> void copy_literal(char (&destination)[N], const char* source) {
  std::strncpy(destination, source, N - 1U);
  destination[N - 1U] = '\0';
}

bool is_bounded_string(const char* value, std::size_t capacity) {
  return value != nullptr && std::memchr(value, '\0', capacity) != nullptr;
}

bool is_safe_display_text(const char* value, std::size_t capacity, bool allow_empty) {
  if (!is_bounded_string(value, capacity)) {
    return false;
  }
  if (!allow_empty && value[0] == '\0') {
    return false;
  }
  for (const unsigned char* cursor = reinterpret_cast<const unsigned char*>(value); *cursor != '\0';
       ++cursor) {
    if (*cursor < 0x20U || *cursor == 0x7fU) {
      return false;
    }
  }
  return true;
}

char ascii_lower(char value) {
  if (value >= 'A' && value <= 'Z') {
    return static_cast<char>(value + ('a' - 'A'));
  }
  return value;
}

bool starts_with_case_insensitive(const char* value, const char* prefix) {
  while (*prefix != '\0') {
    if (*value == '\0' || ascii_lower(*value) != ascii_lower(*prefix)) {
      return false;
    }
    ++value;
    ++prefix;
  }
  return true;
}

bool equals_case_insensitive(const char* begin, std::size_t length, const char* expected) {
  const std::size_t expected_length = std::strlen(expected);
  if (length != expected_length) {
    return false;
  }
  for (std::size_t index = 0U; index < length; ++index) {
    if (ascii_lower(begin[index]) != ascii_lower(expected[index])) {
      return false;
    }
  }
  return true;
}

bool ends_with_case_insensitive(const char* begin, std::size_t length, const char* suffix) {
  const std::size_t suffix_length = std::strlen(suffix);
  return length >= suffix_length &&
         equals_case_insensitive(begin + (length - suffix_length), suffix_length, suffix);
}

bool parse_private_ipv4(const char* begin, std::size_t length) {
  std::uint16_t parts[4]{};
  std::size_t part_index = 0U;
  std::size_t position = 0U;
  while (position < length && part_index < 4U) {
    const std::size_t part_start = position;
    std::uint16_t value = 0U;
    while (position < length && begin[position] != '.') {
      const char byte = begin[position];
      if (byte < '0' || byte > '9' || position - part_start >= 3U) {
        return false;
      }
      value = static_cast<std::uint16_t>(value * 10U + static_cast<std::uint16_t>(byte - '0'));
      if (value > 255U)
        return false;
      ++position;
    }
    if (position == part_start)
      return false;
    parts[part_index++] = value;
    if (position < length) {
      ++position;
      if (position == length)
        return false;
    }
  }
  if (part_index != 4U || position != length)
    return false;
  return parts[0] == 10U || parts[0] == 127U || (parts[0] == 169U && parts[1] == 254U) ||
         (parts[0] == 172U && parts[1] >= 16U && parts[1] <= 31U) ||
         (parts[0] == 192U && parts[1] == 168U);
}

bool is_ascii_digit_range(const char* begin, const char* end) {
  if (begin == end) {
    return false;
  }
  std::uint32_t port = 0U;
  for (const char* cursor = begin; cursor != end; ++cursor) {
    if (*cursor < '0' || *cursor > '9') {
      return false;
    }
    port = (port * 10U) + static_cast<std::uint32_t>(*cursor - '0');
    if (port > 65535U) {
      return false;
    }
  }
  return port != 0U;
}

struct ParsedUrl {
  bool valid{false};
  bool https{false};
  bool has_credentials{false};
  const char* host_begin{nullptr};
  std::size_t host_length{0U};
};

ParsedUrl parse_base_url(const char* url) {
  ParsedUrl parsed{};
  if (!is_bounded_string(url, kBaseUrlCapacity)) {
    return parsed;
  }

  const char* authority = nullptr;
  if (starts_with_case_insensitive(url, "https://")) {
    parsed.https = true;
    authority = url + 8;
  } else if (starts_with_case_insensitive(url, "http://")) {
    parsed.https = false;
    authority = url + 7;
  } else {
    return parsed;
  }

  if (*authority == '\0') {
    return parsed;
  }
  const char* authority_end = authority;
  while (*authority_end != '\0' && *authority_end != '/') {
    const unsigned char byte = static_cast<unsigned char>(*authority_end);
    if (byte <= 0x20U || byte == 0x7fU || *authority_end == '?' || *authority_end == '#') {
      return parsed;
    }
    if (*authority_end == '@') {
      parsed.has_credentials = true;
    }
    ++authority_end;
  }
  if (parsed.has_credentials || authority == authority_end) {
    return parsed;
  }

  const char* host_begin = authority;
  const char* host_end = nullptr;
  if (*host_begin == '[') {
    const char* close = host_begin + 1;
    bool saw_colon = false;
    while (close != authority_end && *close != ']') {
      const char value = *close;
      const bool valid_ipv6_character =
          std::isxdigit(static_cast<unsigned char>(value)) != 0 || value == ':' || value == '.';
      if (!valid_ipv6_character) {
        return parsed;
      }
      saw_colon = saw_colon || value == ':';
      ++close;
    }
    if (close == authority_end || !saw_colon || close == host_begin + 1) {
      return parsed;
    }
    host_begin += 1;
    host_end = close;
    ++close;
    if (close != authority_end) {
      if (*close != ':' || !is_ascii_digit_range(close + 1, authority_end)) {
        return parsed;
      }
    }
  } else {
    const char* colon = authority_end;
    for (const char* cursor = authority; cursor != authority_end; ++cursor) {
      if (*cursor == ':') {
        colon = cursor;
        break;
      }
      const unsigned char byte = static_cast<unsigned char>(*cursor);
      if (!(std::isalnum(byte) != 0 || *cursor == '.' || *cursor == '-')) {
        return parsed;
      }
    }
    if (colon == authority) {
      return parsed;
    }
    if (colon != authority_end && !is_ascii_digit_range(colon + 1, authority_end)) {
      return parsed;
    }
    host_end = colon;
  }

  const char* path = authority_end;
  while (*path != '\0') {
    const unsigned char byte = static_cast<unsigned char>(*path);
    if (byte <= 0x20U || byte == 0x7fU || *path == '?' || *path == '#') {
      return parsed;
    }
    ++path;
  }

  parsed.valid = true;
  parsed.host_begin = host_begin;
  parsed.host_length = static_cast<std::size_t>(host_end - host_begin);
  return parsed;
}

bool is_trusted_lan_host(const ParsedUrl& parsed) {
  if (parsed.host_begin == nullptr || parsed.host_length == 0U)
    return false;
  if (equals_case_insensitive(parsed.host_begin, parsed.host_length, "localhost") ||
      ends_with_case_insensitive(parsed.host_begin, parsed.host_length, ".lan") ||
      ends_with_case_insensitive(parsed.host_begin, parsed.host_length, ".local") ||
      parse_private_ipv4(parsed.host_begin, parsed.host_length)) {
    return true;
  }
  return (parsed.host_length == 3U && equals_case_insensitive(parsed.host_begin, 3U, "::1")) ||
         (parsed.host_length >= 2U && (equals_case_insensitive(parsed.host_begin, 2U, "fc") ||
                                       equals_case_insensitive(parsed.host_begin, 2U, "fd"))) ||
         (parsed.host_length >= 3U && (equals_case_insensitive(parsed.host_begin, 3U, "fe8") ||
                                       equals_case_insensitive(parsed.host_begin, 3U, "fe9") ||
                                       equals_case_insensitive(parsed.host_begin, 3U, "fea") ||
                                       equals_case_insensitive(parsed.host_begin, 3U, "feb")));
}

bool is_valid_pool_slug(const char* value) {
  if (!is_bounded_string(value, kPoolSlugCapacity)) {
    return false;
  }
  for (const unsigned char* cursor = reinterpret_cast<const unsigned char*>(value); *cursor != '\0';
       ++cursor) {
    if (!((*cursor >= 'a' && *cursor <= 'z') || (*cursor >= '0' && *cursor <= '9') ||
          *cursor == '-' || *cursor == '_' || *cursor == '.')) {
      return false;
    }
  }
  return true;
}

} // namespace

DeviceConfig make_default_device_config() {
  DeviceConfig config{};
  copy_literal(config.friendly_name, "Chain Watcher");
  return config;
}

ValidationResult validate_mempool_api_config(const MempoolApiConfig& configuration) {
  const ParsedUrl parsed = parse_base_url(configuration.base_url);
  if (parsed.has_credentials) {
    return {ValidationCode::CredentialsInUrl, false, false,
            "credentials in endpoint URLs are forbidden"};
  }
  if (!parsed.valid) {
    return {ValidationCode::InvalidUrl, false, false,
            "base URL must be a bounded HTTP(S) URL without query or fragment"};
  }
  if (!parsed.https && !configuration.trusted_lan_http_acknowledged) {
    return {ValidationCode::InsecureTransportNotAcknowledged, true, false,
            "plain HTTP requires an explicit trusted-LAN acknowledgement"};
  }
  if (!parsed.https && !is_trusted_lan_host(parsed)) {
    return {ValidationCode::UntrustedHttpHost, true, false,
            "plain HTTP is restricted to local and private hosts"};
  }

  const bool public_host =
      equals_case_insensitive(parsed.host_begin, parsed.host_length, "mempool.space");
  if (configuration.public_provider != public_host) {
    return {ValidationCode::PublicProviderMismatch, !parsed.https, public_host,
            "the public-provider selection must match mempool.space"};
  }
  if (public_host && !parsed.https) {
    return {ValidationCode::PublicProviderMismatch, true, true,
            "the public mempool.space preset requires HTTPS"};
  }
  if (public_host && !configuration.public_service_acknowledged) {
    return {ValidationCode::PublicServiceNotAcknowledged, !parsed.https, true,
            "public service contact requires explicit opt-in"};
  }
  if (configuration.tip_poll_seconds < 15U || configuration.tip_poll_seconds > 3600U ||
      configuration.projection_poll_seconds < 60U ||
      configuration.projection_poll_seconds > 3600U) {
    return {ValidationCode::InvalidInterval, !parsed.https, public_host,
            "poll interval is outside the conservative prototype range"};
  }
  if (!is_valid_pool_slug(configuration.expected_pool_slug)) {
    return {ValidationCode::InvalidPoolSlug, !parsed.https, public_host,
            "pool slug contains unsupported characters"};
  }
  return {ValidationCode::Ok, !parsed.https, public_host, "ok"};
}

ValidationResult validate_device_config(const DeviceConfig& config) {
  if (config.schema_version != kConfigurationSchemaVersion) {
    return {ValidationCode::UnsupportedSchema, false, false, "configuration schema is unsupported"};
  }
  if (!is_safe_display_text(config.friendly_name, kFriendlyNameCapacity, false)) {
    return {ValidationCode::InvalidFriendlyName, false, false,
            "device name is missing or contains control characters"};
  }
  if (!is_safe_display_text(config.wifi.ssid, kWifiSsidCapacity, false) ||
      !is_bounded_string(config.wifi.secret, kWifiSecretCapacity)) {
    return {ValidationCode::InvalidWifi, false, false,
            "Wi-Fi fields are missing or exceed their limits"};
  }
  if (config.display_rotation_degrees != 0U && config.display_rotation_degrees != 90U &&
      config.display_rotation_degrees != 180U && config.display_rotation_degrees != 270U) {
    return {ValidationCode::InvalidDisplaySetting, false, false,
            "display rotation must be 0, 90, 180, or 270 degrees"};
  }
  if (config.brightness_percent == 0U || config.brightness_percent > 100U) {
    return {ValidationCode::InvalidDisplaySetting, false, false,
            "display brightness must be between 1 and 100 percent"};
  }
  if (static_cast<std::uint8_t>(config.theme) >
          static_cast<std::uint8_t>(DisplayTheme::Monochrome) ||
      static_cast<std::uint8_t>(config.celebration_threshold) >
          static_cast<std::uint8_t>(CelebrationEvidence::LocalSubmitAccepted) ||
      static_cast<std::uint8_t>(config.diagnostics) >
          static_cast<std::uint8_t>(DiagnosticsLevel::Debug)) {
    return {ValidationCode::InvalidDisplaySetting, false, false,
            "configuration enum value is outside the schema"};
  }
  if (config.preset != Preset::MempoolApi) {
    return {ValidationCode::UnsupportedInPrototype, false, false,
            "unsupported_in_prototype: live RPC and Stratum are deferred"};
  }
  if (config.advanced.work != SourceKind::MempoolApi ||
      config.advanced.chain != SourceKind::MempoolApi ||
      (config.advanced.event != SourceKind::None &&
       config.advanced.event != SourceKind::MempoolPoolAttribution)) {
    return {ValidationCode::InvalidSourceComposition, false, false,
            "prototype accepts only mempool work and chain sources"};
  }

  const ValidationResult mempool_validation = validate_mempool_api_config(config.mempool);
  if (!mempool_validation.ok())
    return mempool_validation;
  const ParsedUrl parsed = parse_base_url(config.mempool.base_url);
  if (parsed.https && config.tls_clock_epoch_floor < kMinimumPlausibleTlsEpoch) {
    return {ValidationCode::InvalidTlsClock, false, mempool_validation.has_public_service_warning,
            "verified HTTPS requires a provisioned TLS clock floor"};
  }
  return mempool_validation;
}

bool is_mempool_space_url(const char* url) {
  const ParsedUrl parsed = parse_base_url(url);
  return parsed.valid &&
         equals_case_insensitive(parsed.host_begin, parsed.host_length, "mempool.space");
}

const char* network_path_prefix(BitcoinNetwork network) {
  switch (network) {
  case BitcoinNetwork::Mainnet:
    return "";
  case BitcoinNetwork::Testnet:
    return "/testnet";
  case BitcoinNetwork::Testnet4:
    return "/testnet4";
  case BitcoinNetwork::Signet:
    return "/signet";
  }
  return "";
}

const char* network_name(BitcoinNetwork network) {
  switch (network) {
  case BitcoinNetwork::Mainnet:
    return "mainnet";
  case BitcoinNetwork::Testnet:
    return "testnet";
  case BitcoinNetwork::Testnet4:
    return "testnet4";
  case BitcoinNetwork::Signet:
    return "signet";
  }
  return "unknown";
}

const char* preset_name(Preset preset) {
  switch (preset) {
  case Preset::MempoolApi:
    return "mempool_api";
  case Preset::BitcoinRpc:
    return "bitcoin_rpc";
  case Preset::MiningPool:
    return "mining_pool";
  }
  return "unknown";
}

const char* display_theme_name(DisplayTheme theme) {
  switch (theme) {
  case DisplayTheme::Dark:
    return "dark";
  case DisplayTheme::Light:
    return "light";
  case DisplayTheme::Monochrome:
    return "monochrome";
  }
  return "unknown";
}

const char* celebration_evidence_name(CelebrationEvidence evidence) {
  switch (evidence) {
  case CelebrationEvidence::Unknown:
    return "unknown";
  case CelebrationEvidence::MempoolPoolAttribution:
    return "mempool_pool_attribution";
  case CelebrationEvidence::PoolAnnouncement:
    return "pool_announcement";
  case CelebrationEvidence::CoinbaseFingerprintMatch:
    return "coinbase_fingerprint_match";
  case CelebrationEvidence::ExactStratumJobMatch:
    return "exact_stratum_job_match";
  case CelebrationEvidence::LocalSubmitAccepted:
    return "local_submit_accepted";
  }
  return "unknown";
}

const char* diagnostics_level_name(DiagnosticsLevel level) {
  switch (level) {
  case DiagnosticsLevel::Error:
    return "error";
  case DiagnosticsLevel::Info:
    return "info";
  case DiagnosticsLevel::Debug:
    return "debug";
  }
  return "unknown";
}

bool apply_blank_means_unchanged_secret(const char* proposed, const char* existing,
                                        char* destination, std::size_t destination_capacity) {
  if (proposed == nullptr || existing == nullptr || destination == nullptr ||
      destination_capacity == 0U) {
    return false;
  }
  const char* selected = proposed[0] == '\0' ? existing : proposed;
  const std::size_t length = std::strlen(selected);
  if (length >= destination_capacity) {
    return false;
  }
  std::memmove(destination, selected, length);
  destination[length] = '\0';
  return true;
}

} // namespace chainwatcher::config
