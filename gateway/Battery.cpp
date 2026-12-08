#include "Battery.h"
#include "BatteryConfig.h"
#include <stddef.h>

namespace {
using namespace BatteryConfig;

Battery::Sample last{};
uint32_t lastReceivedAt = 0;
bool haveSample = false;
bool skipNextIntegral = false;
bool gap = false;
float remaining = NAN;
float averageCurrent = NAN;

bool resting = false;
uint32_t restStartedAt = 0;
float restMinV = NAN;
float restMaxV = NAN;

float percentFromVoltage(float voltageV) {
  constexpr size_t pointCount = sizeof(restCurve) / sizeof(restCurve[0]);
  if (pointCount < 2) return NAN;
  for (size_t i = 0; i < pointCount; ++i) {
    const auto& point = restCurve[i];
    if (!isfinite(point.packV) || point.packV <= 0.0f ||
        !(point.percent >= 0.0f && point.percent <= 100.0f)) return NAN;
    if (i > 0 && (point.packV <= restCurve[i - 1].packV ||
                  point.percent <= restCurve[i - 1].percent)) return NAN;
  }
  if (voltageV < restCurve[0].packV || voltageV > restCurve[pointCount - 1].packV) return NAN;
  for (size_t i = 1; i < pointCount; ++i) {
    const auto& lower = restCurve[i - 1];
    const auto& upper = restCurve[i];
    if (voltageV <= upper.packV) {
      return lower.percent + (upper.percent - lower.percent) *
          (voltageV - lower.packV) / (upper.packV - lower.packV);
    }
  }
  return NAN;
}

bool freshSample(uint32_t now, uint32_t maxAge) {
  return haveSample && now - lastReceivedAt <= maxAge;
}

float restEstimate() {
  if (!resting || last.uptimeMs - restStartedAt < restDurationMs) return NAN;
  return percentFromVoltage(last.voltageV);
}

void updateRest(bool continuous) {
  if (!isfinite(last.voltageV) || !isfinite(last.currentA) ||
      fabsf(last.currentA) > restMaxCurrentA) {
    resting = false;
    return;
  }
  if (resting && continuous) {
    restMinV = fminf(restMinV, last.voltageV);
    restMaxV = fmaxf(restMaxV, last.voltageV);
    if (restMaxV - restMinV <= restMaxVoltageSwingV) return;
  }
  resting = true;
  restStartedAt = last.uptimeMs;
  restMinV = restMaxV = last.voltageV;
}

float effectiveCurrent(float currentA) {
  return currentA < 0.0f ? currentA * chargeEfficiency : currentA;
}
}

void Battery::restore(float remainingAh) {
  if (remainingAh >= 0.0f && remainingAh <= usableCapacityAh) {
    remaining = remainingAh;
    gap = true;  // Usage while the receiver was off is unknown.
  }
}

bool Battery::update(Sample sample, uint32_t receivedAtMs) {
  const uint32_t elapsed = sample.uptimeMs - last.uptimeMs;
  const uint32_t sequenceDelta = sample.sequence - last.sequence;
  if (haveSample && elapsed == 0 && sequenceDelta == 0) return false;

  if (!isfinite(sample.voltageV) || sample.voltageV <= 0.0f) sample.voltageV = NAN;
  if (!isfinite(sample.currentA) || fabsf(sample.currentA) > maxMeasuredCurrentA) sample.currentA = NAN;

  const bool continuous = sequenceDelta == 1 && elapsed <= maxSampleGapMs &&
      freshSample(receivedAtMs, maxSampleGapMs);
  const bool goodCurrent = isfinite(last.currentA) && isfinite(sample.currentA);
  if (!goodCurrent || !continuous || last.currentA <= runtimeMinCurrentA) {
    averageCurrent = sample.currentA;
  } else {
    averageCurrent += elapsed / (runtimeAverageMs + elapsed) * (sample.currentA - averageCurrent);
  }
  if (haveSample && isfinite(remaining)) {
    if (!continuous || !goodCurrent) {
      gap = true;
    } else if (!skipNextIntegral) {
      const float averageA =
          (effectiveCurrent(last.currentA) + effectiveCurrent(sample.currentA)) * 0.5f;
      const float usedAh = averageA * (elapsed / 3600000.0f);
      remaining = fminf(usableCapacityAh, fmaxf(0.0f, remaining - usedAh));
    }
  }

  last = sample;
  haveSample = true;
  lastReceivedAt = receivedAtMs;
  skipNextIntegral = false;
  updateRest(continuous);
  if (!isfinite(remaining) && isfinite(sample.voltageV)) {
    const float fraction = (sample.voltageV - emptyEstimatePackVoltage) /
        (fullPackVoltage - emptyEstimatePackVoltage);
    remaining = usableCapacityAh * fminf(1.0f, fmaxf(0.0f, fraction));
  }
  return true;
}

Battery::Status Battery::status(uint32_t nowMs) {
  const bool stale = !freshSample(nowMs, staleAfterMs);
  const bool measuredLoad = last.currentA > runtimeMinCurrentA &&
      averageCurrent > runtimeMinCurrentA;
  const bool estimateAvailable = !stale && isfinite(remaining) &&
      (measuredLoad || isfinite(last.voltageV));
  const float loadA = measuredLoad ? averageCurrent : runtimeReferenceCurrentA;
  return {
      stale ? NAN : last.voltageV,
      stale ? NAN : last.currentA,
      remaining,
      100.0f * remaining / usableCapacityAh,
      freshSample(nowMs, maxSampleGapMs) ? restEstimate() : NAN,
      estimateAvailable ? remaining / loadA : NAN,
      estimateAvailable && !measuredLoad,
      stale,
      gap || (isfinite(remaining) && !freshSample(nowMs, maxSampleGapMs)),
  };
}

bool Battery::markFull(uint32_t nowMs) {
  if (!freshSample(nowMs, maxSampleGapMs) || !isfinite(last.voltageV) ||
      last.voltageV < fullPackVoltage - fullVoltageToleranceBelow ||
      last.voltageV > fullPackVoltage + fullVoltageToleranceAbove) return false;
  remaining = usableCapacityAh;
  gap = false;
  skipNextIntegral = true;
  return true;
}

bool Battery::syncAtRest(uint32_t nowMs) {
  if (!freshSample(nowMs, maxSampleGapMs)) return false;
  const float percent = restEstimate();
  if (!isfinite(percent)) return false;
  remaining = usableCapacityAh * percent / 100.0f;
  gap = false;
  return true;
}
