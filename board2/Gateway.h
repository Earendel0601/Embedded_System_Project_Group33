#pragma once
#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
struct Remote {
  uint32_t at, flags, latched;
  float hot,cold,volts,amps,hours;
  float batteryTemp = NAN;
};
struct Local { float temp,humidity,bpm; uint32_t at; };
struct Command {
  bool on = false;
  int mode = 0;
  int level = 1;
  float target = 28;
  bool speedOverride = false;
  bool critical = false;
};
enum CoolingMode { FanOnly, Automatic, UserSelect };
enum PeltierInhibit : uint16_t {
  PowerStageNotReady = 1u << 0,
  Board1Stale = 1u << 3,
  Peltier2OverTemp = 1u << 6,
  CurrentLimit = 1u << 7,
  BatteryLimit = 1u << 8,
  CutoffReadingUnavailable = 1u << 10,
};
struct CommandUpdate {
  int on = -1;
  int mode = -1;
  int level = 0;
  float target = NAN;
  int critical = -1;
};
struct Report {
  Local local;
  Command command;
  float coolingTemp, hoursLeft;
  int level, tec, hotFan;
  uint16_t inhibit;
};
extern QueueHandle_t remoteQueue,reportQueue;
Command coolingCommand();
const char* coolingModeName(const Command& command);
void updateCoolingCommand(const CommandUpdate& update);
void gatewayBegin();
void cloudTask(void*);

