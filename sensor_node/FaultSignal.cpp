#include "FaultSignal.h"

namespace {
constexpr uint8_t limitBits = 12;
uint32_t startedAt = 0;
uint32_t detectedAt[limitBits] = {};
uint16_t pendingFlags = 0;
uint16_t activeFlags = FaultSignal::Startup;
uint16_t latchedFlags = 0;
bool testRequested = false;
}

void FaultSignal::begin() {
  pinMode(Config::faultPin, INPUT);
  startedAt = millis();
}

bool FaultSignal::poll(const Readings& data, uint32_t now) {
  if (now - startedAt < Config::startupGraceMs) return false;
  uint16_t raw = 0;
  uint16_t confirmed = 0;
  if (Config::faultEnabled) {
    if (isfinite(Config::minBatteryV)) {
      const bool validVoltageInput = data.voltagePinMv >= 150.0f && data.voltagePinMv <= 1750.0f;
      if (!isfinite(data.batteryV) || !validVoltageInput) raw |= InvalidVoltage;
      else if (data.batteryV < Config::minBatteryV) raw |= LowVoltage;
    }
    if (isfinite(Config::maxDischargeA)) {
      if (!isfinite(data.currentA)) raw |= InvalidCurrent;
      else if (data.currentA > Config::maxDischargeA) raw |= OverCurrent;
    }
    constexpr auto hotSlot = static_cast<uint8_t>(Probe::PeltierHot);
    if (data.probeC[hotSlot] > Config::probeLimits[hotSlot].max) {
      confirmed |= ProbeTemperatureBase << hotSlot;
    }
    if (testRequested) {
      confirmed |= Test;
      testRequested = false;
    }
  }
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

bool FaultSignal::requestTest() {
  if (!Config::faultEnabled || activeFlags || pendingFlags || latchedFlags || testRequested) return false;
  testRequested = true;
  return true;
}

bool FaultSignal::clear() {
  if (activeFlags || pendingFlags || testRequested) return false;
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
