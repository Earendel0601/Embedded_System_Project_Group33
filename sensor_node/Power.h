#pragma once

#include <Preferences.h>
#include "Readings.h"

namespace Power {
void begin(Preferences& config);
void poll(Readings& data);
bool startZero();
bool calibrateVoltage(float referenceV, const Readings& data);
float zeroOffsetMv();
}
