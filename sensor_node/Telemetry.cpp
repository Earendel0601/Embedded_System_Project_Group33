#include "Telemetry.h"
#include <stdio.h>
#include <string.h>

namespace {
uint32_t sequence = 0;

struct JsonNumber {
  char text[32];
};

JsonNumber formatNumber(float value, uint8_t decimals = 2) {
  JsonNumber number;
  if (!isfinite(value)) strcpy(number.text, "null");
  else snprintf(number.text, sizeof(number.text), "%.*f", decimals, static_cast<double>(value));
  return number;
}

}

void Telemetry::send(const Readings& data, uint8_t dsCount, uint16_t faults, uint16_t latched,
                     uint32_t now) {
  const auto hot = formatNumber(data.probeC[static_cast<uint8_t>(Probe::PeltierHot)]);
  const auto cold = formatNumber(data.probeC[static_cast<uint8_t>(Probe::PeltierCold)]);
  const auto battery = formatNumber(data.probeC[static_cast<uint8_t>(Probe::Battery)]);
  const auto volts = formatNumber(data.batteryV, 3);
  const auto amps = formatNumber(data.currentA, 3);
  char frame[768];
  const int size = snprintf(frame, sizeof(frame),
      "{\"v\":1,\"seq\":%lu,\"uptime_ms\":%lu,"
      "\"peltier1_c\":%s,\"peltier2_c\":%s,\"battery_temp_c\":%s,"
      "\"battery_v\":%s,\"current_a\":%s,"
      "\"ds_count\":%u,\"fault_flags\":%u,\"fault_latched\":%u}\n",
      static_cast<unsigned long>(sequence++), static_cast<unsigned long>(now),
      hot.text, cold.text, battery.text, volts.text, amps.text,
      dsCount, faults, latched);
  if (size <= 0 || size >= static_cast<int>(sizeof(frame))) return;
  Serial2.write(reinterpret_cast<const uint8_t*>(frame), size);
  Serial.printf(
      "peltier1_c=%s C (hot) | peltier2_c=%s C (cold) | battery_temp_c=%s C | "
      "battery_v=%s V | current_a=%s A\n",
      hot.text, cold.text, battery.text, volts.text, amps.text);
}
