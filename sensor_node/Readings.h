#pragma once

#include "Config.h"

struct PulseReading {
  float bpm = NAN;
  float spo2 = NAN;
  uint32_t atMs = 0;
  bool online = false;
};

struct Readings {
  float probeC[kProbeCount] = {NAN, NAN, NAN};
  float insideC = NAN;
  float humidity = NAN;
  float currentA = NAN;
  float batteryV = NAN;
  float currentPinMv = NAN;
  float voltagePinMv = NAN;
  PulseReading pulse;
};
