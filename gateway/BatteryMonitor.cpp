#include <Arduino.h>
#include <ArduinoJson.h>
#include <Preferences.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "Battery.h"
#include "Gateway.h"
#include "RiskMonitor.h"
#include "GatewayConfig.h"
#include "BatteryConfig.h"
#include "BatteryMonitor.h"

namespace {
constexpr uint32_t statusIntervalMs = 2000;
constexpr uint32_t temperatureTestIntervalMs = 2000;

struct TemperatureTest {
  bool active = false;
  uint32_t startedAt = 0;
  uint32_t lastSampleAt = 0;
};

struct LineBuffer {
  char text[768];
  size_t length = 0;
  bool tooLong = false;
};

struct SavedBattery {
  uint32_t version;
  uint8_t seriesCells;
  uint8_t parallelCells;
  float capacityAh;
  float remainingAh;
};

Preferences storage;
bool storageReady = false;
float savedAh = NAN;
uint32_t lastSaveAt = 0;
uint32_t lastStatusAt = 0;
int8_t board1ProbeCount = -1;
LineBuffer sensorLines{};
LineBuffer usbLines{};
TemperatureTest temperatureTest;
float lastValidInternalTemp = NAN;

void logTemperatureTest(uint32_t now) {
  Report gateway{};
  float ambientTemp = NAN;
  if (reportQueue && xQueuePeek(reportQueue, &gateway, 0)) {
    ambientTemp = gateway.local.lastValidExternalTemp;
  }
  char internal[24] = "null";
  char ambient[24] = "null";
  if (isfinite(lastValidInternalTemp)) snprintf(internal, sizeof(internal), "%.2f", lastValidInternalTemp);
  if (isfinite(ambientTemp)) snprintf(ambient, sizeof(ambient), "%.2f", ambientTemp);
  Serial.printf("%lu,%s,%s\n", static_cast<unsigned long>(now - temperatureTest.startedAt),
                internal, ambient);
  temperatureTest.lastSampleAt = now;
}

void finishTemperatureTest(uint32_t now) {
  if (!temperatureTest.active) return;
  if (now != temperatureTest.lastSampleAt) logTemperatureTest(now);
  temperatureTest.active = false;
  lastStatusAt = now;
  Serial.println("# TEST STOP");
}

void writeNumber(JsonDocument& doc, const char* key, float value) {
  if (isfinite(value)) doc[key] = value;
  else doc[key] = nullptr;
}

void writePowerFrame(JsonDocument& report, const Remote& remote, bool fresh) {
  if (fresh) report["board1_seq"] = remote.powerFrame.sequence;
  else report["board1_seq"] = nullptr;
  writeNumber(report, "battery_v", fresh ? remote.powerFrame.voltageV : NAN);
  writeNumber(report, "current_a", fresh ? remote.powerFrame.currentA : NAN);
}

void writePeltierStatus(JsonDocument& report, const Command& requested, const Report* gateway) {
  if (!gateway) {
    report["peltier_state"] = "pending";
    report["peltier_reason"] = "waiting_for_control";
    report["peltier_pwm"] = nullptr;
    return;
  }

  const char* activeMode = coolingModeName(gateway->command);
  report["active_mode"] = activeMode;
  report["peltier_pwm"] = gateway->tec;
  report["peltier_target_pwm"] = gateway->tecTarget;
  report["peltier_blocked"] = gateway->inhibit != 0;
  const char* firstInhibit = nullptr;
  auto reasons = report["peltier_inhibit_reasons"].to<JsonArray>();
  for (const auto& reason : peltierInhibitReasons) {
    if (!(gateway->inhibit & reason.bit)) continue;
    if (!firstInhibit) firstInhibit = reason.name;
    reasons.add(reason.name);
  }

  if (strcmp(coolingModeName(requested), activeMode) != 0) {
    report["peltier_state"] = "pending";
    report["peltier_reason"] = "waiting_for_control";
  } else if (gateway->inhibit != 0) {
    report["peltier_state"] = "blocked";
    report["peltier_reason"] = firstInhibit;
  } else if (gateway->tecTarget == 0) {
    report["peltier_state"] = "off";
    if (!gateway->command.on) report["peltier_reason"] = "mode_off";
    else if (gateway->command.mode == FanOnly) report["peltier_reason"] = "fan_only";
    else report["peltier_reason"] = "cold_side_below_threshold";
  } else if (gateway->tec < gateway->tecTarget) {
    report["peltier_state"] = "ramping";
    report["peltier_reason"] = "pwm_ramping";
  } else {
    report["peltier_state"] = "running";
    report["peltier_reason"] = nullptr;
  }
}

void printStatus(uint32_t now) {
  JsonDocument report;
  Remote remote{};
  const bool hasRemote = remoteQueue && xQueuePeek(remoteQueue, &remote, 0) &&
      now - remote.at < BatteryConfig::board1TimeoutMs;
  Report gateway{};
  const bool hasReport = reportQueue && xQueuePeek(reportQueue, &gateway, 0);
  const bool hasLocal = hasReport && millis() - gateway.local.at < 6000;
  const Command command = coolingCommand();
  writeNumber(report, "internal_temp", hasRemote ? remote.internalTemp : NAN);
  writeNumber(report, "external_temp", hasLocal ? gateway.local.externalTemp : NAN);
  writeNumber(report, "peltier1_c", hasRemote ? remote.hot : NAN);
  writeNumber(report, "peltier2_c", hasRemote ? remote.cold : NAN);
  writePowerFrame(report, remote, hasRemote);
  report["mode"] = coolingModeName(command);
  writePeltierStatus(report, command, hasReport ? &gateway : nullptr);
  writeNumber(report, "heart_bpm", hasLocal ? gateway.local.bpm : NAN);
  writeNumber(report, "hum_in", hasLocal ? gateway.local.humidity : NAN);
  report["ai_status"] = command.critical ? "critical_simulated" :
      aiStatusName(hasReport ? gateway.aiStatus : AiStatus::Inactive);
  String line;
  serializeJson(report, line);
  line += '\n';
  Serial.print(line);
  lastStatusAt = now;
}

void printDiagnostics(uint32_t now) {
  const Battery::Status result = Battery::status(now);
  JsonDocument report;
  Remote remote{};
  const bool hasRemote = remoteQueue && xQueuePeek(remoteQueue, &remote, 0) &&
      now - remote.at < BatteryConfig::board1TimeoutMs;
  report["board1_link_stale"] = !hasRemote;
  writeNumber(report, "peltier1_c", hasRemote ? remote.hot : NAN);
  writeNumber(report, "peltier2_c", hasRemote ? remote.cold : NAN);
  if (hasRemote) {
    if (board1ProbeCount >= 0) report["ds_count"] = board1ProbeCount;
    report["fault_flags"] = remote.flags;
    report["fault_latched"] = remote.latched;
  }
  Report gateway{};
  const bool hasReport = reportQueue && xQueuePeek(reportQueue, &gateway, 0);
  const bool hasLocal = hasReport && millis() - gateway.local.at < 6000;
  const Command requested = coolingCommand();
  report["mode"] = coolingModeName(requested);
  report["ai_status"] = requested.critical ? "critical_simulated" :
      aiStatusName(hasReport ? gateway.aiStatus : AiStatus::Inactive);
  report["ignore_board1_fault"] = requested.ignoreBoard1Fault;
  if (hasReport) report["board1_fault_line_high"] = gateway.board1FaultLineHigh;
  if (requested.critical) {
    report["ai_critical_simulated"] = true;
    report["requested_fan_level"] = 4;
  } else if (requested.on && (requested.speedOverride || requested.mode == FanOnly)) {
    report["requested_fan_level"] = requested.level;
  }
  if (!requested.critical && requested.on && requested.mode != FanOnly) {
    report["target_c"] = requested.mode == UserSelect ? requested.target : Config::autoTarget;
  }
  writePeltierStatus(report, requested, hasReport ? &gateway : nullptr);
  if (hasReport) {
    report["fan_level"] = gateway.level;
    report["heatsink_fan_on"] = gateway.hotFan > 0;
    report["inhibit"] = gateway.inhibit;
  }
  writeNumber(report, "internal_temp", hasRemote ? remote.internalTemp : NAN);
  writeNumber(report, "external_temp", hasLocal ? gateway.local.externalTemp : NAN);
  writeNumber(report, "hum_in", hasLocal ? gateway.local.humidity : NAN);
  writeNumber(report, "heart_bpm", hasLocal ? gateway.local.bpm : NAN);
  writePowerFrame(report, remote, hasRemote);
  writeNumber(report, "battery_pct", result.percent);
  writeNumber(report, "battery_remaining_ah", result.remainingAh);
  writeNumber(report, "battery_rest_pct", result.restVoltagePercent);
  writeNumber(report, "hours_left", result.hoursLeft);
  if (isfinite(result.hoursLeft)) {
    report["battery_runtime_basis"] = result.runtimeUsesReference ? "reference_load" : "measured_load";
  }
  report["battery_capacity_ah"] = BatteryConfig::usableCapacityAh;
  report["battery_data_stale"] = result.stale;
  report["battery_has_gap"] = result.gap;
  String line;
  serializeJson(report, line);
  line += '\n';
  Serial.print(line);
}

void saveBattery(uint32_t now, bool force) {
  if (!storageReady) return;
  if (!force && now - lastSaveAt < BatteryConfig::saveIntervalMs) return;
  lastSaveAt = now;
  const float remainingAh = Battery::status(now).remainingAh;
  if (!isfinite(remainingAh) || (!force && remainingAh == savedAh)) return;
  const SavedBattery record = {
    1, BatteryConfig::seriesCells, BatteryConfig::parallelCells,
    BatteryConfig::usableCapacityAh, remainingAh
  };
  if (storage.putBytes("estimate", &record, sizeof(record)) == sizeof(record)) {
    savedAh = remainingAh;
  } else {
    Serial.println("Battery state could not be saved.");
  }
}

void loadBattery() {
  storageReady = storage.begin("board2_battery");
  if (!storageReady) {
    Serial.println("Battery storage unavailable.");
    return;
  }
  SavedBattery record{};
  if (!storage.isKey("estimate") ||
      storage.getBytes("estimate", &record, sizeof(record)) != sizeof(record)) return;
  if (record.version == 1 && record.seriesCells == BatteryConfig::seriesCells &&
      record.parallelCells == BatteryConfig::parallelCells &&
      record.capacityAh == BatteryConfig::usableCapacityAh) {
    Battery::restore(record.remainingAh);
    savedAh = Battery::status(millis()).remainingAh;
  }
}

float readNumber(JsonVariantConst value) {
  return value.is<float>() ? value.as<float>() : NAN;
}

void updateBatteryReadings(Remote& remote, uint32_t now) {
  const auto battery = Battery::status(now);
  remote.volts = battery.voltageV;
  remote.amps = battery.currentA;
  remote.hours = battery.hoursLeft;
  remote.batteryPercent = battery.percent;
  remote.runtimeUsesReference = battery.runtimeUsesReference;
}

void receiveFrame(const char* line, uint32_t now) {
  JsonDocument doc;
  if (deserializeJson(doc, line, DeserializationOption::NestingLimit(4))) return;
  if (!doc["v"].is<uint8_t>() || doc["v"].as<uint8_t>() != 1 ||
      !doc["seq"].is<uint32_t>() || !doc["uptime_ms"].is<uint32_t>()) return;
  const JsonVariantConst flags = doc["fault_flags"];
  const JsonVariantConst latched = doc["fault_latched"];
  if ((!flags.isNull() && !flags.is<uint16_t>()) ||
      (!latched.isNull() && !latched.is<uint16_t>())) return;
  const Battery::Sample sample = {
    doc["seq"].as<uint32_t>(), doc["uptime_ms"].as<uint32_t>(),
    readNumber(doc["battery_v"]), readNumber(doc["current_a"]),
  };
  if (Battery::update(sample, now)) {
    Remote r{};
    r.at = now;
    r.powerFrame = sample;
    const JsonVariantConst hot = doc["peltierhot_c"];
    const JsonVariantConst cold = doc["peltiercold_c"];
    r.hot = hot.isNull() ? readNumber(doc["peltier1_c"]) : readNumber(hot);
    r.cold = cold.isNull() ? readNumber(doc["peltier2_c"]) : readNumber(cold);
    const JsonVariantConst internalTemp = doc["internal_temp"];
    r.internalTemp = internalTemp.isUnbound() ? readNumber(doc["internal_c"]) : readNumber(internalTemp);
    if (isfinite(r.internalTemp)) lastValidInternalTemp = r.internalTemp;
    updateBatteryReadings(r, now);
    r.flags = flags.as<uint16_t>();
    r.latched = latched.as<uint16_t>();
    board1ProbeCount = doc["ds_count"] | static_cast<int8_t>(-1);
    xQueueOverwrite(remoteQueue, &r);
  }
}

void handleCommand(char* line, uint32_t now) {
  while (*line == ' ' || *line == '\t') ++line;
  size_t length = strlen(line);
  while (length && (line[length - 1] == ' ' || line[length - 1] == '\t')) line[--length] = '\0';
  for (char* ch = line; *ch; ++ch) *ch = static_cast<char>(toupper(static_cast<unsigned char>(*ch)));
  if (strcmp(line, "STATUS") == 0 || strcmp(line, "MODE") == 0) {
    printStatus(now);
    return;
  }
  if (strcmp(line, "DIAG") == 0) {
    printDiagnostics(now);
    return;
  }
  const bool faultIgnoreOn = strcmp(line, "FAULT IGNORE ON") == 0;
  const bool faultIgnoreOff = strcmp(line, "FAULT IGNORE OFF") == 0;
  if (faultIgnoreOn || faultIgnoreOff || strcmp(line, "FAULT IGNORE") == 0) {
    if (faultIgnoreOn || faultIgnoreOff) {
      CommandUpdate update;
      update.ignoreBoard1Fault = faultIgnoreOn;
      updateCoolingCommand(update);
    }
    Serial.printf("Board 1 FAULT ignore: %s\n", coolingCommand().ignoreBoard1Fault ? "ON" : "OFF");
    return;
  }
  const bool full = strcmp(line, "FULL") == 0;
  if (full || strcmp(line, "REST SYNC") == 0) {
    const bool accepted = full ? Battery::markFull(now) : Battery::syncAtRest(now);
    if (accepted) {
      Remote remote{};
      if (xQueuePeek(remoteQueue, &remote, 0)) {
        updateBatteryReadings(remote, now);
        xQueueOverwrite(remoteQueue, &remote);
      }
      saveBattery(now, true);
      printStatus(now);
    } else {
      Serial.println(full ? "FULL requires a fresh pack voltage near full charge."
                          : "REST SYNC requires stable low current and a calibrated voltage curve.");
    }
    return;
  }
  CommandUpdate update;
  const bool stopTest = strcmp(line, "STOP TEST") == 0;
  if (stopTest && !temperatureTest.active) {
    Serial.println("No temperature test is running.");
    return;
  }
  const bool startTest = !stopTest && length > 5 && strcmp(line + length - 4, "TEST") == 0 &&
      (line[length - 5] == ' ' || line[length - 5] == '\t');
  if (startTest) {
    length -= 4;
    while (length && (line[length - 1] == ' ' || line[length - 1] == '\t')) --length;
    line[length] = '\0';
  }
  if (stopTest || strcmp(line, "OFF") == 0) {
    update.on = 0;
  } else if (strcmp(line, "AUTO") == 0) {
    update.on = 1;
    update.mode = Automatic;
  } else if (strcmp(line, "AI CRITICAL") == 0 || strcmp(line, "AI CLEAR") == 0) {
    update.critical = strcmp(line, "AI CRITICAL") == 0;
  } else if (strncmp(line, "FAN", 3) == 0 || strncmp(line, "SPEED", 5) == 0) {
    const bool fanMode = line[0] == 'F';
    const char* tail = line + (fanMode ? 3 : 5);
    const size_t spaces = strspn(tail, " \t");
    const char* argument = tail + spaces;
    if (!spaces || *argument < '1' || *argument > '4' || argument[1]) {
      Serial.println("Use FAN <1-4> or SPEED <1-4>.");
      return;
    }
    update.level = *argument - '0';
    if (fanMode) {
      update.on = 1;
      update.mode = FanOnly;
    }
  } else if (strncmp(line, "USER", 4) == 0 && (line[4] == ' ' || line[4] == '\t')) {
    char* end;
    update.on = 1;
    update.mode = UserSelect;
    update.target = strtof(line + 4, &end);
    if (*end || !(update.target >= 16 && update.target <= 35)) {
      Serial.println("Use USER followed by a target from 16 to 35 C, e.g. USER 27.5.");
      return;
    }
  } else {
    Serial.println("Commands: FAN <1-4> | AUTO | USER <16-35 C> | SPEED <1-4> | OFF | AI CRITICAL | AI CLEAR | MODE | STATUS | DIAG | FULL | REST SYNC | FAULT IGNORE [ON|OFF]");
    Serial.println("Temperature test: FAN 2 TEST | AUTO TEST | USER 25 TEST | STOP TEST");
    return;
  }
  if (startTest && update.mode == -1) {
    Serial.println("Use TEST with FAN, AUTO or USER.");
    return;
  }
  updateCoolingCommand(update);
  const uint32_t appliedAt = millis();
  if (startTest) {
    finishTemperatureTest(appliedAt);
    temperatureTest = {true, appliedAt, appliedAt};
    Serial.printf("# TEST %s\n", line);
    Serial.println("elapsed_ms,internal_temp_c,ambient_temp_c");
    logTemperatureTest(appliedAt);
  } else if (temperatureTest.active && update.on == 0) {
    finishTemperatureTest(appliedAt);
  } else if (!temperatureTest.active) {
    printStatus(appliedAt);
  }
}

void pollPort(Stream& port, LineBuffer& buffer, bool usb) {
  for (size_t i = 0; i < sizeof(buffer.text) && port.available(); ++i) {
    const char ch = static_cast<char>(port.read());
    if (ch == '\r') continue;
    if (ch == '\n') {
      if (buffer.length && !buffer.tooLong) {
        buffer.text[buffer.length] = '\0';
        const uint32_t now = millis();
        if (!usb || (BatteryConfig::usbReplay && buffer.text[0] == '{')) {
          receiveFrame(buffer.text, now);
        } else if (buffer.text[0] != '{') {
          handleCommand(buffer.text, now);
        }
      }
      buffer.length = 0;
      buffer.tooLong = false;
    } else if (buffer.length < sizeof(buffer.text) - 1 && !buffer.tooLong) {
      buffer.text[buffer.length++] = ch;
    } else {
      buffer.tooLong = true;
    }
  }
}
}

void BatteryMonitor::begin() {
  Serial.begin(BatteryConfig::baud);
  if (!BatteryConfig::usbReplay) {
    Serial2.setRxBufferSize(1024);
    Serial2.begin(BatteryConfig::baud, SERIAL_8N1, BatteryConfig::uartRxPin, -1);
  }
  loadBattery();
  Serial.println("Board 2 ready. Type HELP for commands or STATUS for current readings.");
  printStatus(millis());
}

void BatteryMonitor::poll() {
  if (!BatteryConfig::usbReplay) pollPort(Serial2, sensorLines, false);
  pollPort(Serial, usbLines, true);
  const uint32_t now = millis();
  if (temperatureTest.active) {
    if (now - temperatureTest.lastSampleAt >= temperatureTestIntervalMs) logTemperatureTest(now);
  } else if (now - lastStatusAt >= statusIntervalMs) {
    printStatus(now);
  }
  saveBattery(now, false);
}
