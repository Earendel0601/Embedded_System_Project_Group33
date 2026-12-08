#pragma once

#include <Preferences.h>
#include "Readings.h"

namespace ProbeBus {
  void begin(Preferences& config);
  void poll(Readings& data);
  void list();
  bool bind(uint8_t slot, const char* hexRom, Preferences& config, Readings& data);
  bool setCount(uint8_t count, Preferences& config, Readings& data);
  uint8_t count();
}
