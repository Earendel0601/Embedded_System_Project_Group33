#include "Gateway.h"
#include "GatewayConfig.h"
#include <ArduinoJson.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <MQTT.h>
#include <time.h>

namespace {
constexpr uint32_t publishIntervalMs = 5000;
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

void publishDashboard(const Report& report) {
  JsonDocument doc;
  auto data = doc["data"].to<JsonObject>();
  data["cooling_mode"] = coolingModeName(report.command);
  putReading(data, "temp_in", report.local.temp);
  putReading(data, "heart_bpm", report.local.bpm);
  putReading(data, "cooling_temp_c", report.coolingTemp);
  putReading(data, "hours_left", report.hoursLeft);
  String payload;
  serializeJson(doc, payload);
  mqtt.publish("@shadow/data/update", payload, false, 1);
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
        if (now - sent >= publishIntervalMs && xQueuePeek(reportQueue, &report, 0)) {
          publishDashboard(report);
          sent = now;
        }
      }
    }
    vTaskDelay(pdMS_TO_TICKS(100));
  }
}
