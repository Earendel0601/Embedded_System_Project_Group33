#pragma once
#include "mlp_weights.h"

// raw[] = N_IN features in the SAME order/units as training (see mlp_weights.h)
// returns class 0 (normal), 1 (caution), 2 (danger)
static inline int mlp_predict(const float *raw) {
  float x[N_IN], h1[H1], h2[H2];

  for (int i = 0; i < N_IN; i++) x[i] = (raw[i] - MEAN[i]) / STD[i];

  for (int j = 0; j < H1; j++) {
    float s = BIAS1[j];
    for (int i = 0; i < N_IN; i++) s += x[i] * W1[i * H1 + j];
    h1[j] = s > 0 ? s : 0;                       // ReLU
  }
  for (int j = 0; j < H2; j++) {
    float s = B2[j];
    for (int i = 0; i < H1; i++) s += h1[i] * W2[i * H2 + j];
    h2[j] = s > 0 ? s : 0;
  }
  int best = 0; float bestv = -1e30f;
  for (int j = 0; j < N_OUT; j++) {
    float s = B3[j];
    for (int i = 0; i < H2; i++) s += h2[i] * W3[i * N_OUT + j];
    if (s > bestv) { bestv = s; best = j; }       // argmax of logits
  }
  return best;
}
