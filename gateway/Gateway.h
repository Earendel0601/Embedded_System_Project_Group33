#pragma once
#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include "Battery.h"
enum class AiStatus;
struct Remote {
  uint32_t at, flags, latched;
  Battery::Sample powerFrame;
  float hot,cold,volts,amps,hours;
  float internalTemp = NAN;
  bool runtimeUsesReference = false;
  float batteryPercent = NAN;
};
struct Local {
  float externalTemp,humidity,bpm;
  uint32_t at;
  float lastValidExternalTemp = NAN;
};
struct Command {
  bool on = false;
  int mode = 0;
  int level = 1;
  float target = 28;
  bool speedOverride = false;
  bool critical = false;
  bool ignoreBoard1Fault = false;
};
enum CoolingMode { FanOnly, Automatic, UserSelect };
enum PeltierInhibit : uint16_t {
  PowerStageNotReady = 1u << 0,
  Board1Stale = 1u << 3,
  HeatsinkOverTemp = 1u << 6,
  CurrentLimit = 1u << 7,
  BatteryLimit = 1u << 8,
  CutoffReadingUnavailable = 1u << 10,
  Board1FaultLine = 1u << 11,
};
struct PeltierInhibitReason {
  PeltierInhibit bit;
  const char* name;
};
inline constexpr PeltierInhibitReason peltierInhibitReasons[] = {
  {PowerStageNotReady, "power_stage_not_ready"},
  {Board1Stale, "board1_stale"},
  {Board1FaultLine, "board1_fault_line"},
  {CutoffReadingUnavailable, "cutoff_reading_unavailable"},
  {HeatsinkOverTemp, "heatsink_over_temp"},
  {CurrentLimit, "over_current"},
  {BatteryLimit, "low_voltage"},
};
struct CommandUpdate {
  int on = -1;
  int mode = -1;
  int level = 0;
  float target = NAN;
  int critical = -1;
  int ignoreBoard1Fault = -1;
};
struct Report {
  Local local;
  Command command;
  float internalTemp, coolingTemp, heatsinkTemp, hoursLeft;
  bool runtimeUsesReference;
  int level, tec, tecTarget, hotFan;
  uint16_t inhibit;
  bool board1FaultLineHigh;
  float batteryPercent;
  AiStatus aiStatus;
  uint32_t criticalEventSequence;
};
extern QueueHandle_t remoteQueue,reportQueue;
Command coolingCommand();
const char* coolingModeName(const Command& command);
void updateCoolingCommand(const CommandUpdate& update);
void gatewayBegin();
void cloudTask(void*);

