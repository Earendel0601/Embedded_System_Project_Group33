/*
  MLP mock demo for ESP32 (no sensors needed)
  ------------------------------------------------------------------
  - Simulates a mascot-suit wearer (rest / walk / perform) with a simple thermal model
  - Computes the same 7 features as in training (ring buffers for 60 s trend and 30 s motion)
  - Runs mlp_predict() on the ESP32 every sample  -> predicted risk level 3 min ahead
  - Maps risk -> fan level -> PWM on the on-board LED (LED brightness = fan speed)
  - Fan level feeds back into the simulated temperature  => closed loop
  - Compare:  'a' = AI controls the fan   |   'n' = fan always off (no AI)

  Files in the same folder:  mlp_weights.h  mlp_infer.h
  Serial Monitor: 115200 baud, set line ending to "Newline", then type a letter and press Send.
  Commands:  s = sanity check of the model   a = run with AI   n = run without fan
  Everything here is MOCK data. Do not report these numbers as real results.
*/
#include "mlp_infer.h"

// ---------------- settings you can change ----------------
#define LED_PIN        2        // on-board LED on most ESP32 dev boards (used as the "fan")
const float T_OUT      = 29.5f; // outside temperature (deg C)
const float RH_OUT     = 65.0f; // outside humidity (%)
const int   STEP_S     = 5;     // simulated seconds per sample (same as the training data)
const int   STEP_MS    = 120;   // real delay per sample (so 5 s of "suit time" takes 0.12 s)
const int   PRINT_EVERY = 6;    // print one row every N samples (6 = every 30 simulated seconds)
const int   DUTY[4]    = {0, 100, 180, 255};   // fan PWM for risk 0..3 (8-bit)
const int   FAN_FEATURE_REF = 0; // fan_level fed to the model (fixed 'what-if' level, see notes)
const int   SMOOTH_N   = 5;     // average the last N predictions before acting (anti-flapping)
const int   MIN_DWELL  = 6;     // keep a fan level at least N samples (6 = 30 simulated seconds)
const char* LEVEL_NAME[4] = {"Normal", "Warning", "Danger", "Critical"};

struct Segment { const char* name; float met; float rms; int minutes; };
const Segment SCRIPT[] = {
  {"rest",    1.3f, 0.02f, 4},
  {"walk",    3.0f, 0.22f, 3},
  {"perform", 6.0f, 0.55f, 8},
  {"rest",    1.3f, 0.02f, 3},
  {"perform", 6.0f, 0.55f, 8},
  {"walk",    3.0f, 0.22f, 4},
  {"rest",    1.3f, 0.02f, 3},
};
const int N_SEG = sizeof(SCRIPT) / sizeof(SCRIPT[0]);

// ---------------- helpers ----------------
void setFanPwm(int duty) {
#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
  ledcWrite(LED_PIN, duty);
#else
  ledcWrite(0, duty);
#endif
}

// (constrain() exists in the Arduino core)
float noise(float amp) { return (random(-1000, 1001) / 1000.0f) * amp; }

// the team's rule (temperature + humidity), only used for display / comparison, NOT by the AI
int ruleLevel(float t, float h) {
  int l = (t >= 35) ? 3 : (t >= 33) ? 2 : (t >= 30) ? 1 : 0;
  if (h >= 70 && l < 3) l++;
  return l;
}

void sanityCheck() {
  const float tests[4][7] = {
    {26, 55, 24, 0.0f, 0.02f, 0, 2},      // cool, resting
    {31, 65, 27, 0.2f, 0.30f, 1, 15},     // warm, walking
    {36, 68, 30, 0.5f, 0.50f, 2, 25},     // hot, performing
    {34, 78, 30, 0.3f, 0.10f, 1, 30},     // humid
  };
  Serial.println("\n--- sanity check: 4 fixed inputs ---");
  Serial.println("temp_in hum_in temp_out dT1min motion fan minutes -> predicted risk (3 min ahead)");
  for (int i = 0; i < 4; i++) {
    int r = mlp_predict(tests[i]);
    Serial.printf("%6.1f %6.1f %8.1f %6.2f %6.2f %3.0f %7.0f -> %d (%s)\n",
                  tests[i][0], tests[i][1], tests[i][2], tests[i][3],
                  tests[i][4], tests[i][5], tests[i][6], r, LEVEL_NAME[r]);
  }
  unsigned long t0 = micros();
  for (int k = 0; k < 1000; k++) mlp_predict(tests[k % 4]);
  Serial.printf("avg inference over 1000 runs: %.1f us\n", (micros() - t0) / 1000.0);
}

