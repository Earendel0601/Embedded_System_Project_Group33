#include "Power.h"
#include <algorithm>
#include <esp_adc/adc_cali.h>
#include <esp_adc/adc_cali_scheme.h>
#include <esp_adc/adc_oneshot.h>

namespace {
constexpr float currentDivider = Config::acsBottomOhms /
    (Config::acsTopOhms + Config::acsBottomOhms);
constexpr float mvPerAmp = Config::acsSensitivityAt5V * (Config::acsSupplyV / 5.0f) *
    currentDivider;
constexpr float voltageScale = (Config::batteryTopOhms + Config::batteryBottomOhms) /
    Config::batteryBottomOhms;
constexpr uint16_t zeroSamples = 128;
constexpr uint16_t zeroTrimSamples = 16;
constexpr uint32_t zeroSettleMs = 300;
constexpr uint32_t zeroSampleIntervalMs = 2;
constexpr uint8_t startupZeroAttempts = 3;
constexpr float maxZeroDeviationMv = 150.0f;
constexpr float maxZeroSpreadMv = 40.0f;
float zeroMv = NAN;
Preferences* settings = nullptr;
adc_oneshot_unit_handle_t adc = nullptr;
struct AdcInput {
  adc_channel_t channel;
  adc_cali_handle_t calibration = nullptr;
};
AdcInput currentInput{}, voltageInput{};
bool currentReady = false;
bool voltageReady = false;
bool discardCurrentReading = true;
bool startupZero = false;
uint32_t lastSampleUs = 0;
uint32_t windowStartMs = 0;
int32_t currentSum = 0;
uint16_t currentCount = 0;
bool currentInvalid = false;
int32_t reportCurrentSum = 0;
uint16_t reportCurrentCount = 0;
bool reportCurrentInvalid = false;
bool calibratingZero = false;
bool zeroAccepted = false;
uint32_t zeroSampleAtUs = 0;
uint16_t zeroSamplesMv[zeroSamples];
uint16_t zeroCount = 0;

bool validCurrentMv(float mv) {
  return mv >= 150.0f && mv <= 2450.0f;
}

bool validZeroMv(float mv) {
  return validCurrentMv(mv) && fabsf(mv - Config::defaultZeroMv) <= maxZeroDeviationMv;
}

bool configureInput(AdcInput& input, int pin, adc_atten_t attenuation) {
  adc_unit_t unit;
  if (adc_oneshot_io_to_channel(pin, &unit, &input.channel) != ESP_OK || unit != ADC_UNIT_1) {
    return false;
  }
  adc_oneshot_chan_cfg_t channelConfig{};
  channelConfig.atten = attenuation;
  channelConfig.bitwidth = ADC_BITWIDTH_12;
  if (adc_oneshot_config_channel(adc, input.channel, &channelConfig) != ESP_OK) return false;

  adc_cali_line_fitting_config_t calibrationConfig{};
  calibrationConfig.unit_id = unit;
  calibrationConfig.atten = attenuation;
  calibrationConfig.bitwidth = ADC_BITWIDTH_12;
  calibrationConfig.default_vref = 1100;
  return adc_cali_create_scheme_line_fitting(&calibrationConfig, &input.calibration) == ESP_OK;
}

int readMv(const AdcInput& input) {
  int mv = 0;
  if (adc_oneshot_get_calibrated_result(adc, input.calibration, input.channel, &mv) != ESP_OK) {
    return -1;
  }
  return mv;
}

int readCurrentMv() {
  if (!currentReady) return -1;
  if (discardCurrentReading) {
    readMv(currentInput);
    discardCurrentReading = false;
  }
  return readMv(currentInput);
}

float readSupplyVoltage(float& adcMv) {
  adcMv = NAN;
  if (!voltageReady) return NAN;
  constexpr int samples = 16;
  int32_t totalMv = 0;
  // GPIO34 and GPIO35 share ADC1. Discard the first reading after switching inputs.
  readMv(voltageInput);
  discardCurrentReading = true;
  for (int i = 0; i < samples; ++i) {
    const int mv = readMv(voltageInput);
    if (mv < 0) return NAN;
    totalMv += mv;
  }
  adcMv = static_cast<float>(totalMv) / samples;
  return adcMv * voltageScale / 1000.0f;
}

float currentFromMv(float pinMv, bool invalidSample) {
  return !invalidSample && validCurrentMv(pinMv) && isfinite(zeroMv)
      ? (pinMv - zeroMv) / mvPerAmp : NAN;
}

void recordZeroSample(int32_t mv) {
  if (!validCurrentMv(mv)) {
    calibratingZero = false;
    if (mv < 0) Serial.println("ACS zero failed: GPIO34 ADC read error.");
    else Serial.printf("ACS zero failed: GPIO34=%ld mV, expected ADC range 150-2450 mV.\n",
                       static_cast<long>(mv));
    return;
  }
  zeroSamplesMv[zeroCount++] = static_cast<uint16_t>(mv);
  if (zeroCount < zeroSamples) return;
  calibratingZero = false;

  std::sort(zeroSamplesMv, zeroSamplesMv + zeroSamples);
  int32_t totalMv = 0;
  for (uint16_t i = zeroTrimSamples; i < zeroSamples - zeroTrimSamples; ++i) {
    totalMv += zeroSamplesMv[i];
  }
  const float measuredZero = static_cast<float>(totalMv) / (zeroSamples - 2 * zeroTrimSamples);
  const int spanMv = zeroSamplesMv[zeroSamples - 1 - zeroTrimSamples] - zeroSamplesMv[zeroTrimSamples];
  if (!validZeroMv(measuredZero) || spanMv > maxZeroSpreadMv ||
      (startupZero && isfinite(zeroMv) && fabsf(measuredZero - zeroMv) > maxZeroSpreadMv)) {
    Serial.printf("ACS zero failed: GPIO34=%.1f mV (trimmed span %d mV); verify true 0 A.\n",
                  measuredZero, spanMv);
    return;
  }
  const bool needsSave = !isfinite(zeroMv) || fabsf(measuredZero - zeroMv) >= 1.0f;
  zeroMv = measuredZero;
  zeroAccepted = true;
  const bool saved = !needsSave || settings->putFloat("acs_zero_v2", zeroMv) == sizeof(float);
  currentSum = reportCurrentSum = 0;
  currentCount = reportCurrentCount = 0;
  currentInvalid = reportCurrentInvalid = false;
  windowStartMs = millis();
  Serial.printf("ACS zero: %.1f mV (trimmed span %d mV, %s)\n", zeroMv, spanMv,
                saved ? "saved reference available" : "RAM only");
}
}

