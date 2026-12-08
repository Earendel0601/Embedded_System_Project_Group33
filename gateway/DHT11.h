#ifndef DHT11_H
#define DHT11_H

#include <Arduino.h>

bool readDHT11(uint8_t pin, float &humidity, float &temperature);

#endif