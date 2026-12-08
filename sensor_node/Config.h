#pragma once

#include <Arduino.h>
#include <math.h>

#if !defined(CONFIG_IDF_TARGET_ESP32)
#error Select ESP32 Dev Module (classic ESP32-WROOM-32).
#endif

enum class Probe : uint8_t { PeltierHot, PeltierCold, Battery, Count };
constexpr uint8_t kProbeCount = static_cast<uint8_t>(Probe::Count);

namespace Config {
constexpr char const* probeNames[kProbeCount] = {
    "peltier_hot", "peltier_cold", "battery"
};
constexpr uint8_t defaultProbeCount = kProbeCount;
// Wire order as printed by DS LIST. T1 is cold and T2 is hot.
constexpr uint8_t coldSideRom[8] = {0x28, 0x8E, 0x5F, 0x68, 0x0A, 0x00, 0x00, 0xFB};
constexpr uint8_t hotSideRom[8] = {0x28, 0xFF, 0x06, 0xCC, 0x78, 0x18, 0x01, 0xF1};
constexpr int oneWirePin = 23;
constexpr int dhtPin = 26;
constexpr int sdaPin = 32;
constexpr int sclPin = 33;
constexpr int currentPin = 34;
constexpr int voltagePin = 35;
constexpr int uartTxPin = 33;
constexpr int faultPin = 32;
constexpr uint32_t baud = 115200;
constexpr uint32_t telemetryMs = 1000;
constexpr uint8_t pulseLedAmplitude = 60;
constexpr uint32_t fingerMinIr = 50000;

// ACS712-20A and the original 1:1 output divider.
constexpr float acsSupplyV = 4.90f;
constexpr float acsSensitivityAt5V = 100.0f;
constexpr float acsTopOhms = 10000.0f;
constexpr float acsBottomOhms = 10000.0f;
constexpr float currentDirection = 1.0f;
constexpr float currentGain = 1.0f;
constexpr float defaultZeroMv = acsSupplyV * 500.0f *
    acsBottomOhms / (acsTopOhms + acsBottomOhms);
constexpr uint32_t currentSampleUs = 1703;
constexpr uint32_t powerWindowMs = 200;

// Enter measured resistor values and optionally fit gain/offset against a DMM.
constexpr float batteryTopOhms = 10000.0f;
constexpr float batteryBottomOhms = 1000.0f;
constexpr float voltageGain = 1.0f;
constexpr float voltageOffsetV = 0.0f;

// NAN disables an individual limit. Set from the actual pack/load/probe limits.
constexpr float minBatteryV = NAN;
constexpr float maxDischargeA = NAN;
constexpr float maxBatteryTempC = 60.0f;
struct Range { float min; float max; };
constexpr Range probeLimits[kProbeCount] = {
    {NAN, NAN},  // PeltierHot
    {NAN, NAN},  // PeltierCold
    {NAN, maxBatteryTempC},  // Battery
};
constexpr Range insideLimits = {NAN, NAN};
constexpr uint32_t startupGraceMs = 3000;
constexpr uint32_t faultConfirmMs = 400;
}
