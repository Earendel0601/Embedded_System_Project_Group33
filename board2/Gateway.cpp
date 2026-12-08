#include "Gateway.h"
#include "GatewayConfig.h"
#include "BatteryMonitor.h"
#include "BatteryConfig.h"
#include "Pulse.h"
#include "DHT11.h"

QueueHandle_t remoteQueue, reportQueue;
static QueueHandle_t localQueue;
static TaskHandle_t controlHandle;
static bool outputsReady;
static portMUX_TYPE commandLock = portMUX_INITIALIZER_UNLOCKED;
static Command requested;
static uint32_t criticalStartedAt;

Command coolingCommand() {
  portENTER_CRITICAL(&commandLock);
  if (requested.critical && millis() - criticalStartedAt >= Config::criticalDurationMs) {
    requested.critical = false;
  }
  const Command result = requested;
  portEXIT_CRITICAL(&commandLock);
  return result;
}

const char* coolingModeName(const Command& command) {
  if (command.critical) return "critical";
  if (!command.on) return "off";
  if (command.mode == Automatic) return "auto";
  if (command.mode == UserSelect) return "user";
  return "fan";
}

void updateCoolingCommand(const CommandUpdate& update) {
  portENTER_CRITICAL(&commandLock);
  if (update.on >= 0) requested.on = update.on != 0;
  if (update.mode >= FanOnly && update.mode <= UserSelect) {
    requested.mode = update.mode;
    requested.speedOverride = false;
    requested.critical = false;
  }
  if (update.level >= 1 && update.level <= 4) {
    requested.level = update.level;
    requested.speedOverride = true;
  }
  if (update.target >= 16 && update.target <= 35) requested.target = update.target;
  if (update.critical >= 0) {
    requested.critical = update.critical != 0;
    criticalStartedAt = millis();
  }
  if (update.on == 0) requested.critical = false;
  portEXIT_CRITICAL(&commandLock);
  xTaskNotifyGive(controlHandle);
}
static void acquire(void*) {
  Readings optical;
  Pulse::begin();
  for(;;) {
    Local l{NAN,NAN,NAN,millis()};
    if(!readDHT11(Config::dhtPin,l.humidity,l.temp)) l.temp=l.humidity=NAN;
    Pulse::poll(optical);
    l.bpm=optical.pulse.bpm;
    xQueueOverwrite(localQueue,&l);
    vTaskDelay(pdMS_TO_TICKS(2000));
  }
}
static void receive(void*) {
  for(;;) { BatteryMonitor::poll(); vTaskDelay(1); }
}
static bool validPin(int pin) {
  return pin==25 || pin==26 || pin==27 || pin==33 || pin==32;
}

static uint16_t peltierInhibit(const Remote& remote, bool fresh) {
  using namespace Config;
  uint16_t inhibit = outputsReady ? 0 : PowerStageNotReady;
  if (!fresh) return inhibit | Board1Stale;
  if (!isfinite(remote.amps) || !isfinite(remote.volts) || !isfinite(remote.cold)) {
    inhibit |= CutoffReadingUnavailable;
  }
  if (remote.amps > currentLimit) inhibit |= CurrentLimit;
  if (remote.volts < lowVoltage) inhibit |= BatteryLimit;
  if (remote.cold > peltier2LimitC) inhibit |= Peltier2OverTemp;
  return inhibit;
}

static void control(void*) {
  using namespace Config;
  Remote r{}; Local l{};
  int level=0, duty=0;
  uint32_t rampAt=0;
  for(;;) {
    const Command c = coolingCommand();
    const bool hasRemote = xQueuePeek(remoteQueue, &r, 0);
    const bool hasLocal = xQueuePeek(localQueue, &l, 0);
    const uint32_t now = millis();
    bool fresh=hasRemote && now-r.at<BatteryConfig::board1TimeoutMs;
    bool localFresh=hasLocal && now-l.at<6000;
    bool climate=localFresh && isfinite(l.temp);
    const uint16_t inhibit = peltierInhibit(r, fresh);
    float target=c.mode==UserSelect?c.target:autoTarget;
    float error=climate?l.temp-target:0;
    level=c.on?(c.mode==FanOnly || c.speedOverride ? c.level : constrain(int(ceilf(error))+1,1,4)):0;
    int wanted=c.on&&c.mode!=FanOnly?constrain(int(error*32),0,maxTecDuty):0;
    if (c.critical) {
      level = 4;
      wanted = maxTecDuty;
    }
    if (inhibit & (CurrentLimit | BatteryLimit)) level = min(level, 1);
    const bool heatsinkOn = outputsReady && (wanted > 0 || duty > 0 ||
        (fresh && r.cold > heatsinkStartC));
    if (inhibit != 0) duty = 0;
    else if (wanted <= duty) duty = wanted;
    else if (now - rampAt >= 200) { duty = min(duty + 2, wanted); rampAt = now; }
    const int hotDuty = heatsinkOn ? 255 : 0;
    if(!outputsReady) level=0;
    if(outputsReady) {
      ledcWrite(heatsinkFan,hotDuty);
      ledcWrite(peltier,duty);
      ledcWrite(userFan,fanDuty[level]);
    }
    const bool batteryFresh = hasRemote && now - r.at <= BatteryConfig::staleAfterMs;
    Report report{l,c,fresh ? r.cold : NAN,batteryFresh ? r.hours : NAN,level,duty,hotDuty,inhibit};
    if(!localFresh) report.local.bpm=NAN;
    if(!climate) report.local.temp=report.local.humidity=NAN;
    xQueueOverwrite(reportQueue,&report);
    ulTaskNotifyTake(pdTRUE,pdMS_TO_TICKS(25));
  }
}
void gatewayBegin() {
  using namespace Config;
  BatteryMonitor::begin();
  remoteQueue=xQueueCreate(1,sizeof(Remote)); localQueue=xQueueCreate(1,sizeof(Local));
  reportQueue=xQueueCreate(1,sizeof(Report));
  if(!remoteQueue||!localQueue||!reportQueue) abort();
  if(validPin(peltier)&&validPin(userFan)&&validPin(heatsinkFan)&&
     peltier!=userFan&&peltier!=heatsinkFan&&userFan!=heatsinkFan) {
    outputsReady=ledcAttach(peltier,pwmHz,8)&&ledcAttach(userFan,pwmHz,8)&&ledcAttach(heatsinkFan,pwmHz,8);
  }
  if(xTaskCreate(control,"cooling",4096,nullptr,4,&controlHandle)!=pdPASS) abort();
  if(xTaskCreate(receive,"UART",6144,nullptr,3,nullptr)!=pdPASS ||
     xTaskCreate(acquire,"sensors",4096,nullptr,2,nullptr)!=pdPASS ||
     xTaskCreate(cloudTask,"NETPIE",8192,nullptr,1,nullptr)!=pdPASS) abort();
}


