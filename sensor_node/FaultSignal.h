#pragma once

#include "Readings.h"

namespace FaultSignal {
enum : uint16_t {
  LowVoltage = 1u << 0,
  OverCurrent = 1u << 1,
  InvalidVoltage = 1u << 2,
  InvalidCurrent = 1u << 3,
  InsideTemperature = 1u << 4,
  ProbeTemperatureBase = 1u << 5,  // Shift by Probe enum index.
  Test = 1u << 8,
  StartupCurrentZero = 1u << 9,  // UART status while the boot calibration is running.
  Startup = 1u << 10,
  BatteryProbeMissing = 1u << 11,
};

void begin();
bool poll(const Readings& data, uint32_t now);
bool requestTest();
bool clear();
uint16_t active();
uint16_t latched();
}
