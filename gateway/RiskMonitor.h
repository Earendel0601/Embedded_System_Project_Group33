#pragma once

#include <math.h>
#include <stdint.h>
#include "mlp_infer.h"

enum class AiStatus { Inactive = -1, Normal, Warning, Danger, Critical };

inline const char* aiStatusName(AiStatus status) {
  switch (status) {
    case AiStatus::Normal: return "normal";
    case AiStatus::Warning: return "warning";
    case AiStatus::Danger: return "danger";
    case AiStatus::Critical: return "critical";
    default: return "inactive";
  }
}

class RiskMonitor {
 public:
  AiStatus update(uint32_t now, float internalTemp, float ambientTemp, float bpm, int fanLevel) {
    const bool sampleDue = !started || now - sampledAt >= sampleIntervalMs;
    const bool ready = isfinite(bpm) && bpm > 0 && isfinite(internalTemp);
    if (!ready) status = AiStatus::Inactive;
    if (!sampleDue && (!ready || status != AiStatus::Inactive)) return status;

    if (!started) {
      started = true;
      startedAt = now;
    }
    if (sampleDue) {
      sampledAt = now;
      const float previous = history[index];
      tempChange = full && isfinite(previous) && isfinite(internalTemp)
          ? internalTemp - previous : MEAN[3];
      history[index] = internalTemp;
      index = (index + 1) % historySize;
      if (index == 0) full = true;
    }
    if (!ready) return status;

    // Use the training means for internal humidity and motion, which Board 2 cannot measure.
    const float inputs[N_IN] = {
        internalTemp,
        MEAN[1],
        isfinite(ambientTemp) ? ambientTemp : MEAN[2],
        tempChange,
        MEAN[4],
        fminf(fanLevel, 2.0f),
        fminf((now - startedAt) / 60000.0f, 20.75f),
    };
    status = static_cast<AiStatus>(mlp_predict(inputs));
    return status;
  }

 private:
  static constexpr uint32_t sampleIntervalMs = 2000;
  static constexpr unsigned historySize = 60000 / sampleIntervalMs;
  float history[historySize]{};
  float tempChange = MEAN[3];
  unsigned index = 0;
  bool full = false;
  bool started = false;
  uint32_t startedAt = 0;
  uint32_t sampledAt = 0;
  AiStatus status = AiStatus::Inactive;
};
