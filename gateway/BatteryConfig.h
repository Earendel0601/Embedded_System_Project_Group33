#pragma once

#include <stdint.h>

namespace BatteryConfig {
constexpr uint8_t seriesCells = 3;
constexpr uint8_t parallelCells = 1;
constexpr float cellCapacityAh = 5.0f;  // Samsung 50S typical standard-discharge capacity.
constexpr float usableCapacityAh = cellCapacityAh * parallelCells;
constexpr float fullCellVoltage = 4.20f;
constexpr float fullPackVoltage = fullCellVoltage * seriesCells;
constexpr float emptyEstimateCellVoltage = 3.30f;  // Approximate usable-empty reference under load.
constexpr float emptyEstimatePackVoltage = emptyEstimateCellVoltage * seriesCells;
constexpr float runtimeMinCurrentA = 0.10f;
constexpr float runtimeReferenceCurrentA = 1.0f;  // Reference load when discharge cannot be measured reliably.
constexpr float runtimeAverageMs = 60000.0f;
constexpr float fullVoltageToleranceBelow = 0.30f;  // Plausibility check for manual FULL.
constexpr float fullVoltageToleranceAbove = 0.15f;
constexpr float maxMeasuredCurrentA = 20.0f;  // ACS712-20A used on board 1.
constexpr float chargeEfficiency = 1.0f;  // Tune only if charging passes through the ACS712.

constexpr int uartRxPin = 34;
constexpr uint32_t baud = 115200;
constexpr uint32_t board1TimeoutMs = 3500;  // Board 1 sends roughly every 1000 ms.
constexpr uint32_t maxSampleGapMs = 7500;   // Battery integration gap limit.
constexpr uint32_t staleAfterMs = 15000;
constexpr uint32_t saveIntervalMs = 60000;
constexpr bool usbReplay = false;  // true: paste sensor JSON into Serial Monitor.

// Leave one placeholder until you have at least two measured points for this pack.
struct OcvPoint { float packV; float percent; };
constexpr OcvPoint restCurve[] = {{0.0f, 0.0f}};
constexpr float restMaxCurrentA = 0.10f;
constexpr float restMaxVoltageSwingV = 0.06f;
constexpr uint32_t restDurationMs = 30u * 60u * 1000u;

static_assert(usableCapacityAh > 0.0f && seriesCells > 0 && parallelCells > 0,
              "Set a positive capacity and cell count");
static_assert(emptyEstimateCellVoltage > 0.0f && emptyEstimateCellVoltage < fullCellVoltage,
              "Set an empty estimate voltage below the full cell voltage");
static_assert(chargeEfficiency > 0.0f && chargeEfficiency <= 1.0f,
              "Charge efficiency must be greater than 0 and at most 1");
static_assert(runtimeReferenceCurrentA > runtimeMinCurrentA,
              "Set a reference load above the minimum measurable discharge current");
}
