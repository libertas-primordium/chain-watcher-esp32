#include "chainwatcher/config/preferences_config_store.hpp"

#include <array>
#include <cstring>

#include "chainwatcher/config/tls_clock.hpp"

namespace chainwatcher::config {
namespace {

constexpr char kNamespace[] = "chainwatcher";
constexpr char kActiveKey[] = "active";
constexpr char kStagedKey[] = "staged";
constexpr char kPreviousKey[] = "previous";
constexpr std::uint32_t kRecordMagic = 0x31574343U; // "CCW1", little endian.
constexpr std::size_t kHeaderBytes = 16U;

class Writer {
public:
  Writer(std::uint8_t* data, std::size_t capacity) : data_(data), capacity_(capacity) {}

  bool u8(std::uint8_t value) {
    if (position_ >= capacity_)
      return false;
    data_[position_++] = value;
    return true;
  }
  bool u16(std::uint16_t value) {
    return u8(static_cast<std::uint8_t>(value & 0xffU)) &&
           u8(static_cast<std::uint8_t>((value >> 8U) & 0xffU));
  }
  bool u32(std::uint32_t value) {
    return u16(static_cast<std::uint16_t>(value & 0xffffU)) &&
           u16(static_cast<std::uint16_t>((value >> 16U) & 0xffffU));
  }
  bool boolean(bool value) {
    return u8(value ? 1U : 0U);
  }
  bool fixed_string(const char* value, std::size_t width) {
    if (value == nullptr || std::memchr(value, '\0', width) == nullptr ||
        position_ + width > capacity_) {
      return false;
    }
    std::memcpy(data_ + position_, value, width);
    position_ += width;
    return true;
  }
  std::size_t position() const {
    return position_;
  }

private:
  std::uint8_t* data_;
  std::size_t capacity_;
  std::size_t position_{0U};
};

class Reader {
public:
  Reader(const std::uint8_t* data, std::size_t size) : data_(data), size_(size) {}

