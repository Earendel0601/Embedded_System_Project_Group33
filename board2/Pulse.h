#pragma once

#include "Readings.h"

namespace Pulse {
bool begin();
void poll(Readings& data);
}
