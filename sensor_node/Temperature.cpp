#include "Temperature.h"
#include <DallasTemperature.h>
#include <OneWire.h>
#include <string.h>

namespace {
OneWire wire(Config::oneWirePin);
DallasTemperature sensor(&wire);
uint8_t roms[kProbeCount][8] = {};
uint8_t activeCount = Config::defaultProbeCount;
uint32_t conversionStartedAt = 0;

void startConversion() {
  sensor.requestTemperatures();
  conversionStartedAt = millis();
}

bool validRom(const uint8_t* rom) {
  return rom[0] == 0x28 && OneWire::crc8(rom, 7) == rom[7];
}

int hexDigit(char ch) {
  if (ch >= '0' && ch <= '9') return ch - '0';
  if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
  if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
  return -1;
}

void printRom(const uint8_t* rom) {
  if (!validRom(rom)) {
    Serial.print("-");
    return;
  }
  for (uint8_t i = 0; i < 8; ++i) Serial.printf("%02X", rom[i]);
}

void loadProbes(Preferences& config) {
  if (config.getBytesLength("ds3_roms") == sizeof(roms) &&
      config.getBytes("ds3_roms", roms, sizeof(roms)) == sizeof(roms)) return;

  // Preserve saved hot/cold ROM overrides from slots 3 and 4 of the old layout.
  uint8_t legacy[5][8] = {};
  if (config.getBytesLength("ds_roms") == sizeof(legacy)) {
    config.getBytes("ds_roms", legacy, sizeof(legacy));
  }
  memcpy(roms[0], validRom(legacy[2]) ? legacy[2] : Config::hotSideRom, sizeof(roms[0]));
  memcpy(roms[1], validRom(legacy[3]) ? legacy[3] : Config::coldSideRom, sizeof(roms[1]));
  config.putBytes("ds3_roms", roms, sizeof(roms));
}
}

void ProbeBus::begin(Preferences& config) {
  activeCount = config.getUChar("ds3_count", Config::defaultProbeCount);
  if (activeCount > kProbeCount) activeCount = Config::defaultProbeCount;
  memset(roms, 0, sizeof(roms));
  loadProbes(config);
  sensor.begin();
  sensor.setWaitForConversion(false);
  startConversion();
}

void ProbeBus::poll(Readings& data) {
  if (millis() - conversionStartedAt < 750) return;
  for (uint8_t i = 0; i < activeCount; ++i) {
    const float value = validRom(roms[i]) ? sensor.getTempC(roms[i]) : NAN;
    data.probeC[i] = (value >= -55.0f && value <= 125.0f) ? value : NAN;
  }
  startConversion();
}

void ProbeBus::list() {
  Serial.println("Slots (active slots are the first COUNT):");
  for (uint8_t i = 0; i < kProbeCount; ++i) {
    Serial.printf("%u %s %s ", i + 1, Config::probeNames[i],
                  i < activeCount ? "enabled" : "disabled");
    printRom(roms[i]);
    Serial.println();
  }
  Serial.println("Detected DS18B20 ROMs:");
  uint8_t rom[8];
  wire.reset_search();
  while (wire.search(rom)) {
    if (!validRom(rom)) continue;
    printRom(rom);
    Serial.println();
  }
  startConversion();
}

bool ProbeBus::bind(uint8_t slot, const char* hexRom, Preferences& config, Readings& data) {
  if (slot >= kProbeCount) return false;
  uint8_t rom[8] = {};
  if (strcmp(hexRom, "-") != 0) {
    if (strlen(hexRom) != 16) return false;
    for (uint8_t i = 0; i < 8; ++i) {
      const int high = hexDigit(hexRom[2 * i]);
      const int low = hexDigit(hexRom[2 * i + 1]);
      if (high < 0 || low < 0) return false;
      rom[i] = static_cast<uint8_t>(high * 16 + low);
    }
    if (!validRom(rom) || !sensor.isConnected(rom)) return false;
    for (uint8_t i = 0; i < kProbeCount; ++i) {
      if (i != slot && memcmp(rom, roms[i], sizeof(rom)) == 0) return false;
    }
  }
  uint8_t updated[kProbeCount][8];
  memcpy(updated, roms, sizeof(updated));
  memcpy(updated[slot], rom, sizeof(rom));
  if (config.putBytes("ds3_roms", updated, sizeof(updated)) != sizeof(updated)) return false;
  memcpy(roms, updated, sizeof(roms));
  data.probeC[slot] = NAN;
  startConversion();
  return true;
}

bool ProbeBus::setCount(uint8_t count, Preferences& config, Readings& data) {
  if (count > kProbeCount || config.putUChar("ds3_count", count) != 1) return false;
  activeCount = count;
  for (uint8_t i = activeCount; i < kProbeCount; ++i) data.probeC[i] = NAN;
  return true;
}

uint8_t ProbeBus::count() {
  return activeCount;
}
