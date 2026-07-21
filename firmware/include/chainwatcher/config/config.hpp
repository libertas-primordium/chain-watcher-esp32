// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "chainwatcher/config/url.hpp"
#include "chainwatcher/model/types.hpp"

namespace chainwatcher {

constexpr std::uint32_t kConfigurationSchemaVersion = 1U;

enum class Preset : std::uint8_t { BitcoinNode, MiningPool, MempoolApi, Advanced };
enum class Network : std::uint8_t { Mainnet, Testnet, Testnet4, Signet };
enum class SourceType : std::uint8_t {
  None,
  BitcoinRpc,
  StratumV1,
  MempoolApi,
};
enum class Theme : std::uint8_t { Dark, Light, Monochrome };
enum class DiagnosticsLevel : std::uint8_t { Errors, Normal, VerboseRedacted };
enum class RpcAuthMode : std::uint8_t { None, Basic, Bearer };
enum class RpcTlsMode : std::uint8_t {
  Verified,
  CustomCa,
  TrustedLanHttp,
};

class SecretValue {
public:
  SecretValue() = default;
  explicit SecretValue(std::string value) : value_(std::move(value)) {}
  [[nodiscard]] bool empty() const {
    return value_.empty();
  }
  [[nodiscard]] std::size_t size() const {
    return value_.size();
  }
  // Boundary adapters may persist or transmit this value. It must never enter diagnostics.
  [[nodiscard]] std::string_view boundary_view() const {
    return value_;
  }
  void replace_if_nonblank(std::string_view proposed) {
    if (!proposed.empty()) {
      value_.assign(proposed);
    }
  }
  void clear() {
    std::fill(value_.begin(), value_.end(), '\0');
    value_.clear();
  }

private:
  std::string value_;
};

struct DisplayConfiguration {
  std::uint16_t rotation_degrees{0};
  std::uint8_t brightness_percent{80};
  Theme theme{Theme::Dark};
  bool reduced_animation{false};
};

struct WifiConfiguration {
  std::string ssid;
  SecretValue password;
  bool use_dhcp{true};
  std::string static_ipv4;
  std::string gateway_ipv4;
};

struct MempoolApiConfiguration {
  std::string base_url;
  Network network{Network::Mainnet};
  std::uint32_t tip_poll_seconds{15};
  std::uint32_t projection_poll_seconds{60};
  std::string expected_pool_slug;
  bool public_service_selected{false};
  bool trusted_lan_http_acknowledged{false};
  SecretValue provider_token;
};

struct RpcConfiguration {
  std::string endpoint;
  RpcAuthMode auth_mode{RpcAuthMode::None};
  std::string username;
  SecretValue password;
  RpcTlsMode tls_mode{RpcTlsMode::Verified};
  SecretValue custom_ca_pem;
  bool trusted_lan_http_acknowledged{false};
};

struct StratumConfiguration {
  std::string endpoint;
  std::string observer_worker;
  SecretValue password;
  bool tls_required{true};
  bool allow_same_origin_reconnect{true};
};

struct AdvancedComposition {
  SourceType work{SourceType::MempoolApi};
  SourceType chain{SourceType::MempoolApi};
  SourceType events{SourceType::MempoolApi};
};

struct DeviceConfiguration {
  std::uint32_t schema_version{kConfigurationSchemaVersion};
  std::uint64_t generation{0};
  std::string friendly_name{"Chain Watcher"};
  DisplayConfiguration display;
  WifiConfiguration wifi;
  Preset preset{Preset::MempoolApi};
  AdvancedComposition composition;
  MempoolApiConfiguration mempool;
  RpcConfiguration rpc;
  StratumConfiguration stratum;
  BlockOriginEvidence celebration_threshold{BlockOriginEvidence::MempoolPoolAttribution};
  DiagnosticsLevel diagnostics{DiagnosticsLevel::Normal};
};

struct ConfigurationValidation {
  ParsedUrl mempool_url;
  bool insecure_lan_transport{false};
};

[[nodiscard]] Result<ConfigurationValidation>
validate_configuration(const DeviceConfiguration& configuration);
[[nodiscard]] std::string redacted_configuration_summary(const DeviceConfiguration& configuration);
[[nodiscard]] std::uint32_t configuration_integrity(const DeviceConfiguration& configuration);
[[nodiscard]] Result<DeviceConfiguration> migrate_configuration(std::uint32_t stored_schema_version,
                                                                const DeviceConfiguration& stored);

struct StoredConfigurationSlot {
  DeviceConfiguration configuration;
  std::uint32_t integrity{0};
  bool populated{false};
};

class IConfigurationStorage {
public:
  [[nodiscard]] virtual Result<StoredConfigurationSlot> read_active() const = 0;
  [[nodiscard]] virtual Result<StoredConfigurationSlot> read_staged() const = 0;
  [[nodiscard]] virtual Result<void> write_staged(const StoredConfigurationSlot& slot) = 0;
  [[nodiscard]] virtual Result<void> promote_staged() = 0;
  [[nodiscard]] virtual Result<void> purge() = 0;
  virtual ~IConfigurationStorage() = default;
};

class InMemoryConfigurationStorage final : public IConfigurationStorage {
public:
  [[nodiscard]] Result<StoredConfigurationSlot> read_active() const override;
  [[nodiscard]] Result<StoredConfigurationSlot> read_staged() const override;
  [[nodiscard]] Result<void> write_staged(const StoredConfigurationSlot& slot) override;
  [[nodiscard]] Result<void> promote_staged() override;
  [[nodiscard]] Result<void> purge() override;
  void fail_next_promotion(bool fail) {
    fail_promotion_ = fail;
  }

private:
  StoredConfigurationSlot active_{};
  StoredConfigurationSlot staged_{};
  bool fail_promotion_{false};
};

class ConfigurationManager {
public:
  explicit ConfigurationManager(IConfigurationStorage& storage) : storage_(storage) {}
  [[nodiscard]] Result<DeviceConfiguration> load_active() const;
  [[nodiscard]] Result<void> stage(const DeviceConfiguration& proposed);
  [[nodiscard]] Result<void> promote_after_probe(bool probe_succeeded, bool safe_override);
  [[nodiscard]] Result<void> factory_reset();

private:
  IConfigurationStorage& storage_;
};

} // namespace chainwatcher
