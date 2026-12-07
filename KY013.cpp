#include "KY013.h"
#include <math.h>

static const float R_FIXED = 10000.0;
static const float R_NOMINAL = 10000.0;
static const float B_COEF = 3950.0;
static const float T_NOMINAL = 298.15;
static const float VCC = 3.3;
static const float OFFSET_C = 0.0;

bool readKY013(uint8_t pin, float &temperature, float &voltage) {
  uint32_t totalMilliVolts = 0;

  for (int i = 0; i < 16; i++) {
    totalMilliVolts += analogReadMilliVolts(pin);
  }

  float mv = totalMilliVolts / 16.0;
  voltage = mv / 1000.0;

  if (voltage <= 0.01 || voltage >= VCC - 0.01) {
    return false;
  }

  float resistance = R_FIXED * voltage / (VCC - voltage);

  float tempK = 1.0 / (
    log(resistance / R_NOMINAL) / B_COEF
    + 1.0 / T_NOMINAL
  );

  temperature = tempK - 273.15 + OFFSET_C;

  return true;
}