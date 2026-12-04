
/*
  MLP MOCK DEMO FOR ESP32 - DATASET V7
  ---------------------------------------------
  - Simulates temperature and humidity
  - Simulates human activity
  - Uses MLP to predict 4 risk levels
  - Uses onboard LED PWM to simulate fan speed
  - Fan level affects simulated temperature
  - No real fan or sensors are required

  Required files:
    1. mlp_mock_demo.ino
    2. mlp_infer.h
    3. mlp_weights.h

  Commands:
    s = sanity check
    a = run with AI
    n = run without fan

  Everything is MOCK data.
*/

#include "mlp_infer.h"

// ---------------- SETTINGS ----------------

#define LED_PIN 2

const float T_OUT = 29.5f;
const float RH_OUT = 65.0f;

const int STEP_S = 5;
const int STEP_MS = 120;
const int PRINT_EVERY = 6;

// LED brightness represents fan speed
const int DUTY[4] = {0, 100, 180, 255};

const char* LEVEL_NAME[4] = {
  "Normal",
  "Warning",
  "Danger",
  "Critical"
};

// Consecutive prediction requirements
const int WARNING_TO_UP = 3;
const int DANGER_TO_UP = 2;
const int CRITICAL_TO_UP = 1;
const int NORMAL_TO_DOWN = 6;

// MLP requires 60 seconds of temperature history
const int WARMUP_STEPS = 12;


// ---------------- ACTIVITY SCRIPT ----------------

struct Segment {
  const char* name;
  float met;
  float rms;
  int minutes;
};

// Total simulation = 20 minutes
// Dataset v7 session duration is approximately 20.75 minutes

const Segment SCRIPT[] = {
  {"rest",    1.3f, 0.02f, 3},
  {"walk",    3.0f, 0.22f, 2},
  {"perform", 6.0f, 0.55f, 5},
  {"rest",    1.3f, 0.02f, 2},
  {"perform", 6.0f, 0.55f, 5},
  {"walk",    3.0f, 0.22f, 2},
  {"rest",    1.3f, 0.02f, 1}
};

const int N_SEG =
  sizeof(SCRIPT) / sizeof(SCRIPT[0]);


// ---------------- HELPERS ----------------

void setFanPwm(int duty) {

#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3

  ledcWrite(LED_PIN, duty);

#else

  ledcWrite(0, duty);

#endif

}


float noise(float amp) {

  return (random(-1000, 1001) / 1000.0f) * amp;

}


// Rule-based comparison only
// Does NOT control AI predictions

int ruleLevel(float t, float h) {

  int l = (t >= 35) ? 3 :
          (t >= 33) ? 2 :
          (t >= 30) ? 1 : 0;

  if (h >= 70 && l < 3) {
    l++;
  }

  return l;

}


// ---------------- SANITY CHECK ----------------

void sanityCheck() {

  const float tests[4][7] = {

    {26, 55, 24, 0.0f, 0.02f, 0, 2},

    {31, 65, 27, 0.2f, 0.30f, 1, 15},

    {36, 68, 30, 0.5f, 0.50f, 2, 18},

    {34, 78, 30, 0.3f, 0.10f, 1, 20}

  };


  Serial.println("\n--- MLP SANITY CHECK ---");

  Serial.println(
    "temp hum temp_out dT motion fan minutes -> prediction"
  );


  for (int i = 0; i < 4; i++) {

    int r = mlp_predict(tests[i]);

    Serial.printf(

      "%.1f %.1f %.1f %.2f %.2f %.0f %.0f -> %d (%s)\n",

      tests[i][0],
      tests[i][1],
      tests[i][2],
      tests[i][3],
      tests[i][4],
      tests[i][5],
      tests[i][6],

      r,
      LEVEL_NAME[r]

    );

  }


  // Measure inference time

  unsigned long t0 = micros();

  for (int k = 0; k < 1000; k++) {

    mlp_predict(tests[k % 4]);

  }

  float avgUs =
    (micros() - t0) / 1000.0f;


  Serial.printf(
    "Average inference: %.1f us\n",
    avgUs
  );

}


// ---------------- FAN CONTROL ----------------

