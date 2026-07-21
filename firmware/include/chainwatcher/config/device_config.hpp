#pragma once

#include <cstddef>
#include <cstdint>

namespace chainwatcher::config {

inline constexpr std::uint16_t kConfigurationSchemaVersion = 1U;
inline constexpr std::size_t kFriendlyNameCapacity = 33U;
inline constexpr std::size_t kWifiSsidCapacity = 33U;
inline constexpr std::size_t kWifiSecretCapacity = 65U;
inline constexpr std::size_t kBaseUrlCapacity = 193U;
inline constexpr std::size_t kPoolSlugCapacity = 49U;

enum class Preset : std::uint8_t {
  MempoolApi,
  BitcoinRpc,
  MiningPool,
};

enum class SourceKind : std::uint8_t {
  None,
  MempoolApi,
  BitcoinRpc,
  StratumV1,
  MempoolPoolAttribution,
};

enum class BitcoinNetwork : std::uint8_t {
  Mainnet,
  Testnet,
  Testnet4,
  Signet,
};

enum class DiagnosticsLevel : std::uint8_t {
  Error,
  Info,
  Debug,
};

enum class DisplayTheme : std::uint8_t {
  Dark,
  Light,
  Monochrome,
};

enum class CelebrationEvidence : std::uint8_t {
  Unknown,
  MempoolPoolAttribution,
  PoolAnnouncement,
  CoinbaseFingerprintMatch,
  ExactStratumJobMatch,
  LocalSubmitAccepted,
};

struct WifiConfig {
  char ssid[kWifiSsidCapacity]{};
  char secret[kWifiSecretCapacity]{};
  bool dhcp{true};
};

struct MempoolApiConfig {
  char base_url[kBaseUrlCapacity]{};
  BitcoinNetwork network{BitcoinNetwork::Mainnet};
  std::uint16_t tip_poll_seconds{15U};
  std::uint16_t projection_poll_seconds{60U};
  char expected_pool_slug[kPoolSlugCapacity]{};
  bool trusted_lan_http_acknowledged{false};
  bool public_service_acknowledged{false};
  bool public_provider{false};
};

struct AdvancedSources {
  SourceKind work{SourceKind::MempoolApi};
  SourceKind chain{SourceKind::MempoolApi};
  SourceKind event{SourceKind::None};
};

struct DeviceConfig {
  std::uint16_t schema_version{kConfigurationSchemaVersion};
  std::uint32_t generation{0U};
  char friendly_name[kFriendlyNameCapacity]{};
  std::uint16_t display_rotation_degrees{0U};
  std::uint8_t brightness_percent{80U};
  DisplayTheme theme{DisplayTheme::Dark};
  bool reduced_animation{false};
  WifiConfig wifi{};
  Preset preset{Preset::MempoolApi};
  AdvancedSources advanced{};
  MempoolApiConfig mempool{};
  std::uint32_t tls_clock_epoch_floor{0U};
  CelebrationEvidence celebration_threshold{CelebrationEvidence::MempoolPoolAttribution};
  DiagnosticsLevel diagnostics{DiagnosticsLevel::Info};
};

enum class ValidationCode : std::uint8_t {
  Ok,
  UnsupportedSchema,
  InvalidFriendlyName,
  InvalidWifi,
  UnsupportedInPrototype,
  InvalidSourceComposition,
  InvalidUrl,
  CredentialsInUrl,
  InsecureTransportNotAcknowledged,
  UntrustedHttpHost,
  PublicServiceNotAcknowledged,
  PublicProviderMismatch,
  InvalidInterval,
  InvalidPoolSlug,
  InvalidDisplaySetting,
  InvalidTlsClock,
  UnexpectedField,
};

struct ValidationResult {
  ValidationCode code{ValidationCode::Ok};
  bool has_trusted_lan_warning{false};
  bool has_public_service_warning{false};
  const char* message{"ok"};

  constexpr bool ok() const {
    return code == ValidationCode::Ok;
  }
};

DeviceConfig make_default_device_config();
ValidationResult validate_device_config(const DeviceConfig& config);
ValidationResult validate_mempool_api_config(const MempoolApiConfig& configuration);
bool is_mempool_space_url(const char* url);
const char* network_path_prefix(BitcoinNetwork network);
const char* network_name(BitcoinNetwork network);
const char* preset_name(Preset preset);
const char* display_theme_name(DisplayTheme theme);
const char* celebration_evidence_name(CelebrationEvidence evidence);
const char* diagnostics_level_name(DiagnosticsLevel level);

// Applies the portal's write-only secret rule. Empty input preserves the
// existing secret; a non-empty value replaces it only when it fits.
bool apply_blank_means_unchanged_secret(const char* proposed, const char* existing,
                                        char* destination, std::size_t destination_capacity);

} // namespace chainwatcher::config
