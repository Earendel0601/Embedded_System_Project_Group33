#ifndef KY013_H
#define KY013_H

#include <Arduino.h>

bool readKY013(uint8_t pin, float &temperature, float &voltage);

#endif