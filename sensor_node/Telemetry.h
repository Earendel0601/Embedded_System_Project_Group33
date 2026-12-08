#pragma once

#include "Readings.h"

namespace Telemetry {
void send(const Readings& data, uint8_t dsCount, uint16_t faults, uint16_t latched,
          uint32_t now);
void printAdc(float zeroMv);
}
