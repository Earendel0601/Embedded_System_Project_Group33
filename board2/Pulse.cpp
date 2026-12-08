#include "Pulse.h"
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>
#include <Wire.h>
#include <MAX30105.h>
#include <spo2_algorithm.h>
#include <string.h>

namespace {
constexpr size_t windowSize = 100;
constexpr size_t updateSamples = 25;
constexpr uint32_t sampleTimeoutMs = 400;
QueueHandle_t latestReading = nullptr;

void sampleTask(void*) {
  MAX30105 sensor;
  uint32_t ir[windowSize];
  uint32_t red[windowSize];
  if (!Wire.begin(Config::sdaPin, Config::sclPin, 100000)) {
    vTaskDelete(nullptr);
    return;
  }
  Wire.setTimeOut(20);
  for (;;) {
    if (!sensor.begin(Wire, I2C_SPEED_STANDARD, 0x57)) {
      PulseReading missing;
      missing.atMs = millis();
      xQueueOverwrite(latestReading, &missing);
      vTaskDelay(pdMS_TO_TICKS(2000));
      continue;
    }
    // 100 conversions/s with 4x FIFO averaging gives the algorithm 25 samples/s.
    sensor.setup(Config::pulseLedAmplitude, 4, 2, 100, 411, 4096);
    size_t count = 0;
    uint32_t lastSample = millis();
    PulseReading reading;
    reading.online = true;
    reading.atMs = lastSample;
    xQueueOverwrite(latestReading, &reading);
    for (;;) {
      const uint32_t now = millis();
      const uint16_t samples = sensor.check();
      // SparkFun stores four entries internally. Discard an overrun batch.
      if (samples >= STORAGE_SIZE) {
        while (sensor.available()) sensor.nextSample();
        count = 0;
        lastSample = now;
        reading = PulseReading{};
        reading.online = true;
        reading.atMs = now;
        xQueueOverwrite(latestReading, &reading);
      }
      while (sensor.available()) {
        const uint32_t irSample = sensor.getFIFOIR();
        const uint32_t redSample = sensor.getFIFORed();
        sensor.nextSample();
        lastSample = now;
        if (irSample < Config::fingerMinIr || irSample >= 260000 || redSample >= 260000) {
          count = 0;
          reading = PulseReading{};
          reading.online = true;
        } else {
          ir[count] = irSample;
          red[count++] = redSample;
          if (count == windowSize) {
            int32_t spo2, bpm;
            int8_t spo2Valid, bpmValid;
            maxim_heart_rate_and_oxygen_saturation(ir, windowSize, red, &spo2, &spo2Valid,
                                                  &bpm, &bpmValid);
            reading.bpm = bpmValid && bpm > 0 ? static_cast<float>(bpm) : NAN;
            reading.spo2 = spo2Valid && spo2 > 0 && spo2 <= 100 ? static_cast<float>(spo2) : NAN;
            count -= updateSamples;
            memmove(ir, ir + updateSamples, count * sizeof(ir[0]));
            memmove(red, red + updateSamples, count * sizeof(red[0]));
          }
        }
        reading.atMs = now;
        xQueueOverwrite(latestReading, &reading);
      }
      if (now - lastSample > sampleTimeoutMs) {
        PulseReading missing;
        missing.atMs = now;
        xQueueOverwrite(latestReading, &missing);
        vTaskDelay(pdMS_TO_TICKS(2000));
        break;
      }
      vTaskDelay(pdMS_TO_TICKS(10) > 0 ? pdMS_TO_TICKS(10) : 1);
    }
  }
}
}

bool Pulse::begin() {
  latestReading = xQueueCreate(1, sizeof(PulseReading));
  if (latestReading == nullptr) return false;
  if (xTaskCreate(sampleTask, "MAX30102", 4096, nullptr, 2, nullptr) == pdPASS) return true;
  vQueueDelete(latestReading);
  latestReading = nullptr;
  return false;
}

void Pulse::poll(Readings& data) {
  if (latestReading) xQueuePeek(latestReading, &data.pulse, 0);
  if (millis() - data.pulse.atMs > 2000) data.pulse = PulseReading{};
}
