#include "KY039.h"

static uint8_t pulsePin;

static volatile float currentBPM = 0;
static volatile bool fingerDetected = false;

static portMUX_TYPE pulseMux = portMUX_INITIALIZER_UNLOCKED;

static void pulseTask(void *parameter) {
  float baseline = 0;
  float envelope = 0;

  bool initialized = false;
  bool aboveThreshold = false;

  unsigned long lastBeatTime = 0;

  unsigned long intervals[5] = {0};
  int intervalIndex = 0;
  int intervalCount = 0;

  TickType_t lastWakeTime = xTaskGetTickCount();

  while (true) {
    int raw = analogRead(pulsePin);

    if (!initialized) {
      baseline = raw;
      initialized = true;
    }

    baseline += 0.01f * (raw - baseline);

    float deviation = fabsf(raw - baseline);

    envelope += 0.05f * (deviation - envelope);

    float threshold = max(10.0f, envelope * 0.7f);

    bool detected = envelope > 12.0f;

    unsigned long now = millis();

    if (deviation > threshold && !aboveThreshold) {
      aboveThreshold = true;

      if (detected && lastBeatTime != 0) {
        unsigned long interval = now - lastBeatTime;

        if (interval >= 300 && interval <= 2000) {
          intervals[intervalIndex] = interval;
          intervalIndex = (intervalIndex + 1) % 5;

          if (intervalCount < 5) {
            intervalCount++;
          }

          unsigned long total = 0;

          for (int i = 0; i < intervalCount; i++) {
            total += intervals[i];
          }

          float bpm = 60000.0f / (total / (float)intervalCount);

          portENTER_CRITICAL(&pulseMux);
          currentBPM = bpm;
          portEXIT_CRITICAL(&pulseMux);
        }
      }

      if (detected) {
        lastBeatTime = now;
      }
    }

    if (deviation < threshold * 0.5f) {
      aboveThreshold = false;
    }

    if (lastBeatTime != 0 && now - lastBeatTime > 3000) {
      lastBeatTime = 0;
      intervalCount = 0;
      intervalIndex = 0;

      portENTER_CRITICAL(&pulseMux);
      currentBPM = 0;
      portEXIT_CRITICAL(&pulseMux);
    }

    portENTER_CRITICAL(&pulseMux);
    fingerDetected = detected;
    portEXIT_CRITICAL(&pulseMux);

    vTaskDelayUntil(&lastWakeTime, pdMS_TO_TICKS(10));
  }
}

void beginKY039(uint8_t pin) {
  pulsePin = pin;

  analogReadResolution(12);
  analogSetPinAttenuation(pulsePin, ADC_11db);

  xTaskCreatePinnedToCore(
    pulseTask,
    "PulseTask",
    4096,
    nullptr,
    2,
    nullptr,
    1
  );
}

float getKY039BPM() {
  float bpm;

  portENTER_CRITICAL(&pulseMux);
  bpm = currentBPM;
  portEXIT_CRITICAL(&pulseMux);

  return bpm;
}

bool isKY039FingerDetected() {
  bool detected;

  portENTER_CRITICAL(&pulseMux);
  detected = fingerDetected;
  portEXIT_CRITICAL(&pulseMux);

  return detected;
}