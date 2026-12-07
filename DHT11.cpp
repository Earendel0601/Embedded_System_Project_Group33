#include "DHT11.h"

bool waitForLevel(uint8_t pin, uint8_t level, unsigned long timeout) {
  unsigned long start = micros();

  while (digitalRead(pin) != level) {
    if (micros() - start > timeout) {
      return false;
    }
  }

  return true;
}

bool readDHT11(uint8_t pin, float &humidity, float &temperature) {
  uint8_t data[5] = {0, 0, 0, 0, 0};

  pinMode(pin, OUTPUT);
  digitalWrite(pin, LOW);
  delay(20);

  digitalWrite(pin, HIGH);
  delayMicroseconds(30);

  pinMode(pin, INPUT_PULLUP);

  if (!waitForLevel(pin, LOW, 100)) return false;
  if (!waitForLevel(pin, HIGH, 100)) return false;
  if (!waitForLevel(pin, LOW, 100)) return false;

  for (int i = 0; i < 40; i++) {
    if (!waitForLevel(pin, HIGH, 100)) return false;

    unsigned long start = micros();

    if (!waitForLevel(pin, LOW, 100)) return false;

    unsigned long duration = micros() - start;

    data[i / 8] <<= 1;

    if (duration > 40) {
      data[i / 8] |= 1;
    }
  }

  uint8_t checksum = data[0] + data[1] + data[2] + data[3];

  if (checksum != data[4]) return false;

  humidity = data[0] + data[1] * 0.1;
  temperature = data[2] + data[3] * 0.1;

  return true;
}