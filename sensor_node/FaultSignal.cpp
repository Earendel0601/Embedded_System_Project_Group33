#include "FaultSignal.h"

namespace {
constexpr uint8_t limitBits = 12;
uint32_t startedAt = 0;
uint32_t detectedAt[limitBits] = {};
uint16_t pendingFlags = 0;
uint16_t activeFlags = FaultSignal::Startup;
uint16_t latchedFlags = 0;

bool abnormal(float value, Config::Range limits) {
  const bool low = isfinite(limits.min);
  const bool high = isfinite(limits.max);
  return (low || high) && (!isfinite(value) ||
      (low && value < limits.min) || (high && value > limits.max));
}
}

void FaultSignal::begin() {
  pinMode(Config::faultPin, INPUT);
  startedAt = millis();
}

bool FaultSignal::poll(const Readings& data, uint32_t now) {
  if (now - startedAt < Config::startupGraceMs) return false;
  uint16_t raw = 0;
  if (isfinite(Config::minBatteryV)) {
    if (!isfinite(data.batteryV)) raw |= InvalidVoltage;
    else if (data.batteryV < Config::minBatteryV) raw |= LowVoltage;
  }
  if (isfinite(Config::maxDischargeA)) {
    if (!isfinite(data.currentA)) raw |= InvalidCurrent;
    else if (data.currentA > Config::maxDischargeA) raw |= OverCurrent;
  }
  if (abnormal(data.insideC, Config::insideLimits)) raw |= InsideTemperature;
  const auto batterySlot = static_cast<uint8_t>(Probe::Battery);
  const bool batteryProbeMissing = !isfinite(data.probeC[batterySlot]);
  if (batteryProbeMissing) raw |= BatteryProbeMissing;
  for (uint8_t i = 0; i < kProbeCount; ++i) {
    if (i == batterySlot && batteryProbeMissing) continue;
    if (abnormal(data.probeC[i], Config::probeLimits[i])) raw |= ProbeTemperatureBase << i;
  }

  uint16_t confirmed = 0;
  for (uint8_t i = 0; i < limitBits; ++i) {
    const uint16_t bit = 1u << i;
    if (!(raw & bit)) continue;
    if (!(pendingFlags & bit)) detectedAt[i] = now;
    if (now - detectedAt[i] >= Config::faultConfirmMs) confirmed |= bit;
  }
  pendingFlags = raw;
  if (activeFlags == Startup && raw && !confirmed) return false;
  const bool changed = activeFlags != confirmed;
  activeFlags = confirmed;
  latchedFlags |= confirmed;
  if (changed) {
    // The receiver pull-up holds the signal high while this pin is released.
    pinMode(Config::faultPin, latchedFlags ? INPUT : OUTPUT_OPEN_DRAIN);
    if (!latchedFlags) digitalWrite(Config::faultPin, LOW);
  }
  return changed;
}

bool FaultSignal::clear() {
  if (activeFlags || pendingFlags) return false;
  latchedFlags = 0;
  pinMode(Config::faultPin, OUTPUT_OPEN_DRAIN);
  digitalWrite(Config::faultPin, LOW);
  return true;
}

uint16_t FaultSignal::active() {
  return activeFlags;
}

uint16_t FaultSignal::latched() {
  return latchedFlags;
}
