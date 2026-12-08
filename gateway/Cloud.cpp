#include "Gateway.h"
#include "GatewayConfig.h"
#include "BatteryConfig.h"
#include "RiskMonitor.h"
#include <ArduinoJson.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <MQTT.h>
#include <esp_random.h>
#include <time.h>

namespace {
constexpr uint32_t publishIntervalMs = 5000;
constexpr uint32_t publishRetryIntervalMs = 1000;
constexpr uint32_t reconnectIntervalMs = 10000;
WiFiClientSecure tls;
MQTTClient mqtt(2048);

void command(String& topic, String& payload) {
  if (topic != "@msg/cooling") return;
  JsonDocument doc;
  if (deserializeJson(doc, payload)) return;
  CommandUpdate update;
  if (doc["on"].is<bool>()) update.on = doc["on"].as<bool>();
  if (doc["mode"].is<int>()) update.mode = doc["mode"].as<int>();
  if (doc["level"].is<int>()) update.level = doc["level"].as<int>();
  if (doc["target"].is<float>()) update.target = doc["target"].as<float>();
  updateCoolingCommand(update);
}

void putReading(JsonObject data, const char* key, float value) {
  if (isfinite(value)) data[key] = value;
  else data[key] = nullptr;
}

bool publishDashboard(const Report& report, uint32_t bootId) {
  JsonDocument doc;
  auto data = doc["data"].to<JsonObject>();
  data["cooling_mode"] = coolingModeName(report.command);
  data["ai_status"] = report.command.critical ? "critical_simulated" : aiStatusName(report.aiStatus);
  char eventId[18];
  if (report.criticalEventSequence) {
    // Keep the latest alert in the shadow payload even if Critical clears while offline.
    snprintf(eventId, sizeof(eventId), "%08lx-%08lx",
             static_cast<unsigned long>(bootId),
             static_cast<unsigned long>(report.criticalEventSequence));
    data["critical_event_id"] = eventId;
  }
  putReading(data, "internal_temp", report.internalTemp);
  putReading(data, "external_temp", report.local.externalTemp);
  putReading(data, "hum_in", report.local.humidity);
  putReading(data, "heart_bpm", report.local.bpm);
  putReading(data, "cooling_temp_c", report.coolingTemp);
  putReading(data, "heatsink_temp_c", report.heatsinkTemp);
  putReading(data, "hours_left", report.hoursLeft);
  putReading(data, "battery_pct", report.batteryPercent);
  char runtime[48] = "Unavailable";
  if (isfinite(report.hoursLeft)) {
    if (report.runtimeUsesReference) {
      snprintf(runtime, sizeof(runtime), "%.2f h at %.2g A ref.",
               report.hoursLeft, BatteryConfig::runtimeReferenceCurrentA);
    } else {
      snprintf(runtime, sizeof(runtime), "%.2f h", report.hoursLeft);
    }
  }
  data["battery_runtime_display"] = runtime;
  String payload;
  serializeJson(doc, payload);
  return mqtt.publish("@shadow/data/update", payload, false, 1);
}
}

void cloudTask(void*) {
  using namespace Config;
  if (*ssid) WiFi.begin(ssid, wifiPass);
  const bool cloudConfigured = *ssid && *device && *token && *rootCA;
  if (cloudConfigured) {
    configTime(0, 0, "pool.ntp.org");
    tls.setCACert(rootCA);
    mqtt.begin("broker.netpie.io", 8883, tls);
    mqtt.onMessage(command);
  } else {
    Serial.println("NETPIE offline: set ssid, device, token and rootCA in GatewayConfig.h.");
  }
  bool wifiAnnounced = false;
  uint32_t attempted = millis() - reconnectIntervalMs;
  uint32_t sent = millis() - publishIntervalMs;
  uint32_t lastPublishAttempt = millis() - publishRetryIntervalMs;
  const uint32_t bootId = esp_random();
  AiStatus publishedAiStatus = AiStatus::Inactive;
  bool publishedSimulation = false;
  uint32_t publishedEventSequence = 0;
  for (;;) {
    const uint32_t now = millis();
    const bool wifiConnected = WiFi.status() == WL_CONNECTED;
    if (wifiConnected && !wifiAnnounced) {
      Serial.println(String("Wi-Fi connected. IP ") + WiFi.localIP().toString());
      wifiAnnounced = true;
    }
    if (wifiConnected && cloudConfigured && time(nullptr) > 1700000000) {
      if (!mqtt.connected() && now - attempted >= reconnectIntervalMs) {
        attempted = now;
        if (mqtt.connect(device, token, secret)) mqtt.subscribe("@msg/cooling", 1);
      }
      if (mqtt.connected()) {
        mqtt.loop();
        Report report{};
        if (now - lastPublishAttempt >= publishRetryIntervalMs &&
            xQueuePeek(reportQueue, &report, 0) &&
            (now - sent >= publishIntervalMs || report.aiStatus != publishedAiStatus ||
             report.command.critical != publishedSimulation ||
             report.criticalEventSequence != publishedEventSequence)) {
          lastPublishAttempt = now;
          if (publishDashboard(report, bootId)) {
            sent = now;
            publishedAiStatus = report.aiStatus;
            publishedSimulation = report.command.critical;
            publishedEventSequence = report.criticalEventSequence;
          }
        }
      }
    }
    vTaskDelay(pdMS_TO_TICKS(100));
  }
}