void updateFan(

  int risk,

  int &fan,

  int &warningCount,

  int &normalCount,

  int &fanChanges

) {

  // Warning, Danger or Critical

  if (risk >= 1) {

    normalCount = 0;

    warningCount++;

    int requiredCount = 0;


    if (risk == 1) {

      requiredCount = WARNING_TO_UP;

    }

    else if (risk == 2) {

      requiredCount = DANGER_TO_UP;

    }

    else {

      requiredCount = CRITICAL_TO_UP;

    }


    // Increase fan level

    if (
      warningCount >= requiredCount &&
      fan < 3
    ) {

      fan++;

      warningCount = 0;

      fanChanges++;


      Serial.printf(

        "   >> AI risk: %s | Fan increased to level %d\n",

        LEVEL_NAME[risk],

        fan

      );

    }

  }


  // Normal prediction

  else {

    warningCount = 0;

    normalCount++;


    // Decrease fan gradually

    if (
      normalCount >= NORMAL_TO_DOWN &&
      fan > 0
    ) {

      fan--;

      normalCount = 0;

      fanChanges++;


      Serial.printf(

        "   >> AI risk: Normal | Fan decreased to level %d\n",

        fan

      );

    }

  }

}


// ---------------- SIMULATION ----------------

void runScenario(bool aiOn) {

  Serial.printf(

    "\n=== Scenario: %s ===\n",

    aiOn ? "AI controls the fan" : "Fan always OFF"

  );


  Serial.println(

    "time activity temp hum dT motion fan | AI(+3m) rule(now) duty"

  );


  float ti = T_OUT + 1.0f;

  float hi = RH_OUT;


  // Temperature history buffer

  float tbuf[13] = {0};


  // Motion history buffer

  float mbuf[6] = {0};


  int fan = 0;

  int n = 0;

  int fanChanges = 0;

  int warningCount = 0;

  int normalCount = 0;


  // Prediction distributions

  int aiSteps[4] = {0, 0, 0, 0};

  int ruleSteps[4] = {0, 0, 0, 0};


  int aiSamples = 0;

  float maxT = 0;

  float sumUs = 0;


  setFanPwm(0);


  // ---------------- ACTIVITY LOOP ----------------

  for (int s = 0; s < N_SEG; s++) {

    const Segment &g = SCRIPT[s];

    int steps = g.minutes * 60 / STEP_S;


    for (int k = 0; k < steps; k++, n++) {

      // Simulated activity

      float met =
        g.met * (1.0f + noise(0.08f));


      // ------------------------------------
      // SIMULATED TEMPERATURE MODEL
      // ------------------------------------

      float teq =

        T_OUT +

        (0.6f + 1.0f * met) *

        (1.0f - 0.17f * fan);


      float tau =

        240.0f /

        (1.0f + 0.35f * fan);


      ti +=

        (teq - ti) *

        STEP_S / tau;


      // ------------------------------------
      // SIMULATED HUMIDITY
      // ------------------------------------

      float heq =

        50.0f +

        5.0f * met *

        (1.0f - 0.12f * fan) +

        0.2f * (RH_OUT - 60.0f);


      heq = constrain(heq, 30.0f, 97.0f);


      hi +=

        (heq - hi) *

        STEP_S / 180.0f;


      // ------------------------------------
      // SIMULATED SENSOR READINGS
      // ------------------------------------

      float tMeas =
        ti + noise(0.25f);


      float hMeas =
        hi + noise(1.5f);


      float rms =

        g.rms *

        (1.0f + noise(0.25f));


      if (rms < 0) {
        rms = 0;
      }


      // ------------------------------------
      // TEMPERATURE CHANGE OVER 60 SECONDS
      // ------------------------------------

      tbuf[n % 13] = tMeas;


      float dT = 0.0f;


      if (n >= 12) {

        dT =

          tMeas -

          tbuf[(n - 12) % 13];

      }


      // ------------------------------------
      // MOTION AVERAGE OVER 30 SECONDS
      // ------------------------------------

      mbuf[n % 6] = rms;


      int cnt =

        (n + 1 < 6)

        ? n + 1

        : 6;


      float msum = 0;


      for (int i = 0; i < cnt; i++) {

        msum += mbuf[i];

      }


      float motionAvg = msum / cnt;


      // ------------------------------------
      // TIME FEATURE
      // ------------------------------------

      float minutes =

        n * STEP_S / 60.0f;


      // ------------------------------------
      // MLP INPUT FEATURES
      // ------------------------------------

      /*
        Feature order:

        1. temp_in
        2. hum_in
        3. temp_out
        4. d_temp_1min
        5. motion_rms_avg_30s
        6. fan_level
        7. minutes_since_start

        Must match mlp_weights.h
      */


      float x[7] = {

        tMeas,

        hMeas,

        T_OUT + noise(0.2f),

        dT,

        motionAvg,

        (float)fan,

        minutes

      };


      // ------------------------------------
      // MLP PREDICTION
      // ------------------------------------

      int risk = 0;

      bool ready = (n >= WARMUP_STEPS);


      if (aiOn && ready) {

        unsigned long t0 = micros();


        risk = mlp_predict(x);


        sumUs += micros() - t0;

        aiSteps[risk]++;

        aiSamples++;


        // ------------------------------------
        // AI FAN CONTROL
        // ------------------------------------

        updateFan(

          risk,

          fan,

          warningCount,

          normalCount,

          fanChanges

        );

      }


      // ------------------------------------
      // LED PWM
      // ------------------------------------

      setFanPwm(DUTY[fan]);


      // ------------------------------------
      // RULE-BASED COMPARISON
      // ------------------------------------

      int rl = ruleLevel(tMeas, hMeas);

      ruleSteps[rl]++;


      if (tMeas > maxT) {

        maxT = tMeas;

      }


      // ------------------------------------
      // SERIAL OUTPUT
      // ------------------------------------

      if (n % PRINT_EVERY == 0) {

        const char* aiName =

          (!aiOn) ? "-" :

          (!ready) ? "Warmup" :

          LEVEL_NAME[risk];


        Serial.printf(

          "%6.1f %-8s %7.1f %6.1f %5.2f %6.2f %3d | %-9s %-9s %4d\n",

          minutes,

          g.name,

          tMeas,

          hMeas,

          dT,

          motionAvg,

          fan,

          aiName,

          LEVEL_NAME[rl],

          DUTY[fan]

        );

      }


      delay(STEP_MS);

    }

  }


  // ------------------------------------
  // TURN OFF LED
  // ------------------------------------

  setFanPwm(0);


  // ------------------------------------
  // SUMMARY
  // ------------------------------------

  Serial.println("\n========== SUMMARY ==========");


  Serial.printf(

    "Maximum temperature: %.1f C\n",

    maxT

  );


  Serial.println("\n--- Rule-based distribution ---");


  for (int l = 0; l < 4; l++) {

    Serial.printf(

      "%-9s : %.1f min\n",

      LEVEL_NAME[l],

      ruleSteps[l] * STEP_S / 60.0f

    );

  }


  if (aiOn) {

    Serial.println("\n--- MLP prediction distribution ---");


    for (int l = 0; l < 4; l++) {

      float percentage = 0.0f;


      if (aiSamples > 0) {

        percentage =

          (float)aiSteps[l] /

          aiSamples * 100.0f;

      }


      Serial.printf(

        "%-9s : %d samples (%.1f%%)\n",

        LEVEL_NAME[l],

        aiSteps[l],

        percentage

      );

    }


    Serial.printf(

      "\nAI samples: %d\n",

      aiSamples

    );


    Serial.printf(

      "Fan changes: %d\n",

      fanChanges

    );


    if (aiSamples > 0) {

      Serial.printf(

        "Average inference: %.1f us\n",

        sumUs / aiSamples

      );

    }

  }


  Serial.println("=============================");

}


// ---------------- MENU ----------------

void printMenu() {

  Serial.println("\nCommands:");

  Serial.println("s = sanity check");

  Serial.println("a = run with AI");

  Serial.println("n = run without fan");

}


// ---------------- SETUP ----------------

void setup() {

  Serial.begin(115200);

  delay(1500);


  // ESP32 LED PWM

#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3

  ledcAttach(LED_PIN, 5000, 8);

#else

  ledcSetup(0, 5000, 8);

  ledcAttachPin(LED_PIN, 0);

#endif


  randomSeed(12345);


  Serial.printf(

    "\nMLP demo: %d inputs -> %d -> %d -> %d outputs\n",

    N_IN,

    H1,

    H2,

    N_OUT

  );


  sanityCheck();

  printMenu();

}


// ---------------- LOOP ----------------

void loop() {

  if (Serial.available()) {

    char c = Serial.read();


    if (c == 's') {

      sanityCheck();

      printMenu();

    }


    else if (c == 'a') {

      randomSeed(12345);

      runScenario(true);

      printMenu();

    }


    else if (c == 'n') {

      randomSeed(12345);

      runScenario(false);

      printMenu();

    }

  }

}
