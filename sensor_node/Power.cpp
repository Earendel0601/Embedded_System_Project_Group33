#include "Power.h"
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
constexpr uint8_t voltageSamples = 16;
constexpr uint16_t zeroSamples = 128;
constexpr float maxZeroSpreadMv = 40.0f;
float zeroMv = Config::defaultZeroMv;
float voltageCorrection = 1.0f;
Preferences* settings = nullptr;
adc_oneshot_unit_handle_t adc = nullptr;
struct AdcInput {
  adc_channel_t channel;
  adc_cali_handle_t calibration = nullptr;
};
AdcInput currentInput{}, voltageInput{};
bool adcReady = false;
bool discardCurrentReading = true;
uint32_t lastSampleUs = 0;
uint32_t windowStartMs = 0;
uint32_t currentSum = 0;
uint16_t currentCount = 0;
bool calibratingZero = false;
uint32_t zeroSum = 0;
uint16_t zeroCount = 0;
uint32_t zeroMinMv = 0;
uint32_t zeroMaxMv = 0;

bool validCurrentMv(float mv) {
  return mv >= 150.0f && mv <= 2450.0f;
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
  // GPIO34 and GPIO35 share ADC1 but use different attenuations.
  adc_cali_line_fitting_config_t calibrationConfig{};
  calibrationConfig.unit_id = unit;
  calibrationConfig.atten = attenuation;
  calibrationConfig.bitwidth = ADC_BITWIDTH_12;
  calibrationConfig.default_vref = 1100;
  return adc_cali_create_scheme_line_fitting(&calibrationConfig, &input.calibration) == ESP_OK;
}

uint32_t readMv(const AdcInput& input) {
  int mv = 0;
  if (adc_oneshot_get_calibrated_result(adc, input.calibration, input.channel, &mv) != ESP_OK) {
    return 0;
  }
  return mv > 0 ? static_cast<uint32_t>(mv) : 0;
}

float readVoltageMv() {
  // Let the ADC settle after switching from the current channel.
  readMv(voltageInput);
  uint32_t sum = 0;
  for (uint8_t i = 0; i < voltageSamples; ++i) {
    const uint32_t mv = readMv(voltageInput);
    if (mv == 0) {
      discardCurrentReading = true;
      return NAN;
    }
    sum += mv;
  }
  discardCurrentReading = true;
  return static_cast<float>(sum) / voltageSamples;
}

float uncorrectedVoltage(float pinMv) {
  return (pinMv >= 150.0f && pinMv <= 1750.0f)
      ? pinMv * voltageScale * 0.001f * Config::voltageGain + Config::voltageOffsetV
      : NAN;
}

void recordZeroSample(uint32_t mv) {
  if (!validCurrentMv(mv)) {
    calibratingZero = false;
    Serial.println("ACS zero failed: GPIO34 outside ADC range.");
    return;
  }
  if (zeroCount == 0) zeroMinMv = zeroMaxMv = mv;
  if (mv < zeroMinMv) zeroMinMv = mv;
  if (mv > zeroMaxMv) zeroMaxMv = mv;
  zeroSum += mv;
  if (++zeroCount < zeroSamples) return;
  calibratingZero = false;
  if (zeroMaxMv - zeroMinMv > maxZeroSpreadMv) {
    Serial.println("ACS zero failed: verify a stable 0 A and retry.");
    return;
  }
  zeroMv = static_cast<float>(zeroSum) / zeroSamples;
  const bool saved = settings->putFloat("acs_zero_v2", zeroMv) == sizeof(float);
  Serial.printf("ACS zero: %.1f mV%s\n", zeroMv, saved ? " (saved)" : " (RAM only)");
}
}

void Power::begin(Preferences& config) {
  settings = &config;
  zeroMv = config.getFloat("acs_zero_v2", NAN);
  if (!validCurrentMv(zeroMv)) {
    zeroMv = config.getFloat("zero_mv", NAN);
    if (!validCurrentMv(zeroMv)) zeroMv = Config::defaultZeroMv;
  }
  voltageCorrection = config.getFloat("volt_gain_v2", 1.0f);
  if (!(voltageCorrection >= 0.90f && voltageCorrection <= 1.10f)) voltageCorrection = 1.0f;
  adc_oneshot_unit_init_cfg_t unitConfig{};
  unitConfig.unit_id = ADC_UNIT_1;
  adcReady = Config::currentPin != Config::voltagePin &&
      adc_oneshot_new_unit(&unitConfig, &adc) == ESP_OK &&
      configureInput(currentInput, Config::currentPin, ADC_ATTEN_DB_12) &&
      configureInput(voltageInput, Config::voltagePin, ADC_ATTEN_DB_6);
  if (!adcReady) Serial.println("Power ADC setup failed; check the ADC1 pin configuration.");
  windowStartMs = millis();
}

void Power::poll(Readings& data) {
  if (!adcReady) return;
  const uint32_t nowUs = micros();
  const uint32_t elapsedUs = nowUs - lastSampleUs;
  if (elapsedUs < Config::currentSampleUs) return;
  lastSampleUs = elapsedUs < 2 * Config::currentSampleUs
      ? lastSampleUs + Config::currentSampleUs : nowUs;

  if (discardCurrentReading) {
    readMv(currentInput);
    discardCurrentReading = false;
  }
  const uint32_t currentSample = readMv(currentInput);
  if (calibratingZero) recordZeroSample(currentSample);
  currentSum += currentSample;
  ++currentCount;

  const uint32_t now = millis();
  if (now - windowStartMs < Config::powerWindowMs) return;
  data.currentPinMv = static_cast<float>(currentSum) / currentCount;
  data.voltagePinMv = readVoltageMv();
  data.currentA = validCurrentMv(data.currentPinMv) && isfinite(zeroMv)
      ? (data.currentPinMv - zeroMv) / mvPerAmp * Config::currentDirection * Config::currentGain
      : NAN;
  data.batteryV = uncorrectedVoltage(data.voltagePinMv) * voltageCorrection;

  windowStartMs = now;
  currentSum = 0;
  currentCount = 0;
}

bool Power::startZero() {
  if (!adcReady || calibratingZero) return false;
  zeroCount = 0;
  zeroSum = 0;
  discardCurrentReading = true;
  calibratingZero = true;
  return true;
}

bool Power::calibrateVoltage(float referenceV, const Readings& data) {
  const float baseV = uncorrectedVoltage(data.voltagePinMv);
  const float correction = referenceV / baseV;
  if (!(correction >= 0.90f && correction <= 1.10f)) return false;
  if (settings->putFloat("volt_gain_v2", correction) != sizeof(float)) return false;
  voltageCorrection = correction;
  return true;
}

float Power::zeroOffsetMv() {
  return zeroMv;
}