// ---------------- one simulated session ----------------
void runScenario(bool aiOn) {
  Serial.printf("\n=== scenario: %s ===\n", aiOn ? "AI controls the fan" : "fan always OFF (no AI)");
  Serial.println(" t(min) activity  temp_in hum_in  dT1m  motion fan | AI(+3m)    rule(now)  duty");

  float ti = T_OUT + 1.0f, hi = RH_OUT;
  float tbuf[13], mbuf[6];
  int fan = 0, n = 0, dwell = 0, fanChanges = 0;
  int rbuf[SMOOTH_N];
  int ruleSteps[4] = {0, 0, 0, 0};
  float maxT = 0, sumUs = 0;
  setFanPwm(0);

  for (int s = 0; s < N_SEG; s++) {
    const Segment &g = SCRIPT[s];
    int steps = g.minutes * 60 / STEP_S;
    for (int k = 0; k < steps; k++, n++) {
      float met = g.met * (1.0f + noise(0.08f));

      // simulated suit physics (fan level cools the suit -> closed loop)
      float teq = T_OUT + (0.6f + 1.0f * met) * (1.0f - 0.17f * fan);
      ti += (teq - ti) * STEP_S / (240.0f / (1.0f + 0.35f * fan));
      float heq = 50.0f + 5.0f * met * (1.0f - 0.12f * fan) + 0.2f * (RH_OUT - 60.0f);
      heq = constrain(heq, 30.0f, 97.0f);
      hi += (heq - hi) * STEP_S / 180.0f;

      // "sensor readings" with noise
      float tMeas = ti + noise(0.25f);
      float hMeas = hi + noise(1.5f);
      float rms = g.rms * (1.0f + noise(0.25f)); if (rms < 0) rms = 0;

      // features (same definitions as the training data)
      tbuf[n % 13] = tMeas;
      float dT = (n >= 12) ? tMeas - tbuf[(n - 12) % 13] : 0.0f;       // change over 60 s
      mbuf[n % 6] = rms;
      int cnt = (n + 1 < 6) ? n + 1 : 6;
      float msum = 0; for (int i = 0; i < cnt; i++) msum += mbuf[i];
      float minutes = n * STEP_S / 60.0f;

      float x[7] = {tMeas, hMeas, T_OUT + noise(0.2f), dT, msum / cnt, (float)FAN_FEATURE_REF, minutes};

      int risk = 0;
      unsigned long t0 = micros();
      if (aiOn) risk = mlp_predict(x);
      sumUs += micros() - t0;

      // fan decision: smooth the predictions, move one level at a time, hold each level for a while
      if (aiOn) {
        rbuf[n % SMOOTH_N] = risk;
        int c = (n + 1 < SMOOTH_N) ? n + 1 : SMOOTH_N;
        float avg = 0; for (int i = 0; i < c; i++) avg += rbuf[i];
        int target = (int)(avg / c + 0.5f);
        dwell++;
        if (target != fan && dwell >= MIN_DWELL) {
          fan += (target > fan) ? 1 : -1;
          dwell = 0; fanChanges++;
          Serial.printf("   >> fan %s to %d at %.1f min\n", "set", fan, minutes);
        }
      }
      setFanPwm(DUTY[fan]);

      int rl = ruleLevel(tMeas, hMeas);
      ruleSteps[rl]++;
      if (tMeas > maxT) maxT = tMeas;

      if (n % PRINT_EVERY == 0) {
        Serial.printf("%6.1f %-8s %7.1f %6.1f %5.2f %6.2f %3d | %-9s %-9s %4d%s\n",
                      minutes, g.name, tMeas, hMeas, dT, msum / cnt, fan,
                      aiOn ? LEVEL_NAME[risk] : "-", LEVEL_NAME[rl], DUTY[fan],
                      (aiOn && n < 12) ? "  (warm-up)" : "");
      }
      delay(STEP_MS);
    }
  }
  setFanPwm(0);

  Serial.println("--- summary ---");
  Serial.printf("max temp_in            : %.1f C\n", maxT);
  for (int l = 0; l < 4; l++)
    Serial.printf("time at rule level %-8s: %.1f min\n", LEVEL_NAME[l], ruleSteps[l] * STEP_S / 60.0f);
  if (aiOn) Serial.printf("fan changes: %d   avg inference: %.1f us\n", fanChanges, sumUs / n);
  Serial.println("(compare 'Danger'+'Critical' minutes between the two scenarios)");
}

void printMenu() {
  Serial.println("\nCommands:  s = sanity check   a = run with AI   n = run without fan");
}

void setup() {
  Serial.begin(115200);
  delay(1500);
#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
  ledcAttach(LED_PIN, 5000, 8);
#else
  ledcSetup(0, 5000, 8);
  ledcAttachPin(LED_PIN, 0);
#endif
  randomSeed(12345);        // same noise every run -> repeatable comparison
  Serial.printf("\nMLP mock demo: %d inputs -> %d -> %d -> %d outputs\n", N_IN, H1, H2, N_OUT);
  sanityCheck();
  printMenu();
}

void loop() {
  if (Serial.available()) {
    char c = Serial.read();
    if (c == 's') { sanityCheck(); printMenu(); }
    else if (c == 'a') { randomSeed(12345); runScenario(true);  printMenu(); }
    else if (c == 'n') { randomSeed(12345); runScenario(false); printMenu(); }
  }
}
