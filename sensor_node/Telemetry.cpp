#include "Telemetry.h"
#include <stdio.h>
#include <string.h>

namespace {
uint32_t sequence = 0;

struct JsonNumber {
  char text[32];
};

struct PowerFrame {
  uint32_t sequence;
  float currentPinMv;
  float voltagePinMv;
  JsonNumber volts;
  JsonNumber amps;
};

PowerFrame lastPowerFrame{};

JsonNumber formatNumber(float value, uint8_t decimals = 2) {
  JsonNumber number;
  if (!isfinite(value)) strcpy(number.text, "null");
  else snprintf(number.text, sizeof(number.text), "%.*f", decimals, static_cast<double>(value));
  return number;
}

}

void Telemetry::send(const Readings& data, uint8_t dsCount, uint16_t faults, uint16_t latched,
                     uint32_t now) {
  const auto hotsideC = formatNumber(data.probeC[static_cast<uint8_t>(Probe::PeltierHot)]);
  const auto coldsideC = formatNumber(data.probeC[static_cast<uint8_t>(Probe::PeltierCold)]);
  const auto internalC = formatNumber(data.probeC[static_cast<uint8_t>(Probe::Internal)]);
  const PowerFrame power{sequence, data.currentPinMv, data.voltagePinMv,
                         formatNumber(data.batteryV, 3), formatNumber(data.currentA, 3)};
  char frame[768];
  const int size = snprintf(frame, sizeof(frame),
      "{\"v\":1,\"seq\":%lu,\"uptime_ms\":%lu,"
      "\"peltierhot_c\":%s,\"peltiercold_c\":%s,\"internal_temp\":%s,"
      "\"battery_v\":%s,\"current_a\":%s,"
      "\"ds_count\":%u,\"fault_flags\":%u,\"fault_latched\":%u}\n",
      static_cast<unsigned long>(power.sequence), static_cast<unsigned long>(now),
      hotsideC.text, coldsideC.text, internalC.text, power.volts.text, power.amps.text,
      dsCount, faults, latched);
  if (size <= 0 || size >= static_cast<int>(sizeof(frame))) return;
  Serial2.write(reinterpret_cast<const uint8_t*>(frame), size);
  lastPowerFrame = power;
  ++sequence;
  Serial.printf(
      "seq=%lu | peltierhot_c=%s C (hot) | peltiercold_c=%s C (cold) | internal_temp=%s C | "
      "battery_v=%s V | current_a=%s A\n",
      static_cast<unsigned long>(power.sequence), hotsideC.text, coldsideC.text,
      internalC.text, power.volts.text, power.amps.text);
}

void Telemetry::printAdc(float zeroMv) {
  const auto& power = lastPowerFrame;
  Serial.printf("seq=%lu | GPIO34=%.1f mV | ACS zero=%.1f mV (nominal %.1f) | "
                "GPIO35=%.1f mV | battery_v=%s V | current_a=%s A\n",
                static_cast<unsigned long>(power.sequence), power.currentPinMv, zeroMv,
                Config::defaultZeroMv, power.voltagePinMv, power.volts.text, power.amps.text);
}
