
#include <WiFi.h>
#include <PubSubClient.h>
#include <DHT.h>
#include <math.h>

const char* ssid = "Net";
const char* password = "147253618";

const char* mqtt_server = "mqtt.netpie.io";
const int mqtt_port = 1883;

const char* client_id = "5abbf1e1-3658-497f-bce7-8b13e9ec06e0";
const char* token = "c2FDZGBsd7CPsyKAdX4EPCii4PUZ99sN";

const int sensorPin = 4;
const int pulsePin = 5;
const int DHT_PIN = 3;

DHT dht(DHT_PIN, DHT11);

const float R_FIXED = 10000.0;
const float R_NOMINAL = 10000.0;
const float B_COEF = 3950.0;
const float T_NOMINAL = 298.15;
const float OFFSET_C = 0.0;

const int PULSE_THRESHOLD = 20;
const int FINGER_THRESHOLD = 60;
const int PULSE_POLARITY = 1;

WiFiClient espClient;
PubSubClient client(espClient);

float baseline = 0;
float bpm = 0;

float beatIntervals[5];
int intervalIndex = 0;
int intervalCount = 0;

int pulseSamples[200];
int pulseIndex = 0;
bool samplesReady = false;

bool previousAbove = false;

unsigned long lastSample = 0;
unsigned long lastBeat = 0;
unsigned long lastPublish = 0;

void connectWiFi() {
  WiFi.mode(WIFI_STA);
  WiFi.begin(ssid, password);

  Serial.print("Connecting to WiFi");

  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }

  Serial.println("\nWiFi Connected!");
  Serial.println(WiFi.localIP());
}

void connectMQTT() {
  while (!client.connected()) {
    Serial.print("Connecting to NETPIE...");

    if (client.connect(client_id, token, "")) {
      Serial.println("Connected!");
    } else {
      Serial.print("Failed: ");
      Serial.println(client.state());
      delay(2000);
    }
  }
}

void readPulse() {
  unsigned long now = millis();

  if (now - lastSample < 10) {
    return;
  }

  lastSample = now;

  int raw = analogRead(pulsePin);

  pulseSamples[pulseIndex] = raw;
  pulseIndex++;

  if (pulseIndex >= 200) {
    pulseIndex = 0;
    samplesReady = true;
  }

  if (baseline == 0) {
    baseline = raw;
  }

  baseline += 0.02 * (raw - baseline);

  float signal = (raw - baseline) * PULSE_POLARITY;

  int minValue = 4095;
  int maxValue = 0;

  int count = samplesReady ? 200 : pulseIndex;

  for (int i = 0; i < count; i++) {
    if (pulseSamples[i] < minValue) minValue = pulseSamples[i];
    if (pulseSamples[i] > maxValue) maxValue = pulseSamples[i];
  }

  bool fingerDetected = count >= 100 &&
                        (maxValue - minValue) >= FINGER_THRESHOLD;

  bool above = signal > PULSE_THRESHOLD;

  if (fingerDetected && above && !previousAbove) {
    if (lastBeat != 0) {
      unsigned long interval = now - lastBeat;

      if (interval >= 300 && interval <= 2000) {
        float currentBpm = 60000.0 / interval;

        beatIntervals[intervalIndex] = currentBpm;
        intervalIndex = (intervalIndex + 1) % 5;

        if (intervalCount < 5) {
          intervalCount++;
        }

        float total = 0;

        for (int i = 0; i < intervalCount; i++) {
          total += beatIntervals[i];
        }

        bpm = total / intervalCount;
      }
    }

    lastBeat = now;
  }

  previousAbove = above;

  if (!fingerDetected || (lastBeat != 0 && now - lastBeat > 3000)) {
    bpm = 0;
    intervalCount = 0;
    intervalIndex = 0;
    lastBeat = 0;
    previousAbove = false;
  }
}

void readThermistor(float &tempC, float &voltage) {
  long sum = 0;

  for (int i = 0; i < 32; i++) {
    sum += analogReadMilliVolts(sensorPin);
  }

  float mv = sum / 32.0;
  voltage = mv / 1000.0;

  if (voltage <= 0 || voltage >= 3.29) {
    tempC = NAN;
    return;
  }

  float r = R_FIXED * voltage / (3.3 - voltage);

  tempC = 1.0 / (
    log(r / R_NOMINAL) / B_COEF + 1.0 / T_NOMINAL
  ) - 273.15;

  tempC += OFFSET_C;
}

void setup() {
  Serial.begin(115200);
  delay(1000);

  analogReadResolution(12);
  analogSetPinAttenuation(sensorPin, ADC_11db);
  analogSetPinAttenuation(pulsePin, ADC_11db);

  dht.begin();

  connectWiFi();

  client.setServer(mqtt_server, mqtt_port);
  client.setBufferSize(512);

  connectMQTT();

  Serial.println("Starting sensors...");
}

void loop() {
  if (WiFi.status() != WL_CONNECTED) {
    connectWiFi();
  }

  if (!client.connected()) {
    connectMQTT();
  }

  client.loop();

  readPulse();

  unsigned long now = millis();

  if (now - lastPublish >= 2000) {
    lastPublish = now;

    float thermistorTemp;
    float voltage;

    readThermistor(thermistorTemp, voltage);

    float humidity = dht.readHumidity();
    float dhtTemp = dht.readTemperature();

    Serial.println("----------------------");

    Serial.print("KY-013 Temperature: ");
    Serial.print(thermistorTemp, 1);
    Serial.println(" C");

    Serial.print("DHT11 Temperature: ");
    Serial.print(dhtTemp, 1);
    Serial.println(" C");

    Serial.print("Humidity: ");
    Serial.print(humidity, 1);
    Serial.println(" %");

    Serial.print("Heart Rate: ");
    Serial.print(bpm, 1);
    Serial.println(" BPM");

    char payload[250];

    if (isnan(humidity) || isnan(dhtTemp)) {
      snprintf(
        payload,
        sizeof(payload),
        "{\"data\":{\"temperature\":%.1f,\"voltage\":%.3f,\"heartRate\":%.1f}}",
        thermistorTemp,
        voltage,
        bpm
      );
    } else {
      snprintf(
        payload,
        sizeof(payload),
        "{\"data\":{\"temperature\":%.1f,\"voltage\":%.3f,\"heartRate\":%.1f,\"dhtTemperature\":%.1f,\"humidity\":%.1f}}",
        thermistorTemp,
        voltage,
        bpm,
        dhtTemp,
        humidity
      );
    }

    bool success = client.publish("@shadow/data/update", payload);

    Serial.print("Publish: ");
    Serial.println(success ? "Success" : "Failed");
  }
}
