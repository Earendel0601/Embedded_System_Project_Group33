#pragma once

#include <math.h>
#include <stdint.h>

namespace Battery {
struct Sample {
  uint32_t sequence;
  uint32_t uptimeMs;
  float voltageV;
  float currentA;  // Positive = discharge, negative = charge.
};

struct Status {
  float voltageV;
  float currentA;
  float remainingAh;
  float percent;
  float restVoltagePercent;
  float hoursLeft;
  bool runtimeUsesReference;
  bool stale;
  bool gap;
};

// With no saved value, the first valid pack voltage initializes remainingAh.
void restore(float remainingAh);
bool update(Sample sample, uint32_t receivedAtMs);
Status status(uint32_t nowMs);
bool markFull(uint32_t nowMs);
bool syncAtRest(uint32_t nowMs);
}