void Power::begin(Preferences& config) {
  settings = &config;
  const float savedZero = config.getFloat("acs_zero_v2", NAN);
  zeroMv = validZeroMv(savedZero) ? savedZero : NAN;
  adc_oneshot_unit_init_cfg_t unitConfig{};
  unitConfig.unit_id = ADC_UNIT_1;
  if (adc_oneshot_new_unit(&unitConfig, &adc) == ESP_OK) {
    currentReady = configureInput(currentInput, Config::currentPin, ADC_ATTEN_DB_12);
    voltageReady = configureInput(voltageInput, Config::voltagePin, ADC_ATTEN_DB_6);
  }
  if (!currentReady) Serial.println("Power ADC setup failed for GPIO34.");
  if (!voltageReady) Serial.println("Power ADC setup failed for GPIO35.");
  // FAULT is held active by the sketch during startup, keeping the Peltier off.
  for (uint8_t attempt = 0; attempt < startupZeroAttempts && startZero(); ++attempt) {
    startupZero = true;
    delay(zeroSettleMs);
    while (calibratingZero) {
      recordZeroSample(readCurrentMv());
      if (calibratingZero) delay(zeroSampleIntervalMs);
    }
    if (zeroAccepted) break;
  }
  if (!zeroAccepted && isfinite(zeroMv)) Serial.printf("ACS zero: using saved %.1f mV\n", zeroMv);
  startupZero = false;
  windowStartMs = millis();
}

void Power::poll(Readings& data) {
  const uint32_t nowUs = micros();
  if (nowUs - lastSampleUs < Config::currentSampleUs) return;
  lastSampleUs = nowUs;

  const int32_t currentSample = readCurrentMv();
  const uint32_t zeroDelayUs = (zeroCount == 0 ? zeroSettleMs : zeroSampleIntervalMs) * 1000;
  if (calibratingZero && nowUs - zeroSampleAtUs >= zeroDelayUs) {
    zeroSampleAtUs = micros();
    recordZeroSample(currentSample);
  }
  if (currentSample >= 0) {
    currentSum += currentSample;
    ++currentCount;
    reportCurrentSum += currentSample;
    ++reportCurrentCount;
  }
  if (!validCurrentMv(currentSample)) currentInvalid = reportCurrentInvalid = true;

  const uint32_t now = millis();
  if (now - windowStartMs < Config::powerWindowMs) return;
  data.currentPinMv = currentCount ? static_cast<float>(currentSum) / currentCount : NAN;
  data.currentA = currentFromMv(data.currentPinMv, currentInvalid);
  data.batteryV = readSupplyVoltage(data.voltagePinMv);

  windowStartMs = now;
  currentSum = 0;
  currentCount = 0;
  currentInvalid = false;
}

void Power::sampleReport(Readings& report) {
  report.currentPinMv = reportCurrentCount
      ? static_cast<float>(reportCurrentSum) / reportCurrentCount : NAN;
  report.currentA = currentFromMv(report.currentPinMv, reportCurrentInvalid);
  reportCurrentSum = 0;
  reportCurrentCount = 0;
  reportCurrentInvalid = false;
  report.batteryV = readSupplyVoltage(report.voltagePinMv);
}

bool Power::startZero() {
  if (!currentReady || calibratingZero) return false;
  zeroCount = 0;
  zeroAccepted = false;
  discardCurrentReading = true;
  zeroSampleAtUs = micros();
  calibratingZero = true;
  return true;
}

float Power::zeroOffsetMv() {
  return zeroMv;
}