  bool u8(std::uint8_t& value) {
    if (position_ >= size_)
      return false;
    value = data_[position_++];
    return true;
  }
  bool u16(std::uint16_t& value) {
    std::uint8_t low = 0U;
    std::uint8_t high = 0U;
    if (!u8(low) || !u8(high))
      return false;
    value = static_cast<std::uint16_t>(
        static_cast<std::uint16_t>(low) |
        static_cast<std::uint16_t>(static_cast<std::uint16_t>(high) << 8U));
    return true;
  }
  bool u32(std::uint32_t& value) {
    std::uint16_t low = 0U;
    std::uint16_t high = 0U;
    if (!u16(low) || !u16(high))
      return false;
    value = static_cast<std::uint32_t>(low) | (static_cast<std::uint32_t>(high) << 16U);
    return true;
  }
  bool boolean(bool& value) {
    std::uint8_t encoded = 0U;
    if (!u8(encoded) || encoded > 1U)
      return false;
    value = encoded == 1U;
    return true;
  }
  bool fixed_string(char* value, std::size_t width) {
    if (value == nullptr || position_ + width > size_)
      return false;
    std::memcpy(value, data_ + position_, width);
    position_ += width;
    return std::memchr(value, '\0', width) != nullptr;
  }
  std::size_t position() const {
    return position_;
  }

private:
  const std::uint8_t* data_;
  std::size_t size_;
  std::size_t position_{0U};
};

std::uint32_t update_crc32(std::uint32_t crc, const std::uint8_t* data, std::size_t size) {
  for (std::size_t index = 0U; index < size; ++index) {
    crc ^= data[index];
    for (std::uint8_t bit = 0U; bit < 8U; ++bit) {
      const std::uint32_t mask = static_cast<std::uint32_t>(0U - (crc & 1U));
      crc = (crc >> 1U) ^ (0xedb88320U & mask);
    }
  }
  return crc;
}

std::uint32_t record_crc(const std::uint8_t* record, std::size_t size) {
  if (size < kHeaderBytes)
    return 0U;
  std::uint32_t crc = 0xffffffffU;
  crc = update_crc32(crc, record, 12U);
  crc = update_crc32(crc, record + kHeaderBytes, size - kHeaderBytes);
  return ~crc;
}

template <typename Enum> bool read_enum(Reader& reader, Enum& output, std::uint8_t maximum) {
  std::uint8_t value = 0U;
  if (!reader.u8(value) || value > maximum)
    return false;
  output = static_cast<Enum>(value);
  return true;
}

} // namespace

PreferencesConfigStore::~PreferencesConfigStore() {
  end();
}

StoreStatus PreferencesConfigStore::begin() {
  if (open_)
    return StoreStatus::Ok;
  open_ = preferences_.begin(kNamespace, false);
  return open_ ? StoreStatus::Ok : StoreStatus::StorageError;
}

void PreferencesConfigStore::end() {
  if (open_) {
    preferences_.end();
    open_ = false;
  }
}

StoreStatus PreferencesConfigStore::load_active(DeviceConfig& output) {
  const StoreStatus active = load_record(kActiveKey, output);
  if (active == StoreStatus::Ok) {
    active_from_previous_ = false;
    return StoreStatus::Ok;
  }
  const StoreStatus previous = load_record(kPreviousKey, output);
  if (previous == StoreStatus::Ok) {
    active_from_previous_ = true;
    return StoreStatus::Ok;
  }
  active_from_previous_ = false;
  // Preserve the active-slot error because it is the primary diagnosis, except
  // when neither slot has ever existed.
  return active == StoreStatus::NotFound ? previous : active;
}

StoreStatus PreferencesConfigStore::load_staged(DeviceConfig& output) {
  return load_record(kStagedKey, output);
}

StoreStatus PreferencesConfigStore::stage(const DeviceConfig& proposed,
                                          DeviceConfig& staged_output) {
  DeviceConfig active{};
  const StoreStatus active_status = load_active(active);
  staged_output = proposed;
  staged_output.schema_version = kConfigurationSchemaVersion;
  staged_output.generation = active_status == StoreStatus::Ok ? active.generation + 1U : 1U;
  if (staged_output.generation == 0U) {
    return StoreStatus::InvalidRecord;
  }
  const ValidationResult validation = validate_device_config(staged_output);
  if (!validation.ok()) {
    return validation.code == ValidationCode::UnsupportedSchema ? StoreStatus::UnsupportedSchema
                                                                : StoreStatus::InvalidRecord;
  }
  return write_record(kStagedKey, staged_output);
}

StoreStatus PreferencesConfigStore::promote(DeviceConfig& promoted_output) {
  const StoreStatus staged_status = load_staged(promoted_output);
  if (staged_status == StoreStatus::NotFound) {
    return StoreStatus::NoStagedConfiguration;
  }
  if (staged_status != StoreStatus::Ok) {
    return staged_status;
  }

  DeviceConfig active{};
  if (load_active(active) == StoreStatus::Ok) {
    const StoreStatus backup_status = write_record(kPreviousKey, active);
    if (backup_status != StoreStatus::Ok) {
      return backup_status;
    }
  }
  const StoreStatus promote_status = write_record(kActiveKey, promoted_output);
  if (promote_status != StoreStatus::Ok) {
    return promote_status;
  }
  active_from_previous_ = false;
  return promotion_status_after_commit(discard_staged());
}

StoreStatus PreferencesConfigStore::discard_staged() {
  if (!open_ && begin() != StoreStatus::Ok)
    return StoreStatus::StorageError;
  if (!preferences_.isKey(kStagedKey))
    return StoreStatus::Ok;
  return preferences_.remove(kStagedKey) ? StoreStatus::Ok : StoreStatus::StorageError;
}

StoreStatus PreferencesConfigStore::factory_reset() {
  if (!open_ && begin() != StoreStatus::Ok)
    return StoreStatus::StorageError;
  if (!preferences_.clear())
    return StoreStatus::StorageError;
  active_from_previous_ = false;
  return StoreStatus::Ok;
}

StoreStatus PreferencesConfigStore::advance_active_tls_clock_floor(std::uint32_t epoch,
                                                                   DeviceConfig& updated_output) {
  return advance_tls_clock_floor(active_from_previous_ ? kPreviousKey : kActiveKey, epoch,
                                 updated_output);
}

StoreStatus PreferencesConfigStore::advance_staged_tls_clock_floor(std::uint32_t epoch,
                                                                   DeviceConfig& updated_output) {
  return advance_tls_clock_floor(kStagedKey, epoch, updated_output);
}

StoreStatus PreferencesConfigStore::load_record(const char* key, DeviceConfig& output) {
  if (!open_ && begin() != StoreStatus::Ok)
    return StoreStatus::StorageError;
  const std::size_t length = preferences_.getBytesLength(key);
  if (length == 0U)
    return StoreStatus::NotFound;
  if (length > kMaximumRecordBytes)
    return StoreStatus::InvalidRecord;
  std::array<std::uint8_t, kMaximumRecordBytes> record{};
  if (preferences_.getBytes(key, record.data(), length) != length) {
    return StoreStatus::StorageError;
  }
  return decode_record(record.data(), length, output);
}

StoreStatus PreferencesConfigStore::write_record(const char* key, const DeviceConfig& config) {
  if (!open_ && begin() != StoreStatus::Ok)
    return StoreStatus::StorageError;
  std::array<std::uint8_t, kMaximumRecordBytes> record{};
  std::size_t length = 0U;
  if (!encode_record(config, record.data(), record.size(), length)) {
    return StoreStatus::InvalidRecord;
  }
  return preferences_.putBytes(key, record.data(), length) == length ? StoreStatus::Ok
                                                                     : StoreStatus::StorageError;
}

StoreStatus PreferencesConfigStore::advance_tls_clock_floor(const char* key, std::uint32_t epoch,
                                                            DeviceConfig& updated_output) {
  const StoreStatus loaded = load_record(key, updated_output);
  if (loaded != StoreStatus::Ok)
    return loaded;
  if (epoch <= updated_output.tls_clock_epoch_floor)
    return StoreStatus::Ok;
  if (epoch < kMinimumPlausibleTlsEpoch || epoch > kMaximumPlausibleTlsEpoch) {
    return StoreStatus::InvalidRecord;
  }
  updated_output.tls_clock_epoch_floor = epoch;
  return write_record(key, updated_output);
}

bool PreferencesConfigStore::encode_record(const DeviceConfig& config, std::uint8_t* destination,
                                           std::size_t capacity, std::size_t& encoded_size) {
  if (capacity < kHeaderBytes)
    return false;
  Writer writer(destination, capacity);
  const bool header_ok = writer.u32(kRecordMagic) && writer.u16(config.schema_version) &&
                         writer.u16(0U) && writer.u32(config.generation) && writer.u32(0U);
  const bool payload_ok =
      header_ok && writer.fixed_string(config.friendly_name, kFriendlyNameCapacity) &&
      writer.u16(config.display_rotation_degrees) && writer.u8(config.brightness_percent) &&
      writer.u8(static_cast<std::uint8_t>(config.theme)) &&
      writer.boolean(config.reduced_animation) &&
      writer.fixed_string(config.wifi.ssid, kWifiSsidCapacity) &&
      writer.fixed_string(config.wifi.secret, kWifiSecretCapacity) &&
      writer.boolean(config.wifi.dhcp) && writer.u8(static_cast<std::uint8_t>(config.preset)) &&
      writer.u8(static_cast<std::uint8_t>(config.advanced.work)) &&
      writer.u8(static_cast<std::uint8_t>(config.advanced.chain)) &&
      writer.u8(static_cast<std::uint8_t>(config.advanced.event)) &&
      writer.fixed_string(config.mempool.base_url, kBaseUrlCapacity) &&
      writer.u8(static_cast<std::uint8_t>(config.mempool.network)) &&
      writer.u16(config.mempool.tip_poll_seconds) &&
      writer.u16(config.mempool.projection_poll_seconds) &&
      writer.fixed_string(config.mempool.expected_pool_slug, kPoolSlugCapacity) &&
      writer.boolean(config.mempool.trusted_lan_http_acknowledged) &&
      writer.boolean(config.mempool.public_service_acknowledged) &&
      writer.boolean(config.mempool.public_provider) && writer.u32(config.tls_clock_epoch_floor) &&
      writer.u8(static_cast<std::uint8_t>(config.celebration_threshold)) &&
      writer.u8(static_cast<std::uint8_t>(config.diagnostics));
  if (!payload_ok || writer.position() - kHeaderBytes > 0xffffU)
    return false;

  encoded_size = writer.position();
  const std::uint16_t payload_size = static_cast<std::uint16_t>(encoded_size - kHeaderBytes);
  destination[6] = static_cast<std::uint8_t>(payload_size & 0xffU);
  destination[7] = static_cast<std::uint8_t>((payload_size >> 8U) & 0xffU);
  const std::uint32_t crc = record_crc(destination, encoded_size);
  destination[12] = static_cast<std::uint8_t>(crc & 0xffU);
  destination[13] = static_cast<std::uint8_t>((crc >> 8U) & 0xffU);
  destination[14] = static_cast<std::uint8_t>((crc >> 16U) & 0xffU);
  destination[15] = static_cast<std::uint8_t>((crc >> 24U) & 0xffU);
  return true;
}

StoreStatus PreferencesConfigStore::decode_record(const std::uint8_t* record,
                                                  std::size_t record_size, DeviceConfig& output) {
  if (record == nullptr || record_size < kHeaderBytes) {
    return StoreStatus::InvalidRecord;
  }
  Reader reader(record, record_size);
  std::uint32_t magic = 0U;
  std::uint16_t schema = 0U;
  std::uint16_t payload_size = 0U;
  std::uint32_t generation = 0U;
  std::uint32_t expected_crc = 0U;
  if (!reader.u32(magic) || !reader.u16(schema) || !reader.u16(payload_size) ||
      !reader.u32(generation) || !reader.u32(expected_crc) || magic != kRecordMagic ||
      static_cast<std::size_t>(payload_size) + kHeaderBytes != record_size ||
      expected_crc != record_crc(record, record_size)) {
    return StoreStatus::InvalidRecord;
  }
  if (schema != kConfigurationSchemaVersion) {
    return StoreStatus::UnsupportedSchema;
  }

  DeviceConfig decoded{};
  decoded.schema_version = schema;
  decoded.generation = generation;
  bool valid = reader.fixed_string(decoded.friendly_name, kFriendlyNameCapacity) &&
               reader.u16(decoded.display_rotation_degrees) &&
               reader.u8(decoded.brightness_percent) && read_enum(reader, decoded.theme, 2U) &&
               reader.boolean(decoded.reduced_animation) &&
               reader.fixed_string(decoded.wifi.ssid, kWifiSsidCapacity) &&
               reader.fixed_string(decoded.wifi.secret, kWifiSecretCapacity) &&
               reader.boolean(decoded.wifi.dhcp) && read_enum(reader, decoded.preset, 2U) &&
               read_enum(reader, decoded.advanced.work, 4U) &&
               read_enum(reader, decoded.advanced.chain, 4U) &&
               read_enum(reader, decoded.advanced.event, 4U) &&
               reader.fixed_string(decoded.mempool.base_url, kBaseUrlCapacity) &&
               read_enum(reader, decoded.mempool.network, 3U) &&
               reader.u16(decoded.mempool.tip_poll_seconds) &&
               reader.u16(decoded.mempool.projection_poll_seconds) &&
               reader.fixed_string(decoded.mempool.expected_pool_slug, kPoolSlugCapacity) &&
               reader.boolean(decoded.mempool.trusted_lan_http_acknowledged) &&
               reader.boolean(decoded.mempool.public_service_acknowledged) &&
               reader.boolean(decoded.mempool.public_provider) &&
               reader.u32(decoded.tls_clock_epoch_floor) &&
               read_enum(reader, decoded.celebration_threshold, 5U) &&
               read_enum(reader, decoded.diagnostics, 2U) && reader.position() == record_size;
  if (!valid || !validate_device_config(decoded).ok()) {
    return StoreStatus::InvalidRecord;
  }
  output = decoded;
  return StoreStatus::Ok;
}

} // namespace chainwatcher::config
