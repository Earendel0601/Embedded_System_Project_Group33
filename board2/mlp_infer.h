
#pragma once
#include "mlp_weights.h"

// 0 = Normal
// 1 = Warning
// 2 = Danger
// 3 = Critical

static inline int mlp_predict(const float *raw) {
    float x[N_IN];
    float h1[H1];
    float h2[H2];

    // StandardScaler
    for (int i = 0; i < N_IN; i++) {
        x[i] = (raw[i] - MEAN[i]) / STD[i];
    }

    // Hidden Layer 1 + ReLU
    for (int j = 0; j < H1; j++) {
        float s = BIAS1[j];

        for (int i = 0; i < N_IN; i++) {
            s += x[i] * W1[i * H1 + j];
        }

        h1[j] = (s > 0.0f) ? s : 0.0f;
    }

    // Hidden Layer 2 + ReLU
    for (int j = 0; j < H2; j++) {
        float s = B2[j];

        for (int i = 0; i < H1; i++) {
            s += h1[i] * W2[i * H2 + j];
        }

        h2[j] = (s > 0.0f) ? s : 0.0f;
    }

    // Output Layer + Argmax
    int best = 0;
    float bestv = -1e30f;

    for (int j = 0; j < N_OUT; j++) {
        float s = B3[j];

        for (int i = 0; i < H2; i++) {
            s += h2[i] * W3[i * N_OUT + j];
        }

        if (s > bestv) {
            bestv = s;
            best = j;
        }
    }

    return best;
}
