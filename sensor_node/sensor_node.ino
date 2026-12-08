#include <Preferences.h>
#include <stdio.h>
#include <string.h>
#include "FaultSignal.h"
#include "Power.h"
#include "Telemetry.h"
#include "Temperature.h"

Preferences settings;
Readings data;
uint32_t lastReport = 0;
bool reportRequested = true;

void handleCommand(char* line) {
  char extra[2];
  unsigned value;
  char rom[17];
  float referenceV;
  if (strcmp(line, "help") == 0) {
    Serial.println("DS LIST | DS COUNT 0..3 | DS BIND <1..3> <ROM or ->");
    Serial.println("ACS ZERO YES (at true 0 A) | ADC | V CAL <meter voltage> | FAULT CLEAR | STATUS");
  } else if (strcmp(line, "DS LIST") == 0) {
    ProbeBus::list();
  } else if (sscanf(line, "DS COUNT %u %1s", &value, extra) == 1 && value <= kProbeCount) {
    Serial.println(ProbeBus::setCount(value, settings, data) ? "OK" : "COUNT failed");
    reportRequested = true;
  } else if (sscanf(line, "DS BIND %u %16s %1s", &value, rom, extra) == 2 &&
             value >= 1 && value <= kProbeCount) {
    Serial.println(ProbeBus::bind(value - 1, rom, settings, data) ? "OK" : "BIND failed");
    reportRequested = true;
  } else if (strcmp(line, "ACS ZERO YES") == 0) {
    Serial.println(Power::startZero() ? "Sampling ACS zero; keep current at 0 A." : "ACS zero in progress.");
  } else if (sscanf(line, "V CAL %f %1s", &referenceV, extra) == 1) {
    Serial.println(Power::calibrateVoltage(referenceV, data) ? "Voltage calibration saved."
        : "V CAL failed: check GPIO35/divider and reference; correction must be within 10%.");
  } else if (strcmp(line, "ADC") == 0) {
    Serial.printf("GPIO34=%.1f mV | ACS zero=%.1f mV (nominal %.1f) | GPIO35=%.1f mV | battery=%.3f V\n",
                  data.currentPinMv, Power::zeroOffsetMv(), Config::defaultZeroMv,
                  data.voltagePinMv, data.batteryV);
  } else if (strcmp(line, "FAULT CLEAR") == 0) {
    Serial.println(FaultSignal::clear() ? "OK" : "Fault is active or startup is in progress");
    reportRequested = true;
  } else if (strcmp(line, "STATUS") == 0) {
    reportRequested = true;
  } else if (*line) {
    Serial.println("Invalid command. Type help.");
  }
}

void readCommands() {
  static char line[64];
  static size_t length = 0;
  static bool overflow = false;
  for (uint8_t i = 0; i < 32 && Serial.available(); ++i) {
    const char received = Serial.read();
    if (received == '\r' || received == '\n') {
      if (overflow) Serial.println("Command too long");
      else if (length) {
        line[length] = '\0';
        handleCommand(line);
      }
      length = 0;
      overflow = false;
    } else if (length < sizeof(line) - 1 && !overflow) {
      line[length++] = received;
    } else {
      overflow = true;
    }
  }
}

void setup() {
  FaultSignal::begin();
  Serial.begin(Config::baud);
  Serial2.begin(Config::baud, SERIAL_8N1, -1, Config::uartTxPin);
  if (!settings.begin("sensor_node")) Serial.println("NVS unavailable; using defaults");
  ProbeBus::begin(settings);
  Power::begin(settings);
  Serial.println("Sensor node ready. Type help.");
  lastReport = millis() - Config::telemetryMs;
}

void loop() {
  Power::poll(data);
  ProbeBus::poll(data);
  const uint32_t now = millis();
  const bool faultChanged = FaultSignal::poll(data, now);
  readCommands();
  const bool periodic = now - lastReport >= Config::telemetryMs;
  if (periodic || faultChanged || reportRequested) {
    if (periodic) lastReport = now;
    Telemetry::send(data, ProbeBus::count(), FaultSignal::active(), FaultSignal::latched(),
                    now);
    reportRequested = false;
  }
  delay(1);
}
