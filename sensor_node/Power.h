#pragma once

#include <Preferences.h>
#include "Readings.h"

namespace Power {
void begin(Preferences& config);
void poll(Readings& data);
void sampleReport(Readings& report);
bool startZero();
float zeroOffsetMv();
}
