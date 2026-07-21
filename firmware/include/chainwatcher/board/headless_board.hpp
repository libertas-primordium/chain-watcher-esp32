#pragma once

#include <cstddef>
#include <cstdint>

namespace chainwatcher::board {

class HeadlessBoard {
public:
  void begin();
  void poll_serial_commands();

  void make_setup_ssid(char* output, std::size_t capacity) const;
  bool make_setup_password(char* output, std::size_t capacity) const;
  void show_setup_credentials(const char* ssid, const char* password) const;

  bool take_setup_request();
  bool take_factory_reset_request();

private:
  void process_command();

  char command_[64]{};
  std::size_t command_length_{0U};
  bool setup_requested_{false};
  bool factory_reset_requested_{false};
};

} // namespace chainwatcher::board
