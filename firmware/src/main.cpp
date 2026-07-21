#include <Arduino.h>

#include "chainwatcher/app/device_application.hpp"

namespace {

chainwatcher::app::DeviceApplication application;

} // namespace

void setup() {
  application.begin();
}

void loop() {
  application.loop();
}
