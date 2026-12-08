#include "Gateway.h"
#include "GatewayConfig.h"
#include "BatteryMonitor.h"
#include "BatteryConfig.h"
#include "Pulse.h"
#include "DHT11.h"
#include "RiskMonitor.h"

QueueHandle_t remoteQueue, reportQueue;
static QueueHandle_t localQueue;
static TaskHandle_t controlHandle;
static bool outputsReady;
static portMUX_TYPE commandLock = portMUX_INITIALIZER_UNLOCKED;
static Command requested;
static uint32_t criticalStartedAt;
static constexpr uint32_t commandNotification = 1u << 0;
static constexpr uint32_t faultNotification = 1u << 1;
static constexpr uint16_t board1StartupCurrentZero = 1u << 9;  // Board 1's UART status bit.

static void IRAM_ATTR faultInterrupt() {
  BaseType_t wake = pdFALSE;
  xTaskNotifyFromISR(controlHandle, faultNotification, eSetBits, &wake);
  if (wake) portYIELD_FROM_ISR();
}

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
  if (update.ignoreBoard1Fault >= 0) requested.ignoreBoard1Fault = update.ignoreBoard1Fault != 0;
  portEXIT_CRITICAL(&commandLock);
  xTaskNotify(controlHandle, commandNotification, eSetBits);
}
static void acquire(void*) {
  Readings optical;
  float lastValidExternalTemp = NAN;
  Pulse::begin();
  for(;;) {
    Local l{NAN,NAN,NAN,millis()};
    if (!readDHT11(Config::dhtPin, l.humidity, l.externalTemp)) {
      l.humidity = l.externalTemp = NAN;
    }
    if (isfinite(l.externalTemp)) lastValidExternalTemp = l.externalTemp;
    l.lastValidExternalTemp = lastValidExternalTemp;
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
  if (!isfinite(remote.amps) || !isfinite(remote.volts) || !isfinite(remote.hot)) {
    inhibit |= CutoffReadingUnavailable;
  }
  if (remote.amps > currentLimit) inhibit |= CurrentLimit;
  if (remote.volts < lowVoltage) inhibit |= BatteryLimit;
  if (remote.hot > heatsinkCutoffC) inhibit |= HeatsinkOverTemp;
  return inhibit;
}

static void printPeltierFault(uint16_t inhibit, const Command& command,
                              const Remote& remote, bool fresh) {
  if (inhibit == 0) {
    Serial.printf("[FAULT] Peltier protection cleared (mode=%s).\n", coolingModeName(command));
    return;
  }

  String reasons;
  for (const auto& reason : peltierInhibitReasons) {
    if (!(inhibit & reason.bit)) continue;
    if (reasons.length()) reasons += ',';
    reasons += reason.name;
  }
  if (!fresh) {
    Serial.printf("[FAULT] Peltier PWM=0 mode=%s reasons=%s\n",
                  coolingModeName(command), reasons.c_str());
    return;
  }
  Serial.printf("[FAULT] Peltier PWM=0 mode=%s reasons=%s board1_seq=%lu V=%.3f A=%.3f hot_c=%.2f cold_c=%.2f fault_flags=%lu fault_latched=%lu\n",
                coolingModeName(command), reasons.c_str(), static_cast<unsigned long>(remote.powerFrame.sequence),
                remote.powerFrame.voltageV, remote.powerFrame.currentA,
                remote.hot, remote.cold, static_cast<unsigned long>(remote.flags),
                static_cast<unsigned long>(remote.latched));
}

static void control(void*) {
  using namespace Config;
  Remote r{}; Local l{};
  int level=0, duty=0;
  uint32_t rampAt=0;
  uint32_t notifications = 0;
  uint16_t previousInhibit = 0;
  bool hadFaultDetails = false;
  uint32_t previousFlags = 0;
  uint32_t previousLatched = 0;
  RiskMonitor risk;
  bool wasCritical = false;
  uint32_t criticalEventSequence = 0;
  const uint32_t controlStartedAt = millis();
  for(;;) {
    const bool faultHigh = digitalRead(faultInputPin) == HIGH;
    const bool faultEdge = (notifications & faultNotification) != 0;
    const Command c = coolingCommand();
    const bool faultBlocksPeltier = !c.ignoreBoard1Fault && (faultHigh || faultEdge);
    if (faultBlocksPeltier && duty > 0) {
      duty = 0;
      ledcWrite(peltier, 0);
    }
    const bool hasRemote = xQueuePeek(remoteQueue, &r, 0);
    const bool hasLocal = xQueuePeek(localQueue, &l, 0);
    const uint32_t now = millis();
    bool fresh=hasRemote && now-r.at<BatteryConfig::board1TimeoutMs;
    // Leave the cooling loads off if Board 2 boots during Board 1's zero measurement.
    const bool waitingForStartupFrame = !hasRemote && faultHigh &&
        now - controlStartedAt < BatteryConfig::board1TimeoutMs;
    const bool startupZero = (fresh && (r.flags & board1StartupCurrentZero)) || waitingForStartupFrame;
    bool localFresh=hasLocal && now-l.at<6000;
    const float internalTemp = fresh ? r.internalTemp : NAN;
    const bool thermostatActive = c.on && !c.critical &&
        (c.mode == Automatic || c.mode == UserSelect);
    const bool coldSideAvailable = fresh && isfinite(r.cold);
    uint16_t inhibit = peltierInhibit(r, fresh);
    if (faultBlocksPeltier) inhibit |= Board1FaultLine;
    if (thermostatActive && fresh && !coldSideAvailable) inhibit |= CutoffReadingUnavailable;
    float target=c.mode==UserSelect?c.target:autoTarget;
    float error=isfinite(internalTemp)?internalTemp-target:0;
    level=c.on?(c.mode==FanOnly || c.speedOverride ? c.level : constrain(int(ceilf(error))+1,1,4)):0;
    int wanted = thermostatActive && coldSideAvailable && r.cold >= coldSideStopC
        ? maxTecDuty : 0;
    if (c.critical) {
      level = 4;
      wanted = maxTecDuty;
    }
    if (inhibit & (CurrentLimit | BatteryLimit)) level = min(level, 1);
    // Keep airflow available when the heatsink temperature cannot be verified.
    const bool heatsinkOn = outputsReady && !startupZero && (wanted > 0 || duty > 0 ||
        !fresh || !isfinite(r.hot) || r.hot > heatsinkStartC);
    if (inhibit != 0 || startupZero) duty = 0;
    else if (wanted <= duty) duty = wanted;
    else if (now - rampAt >= 200) { duty = min(duty + 2, wanted); rampAt = now; }
    const int hotDuty = heatsinkOn ? 255 : 0;
    if (!outputsReady || startupZero) level = 0;
    if(outputsReady) {
      ledcWrite(heatsinkFan,hotDuty);
      ledcWrite(peltier,duty);
      ledcWrite(userFan,fanDuty[level]);
    }
    const bool batteryFresh = hasRemote && now - r.at <= BatteryConfig::staleAfterMs;
    const AiStatus aiStatus = risk.update(now, internalTemp, localFresh ? l.externalTemp : NAN,
                                          localFresh ? l.bpm : NAN, level);
    const bool critical = aiStatus == AiStatus::Critical || c.critical;
    if (critical && !wasCritical) ++criticalEventSequence;
    wasCritical = critical;
    Report report{l, c, internalTemp, fresh ? r.cold : NAN, fresh ? r.hot : NAN,
                  batteryFresh ? r.hours : NAN, batteryFresh && r.runtimeUsesReference,
                  level, duty, wanted, hotDuty, inhibit, faultHigh,
                  batteryFresh ? r.batteryPercent : NAN, aiStatus, criticalEventSequence};
    if (!localFresh) report.local.bpm = report.local.humidity = report.local.externalTemp = NAN;
    xQueueOverwrite(reportQueue,&report);
    const bool hasFaultDetails = (inhibit & Board1FaultLine) && fresh;
    if (inhibit != previousInhibit ||
        (hasFaultDetails && (!hadFaultDetails || r.flags != previousFlags || r.latched != previousLatched))) {
      printPeltierFault(inhibit, c, r, fresh);
    }
    previousInhibit = inhibit;
    hadFaultDetails = hasFaultDetails;
    previousFlags = r.flags;
    previousLatched = r.latched;
    notifications = 0;
    xTaskNotifyWait(0, UINT32_MAX, &notifications, pdMS_TO_TICKS(25));
  }
}
void gatewayBegin() {
  using namespace Config;
  BatteryMonitor::begin();
  pinMode(faultInputPin, INPUT);
  remoteQueue=xQueueCreate(1,sizeof(Remote)); localQueue=xQueueCreate(1,sizeof(Local));
  reportQueue=xQueueCreate(1,sizeof(Report));
  if(!remoteQueue||!localQueue||!reportQueue) abort();
  if(validPin(peltier)&&validPin(userFan)&&validPin(heatsinkFan)&&
     peltier!=userFan&&peltier!=heatsinkFan&&userFan!=heatsinkFan) {
    outputsReady=ledcAttach(peltier,pwmHz,8)&&ledcAttach(userFan,pwmHz,8)&&ledcAttach(heatsinkFan,pwmHz,8);
  }
  if(xTaskCreate(control,"cooling",4096,nullptr,4,&controlHandle)!=pdPASS) abort();
  attachInterrupt(digitalPinToInterrupt(faultInputPin), faultInterrupt, RISING);
  if(xTaskCreate(receive,"UART",6144,nullptr,3,nullptr)!=pdPASS ||
     xTaskCreate(acquire,"sensors",4096,nullptr,2,nullptr)!=pdPASS ||
     xTaskCreate(cloudTask,"NETPIE",8192,nullptr,1,nullptr)!=pdPASS) abort();
}


