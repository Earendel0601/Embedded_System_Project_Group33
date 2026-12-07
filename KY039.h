#ifndef KY039_H
#define KY039_H

#include <Arduino.h>

void beginKY039(uint8_t pin);
float getKY039BPM();
bool isKY039FingerDetected();

#endif