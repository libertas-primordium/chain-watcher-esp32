#include "chainwatcher/board/headless_board.hpp"

#include "esp32dev_headless.hpp"

#include <Arduino.h>
#include <esp_system.h>

#include <cstdio>
#include <cstring>

namespace chainwatcher::board {

static_assert(profile_text_equal(kEsp32DevHeadless.id, CHAINWATCHER_BOARD_PROFILE),
              "the compiled board profile ID must match the selected target");
static_assert(profile_text_equal(kEsp32DevHeadless.partition_layout_id,
                                 CHAINWATCHER_PARTITION_LAYOUT),
              "the board profile and build must use the same partition layout");
static_assert(kEsp32DevHeadless.display == DisplayAvailability::None &&
                  kEsp32DevHeadless.display_width == 0U && kEsp32DevHeadless.display_height == 0U,
              "the generic development target must remain headless");

void HeadlessBoard::begin() {
  Serial.begin(115200);
  delay(40);
  Serial.printf("{\"severity\":\"info\",\"component\":\"board\","
                "\"event\":\"headless_profile_ready\","
                "\"display\":\"absent\",\"profile\":\"%s\"}\n",
                kEsp32DevHeadless.id);
  Serial.println("{\"severity\":\"info\",\"component\":\"board\","
                 "\"event\":\"developer_commands\","
                 "\"commands\":[\"setup\",\"factory-reset CONFIRM\"]}");
}

void HeadlessBoard::poll_serial_commands() {
  while (Serial.available() > 0) {
    const int input = Serial.read();
    if (input < 0)
      return;
    const char value = static_cast<char>(input);
    if (value == '\r' || value == '\n') {
      if (command_length_ != 0U)
        process_command();
      command_length_ = 0U;
      command_[0] = '\0';
      continue;
    }
    if (value < 0x20 || value > 0x7e)
      continue;
    if (command_length_ + 1U < sizeof(command_)) {
      command_[command_length_++] = value;
      command_[command_length_] = '\0';
    } else {
      command_length_ = 0U;
      command_[0] = '\0';
      Serial.println("{\"severity\":\"warning\",\"component\":\"board\","
                     "\"event\":\"serial_command_rejected\",\"reason\":\"too_long\"}");
    }
  }
}

void HeadlessBoard::make_setup_ssid(char* output, std::size_t capacity) const {
  if (output == nullptr || capacity == 0U)
    return;
  const std::uint64_t identity = ESP.getEfuseMac();
  const std::uint32_t suffix = static_cast<std::uint32_t>(identity & 0xffffffU);
  std::snprintf(output, capacity, "ChainWatcher-%06lX", static_cast<unsigned long>(suffix));
}

bool HeadlessBoard::make_setup_password(char* output, std::size_t capacity) const {
  static constexpr char kAlphabet[] = "ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz23456789";
  constexpr std::size_t kPasswordLength = 16U;
  if (output == nullptr || capacity <= kPasswordLength)
    return false;
  std::uint32_t random_word = 0U;
  for (std::size_t index = 0U; index < kPasswordLength; ++index) {
    if ((index % 4U) == 0U) {
      esp_fill_random(&random_word, sizeof(random_word));
    }
    const std::uint8_t random_byte =
        static_cast<std::uint8_t>((random_word >> ((index % 4U) * 8U)) & 0xffU);
    output[index] = kAlphabet[random_byte % (sizeof(kAlphabet) - 1U)];
  }
  output[kPasswordLength] = '\0';
  return true;
}

void HeadlessBoard::show_setup_credentials(const char* ssid, const char* password) const {
  // The headless development profile has no screen. These ephemeral AP
  // credentials are therefore deliberately shown on its directly attached
  // serial console, never copied into diagnostics or support reports.
  Serial.println();
  Serial.println("CHAIN WATCHER SETUP (headless development profile)");
  Serial.print("SSID: ");
  Serial.println(ssid);
  Serial.print("Temporary WPA2 password: ");
  Serial.println(password);
  Serial.println("Portal: http://192.168.4.1/");
  Serial.println();
}

bool HeadlessBoard::take_setup_request() {
  const bool value = setup_requested_;
  setup_requested_ = false;
  return value;
}

bool HeadlessBoard::take_factory_reset_request() {
  const bool value = factory_reset_requested_;
  factory_reset_requested_ = false;
  return value;
}

void HeadlessBoard::process_command() {
  if (std::strcmp(command_, "setup") == 0) {
    setup_requested_ = true;
    Serial.println("{\"severity\":\"info\",\"component\":\"board\","
                   "\"event\":\"setup_requested\"}");
  } else if (std::strcmp(command_, "factory-reset CONFIRM") == 0) {
    factory_reset_requested_ = true;
    Serial.println("{\"severity\":\"warning\",\"component\":\"board\","
                   "\"event\":\"factory_reset_requested\"}");
  } else {
    Serial.println("{\"severity\":\"warning\",\"component\":\"board\","
                   "\"event\":\"serial_command_rejected\",\"reason\":\"unknown\"}");
  }
}

} // namespace chainwatcher::board
