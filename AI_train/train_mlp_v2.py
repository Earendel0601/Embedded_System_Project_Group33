
"""
Train MLP v2: 7 -> H1 -> H2 -> 4
Balanced 4-class classification for MASCOT HEAT.
Outputs:
- mlp_weights.h
- check_rows.csv
- mlp_v2_report.txt
"""

import sys
import numpy as np
import pandas as pd

from sklearn.neural_network import MLPClassifier
from sklearn.preprocessing import StandardScaler
from sklearn.metrics import (
    classification_report,
    confusion_matrix,
    accuracy_score,
    f1_score
)

FEATURES = [
    "temp_in",
    "hum_in",
    "temp_out",
    "d_temp_1min",
    "motion_rms_avg_30s",
    "fan_level",
    "minutes_since_start"
]

CLASS_NAMES = ["Normal", "Warning", "Danger", "Critical"]
N_CLASSES = 4

CSV = sys.argv[1] if len(sys.argv) > 1 else "mascot_heat_synth_v6_balanced_12000.csv"
TARGET = sys.argv[2] if len(sys.argv) > 2 else "label_risk_plus3min"

# --------------------------------------------------
# 1. Load data
# --------------------------------------------------

df = pd.read_csv(CSV)

df = df[
    (df["sensor_fault"] == 0)
].dropna(subset=FEATURES + [TARGET])

df[TARGET] = df[TARGET].astype(int)

# Check labels
if not set(df[TARGET].unique()).issubset(set(range(N_CLASSES))):
    raise ValueError("Target must contain labels 0, 1, 2, 3 only.")

tr = df[df["split"] == "train"].copy()
va = df[df["split"] == "val"].copy()
te = df[df["split"] == "test"].copy()

if min(len(tr), len(va), len(te)) == 0:
    raise ValueError("Train, validation, or test split is empty.")

print("\nDataset sizes")
print("Train:", len(tr))
print("Validation:", len(va))
print("Test:", len(te))

print("\nClass distribution by split")
for name, part in [("Train", tr), ("Val", va), ("Test", te)]:
    print(f"\n{name}")
    print(part[TARGET].value_counts().sort_index())

print("\nClass distribution by environment")
print(pd.crosstab(df["condition"], df[TARGET]))

# --------------------------------------------------
# 2. Scale using TRAIN only
# --------------------------------------------------

scaler = StandardScaler().fit(tr[FEATURES])

Xtr = scaler.transform(tr[FEATURES])
Xva = scaler.transform(va[FEATURES])
Xte = scaler.transform(te[FEATURES])

ytr = tr[TARGET].to_numpy()
yva = va[TARGET].to_numpy()
yte = te[TARGET].to_numpy()

# --------------------------------------------------
# 3. Optional random oversampling
# --------------------------------------------------

def make_training_data(X, y, strategy, seed=42):
    if strategy == "none":
        return X, y

    rng = np.random.default_rng(seed)
    classes, counts = np.unique(y, return_counts=True)

    if strategy == "oversample":
        target_count = counts.max()
    else:
        raise ValueError("Unknown balancing strategy")

    selected = []

    for cls in range(N_CLASSES):
        cls_idx = np.where(y == cls)[0]

        if len(cls_idx) == 0:
            raise ValueError(f"Class {cls} is missing from training data.")

        chosen = rng.choice(
            cls_idx,
            size=target_count,
            replace=(len(cls_idx) < target_count)
        )
        selected.append(chosen)

    idx = np.concatenate(selected)
    rng.shuffle(idx)

    return X[idx], y[idx]


# --------------------------------------------------
# 4. Try architectures and balancing strategies
#    Select using validation Macro F1
# --------------------------------------------------

architectures = [
    (8, 4),
    (16, 8),
    (32, 16)
]

strategies = [
    "none",
    "oversample"
]

best = None
results = []

for strategy in strategies:
    Xb, yb = make_training_data(Xtr, ytr, strategy)

    for hidden in architectures:
        model = MLPClassifier(
            hidden_layer_sizes=hidden,
            activation="relu",
            solver="adam",
            alpha=0.001,
            batch_size="auto",
            learning_rate_init=0.001,
            max_iter=2000,
            tol=0.0001,
            n_iter_no_change=50,
            random_state=42
        )

        model.fit(Xb, yb)

        pred = model.predict(Xva)

        macro_f1 = f1_score(
            yva,
            pred,
            labels=[0, 1, 2, 3],
            average="macro",
            zero_division=0
        )

        accuracy = accuracy_score(yva, pred)

        results.append({
            "strategy": strategy,
            "hidden": hidden,
            "macro_f1": macro_f1,
            "accuracy": accuracy
        })

        print(
            f"strategy={strategy:10s} "
            f"hidden={hidden} "
            f"val_macro_f1={macro_f1:.3f} "
            f"val_acc={accuracy:.3f}"
        )

        # Macro F1 is the primary selection metric.
        # Accuracy is used only to break ties.
        if (
            best is None
            or macro_f1 > best["macro_f1"] + 1e-6
            or (
                abs(macro_f1 - best["macro_f1"]) <= 1e-6
                and accuracy > best["accuracy"]
            )
        ):
            best = {
                "strategy": strategy,
                "hidden": hidden,
                "macro_f1": macro_f1,
                "accuracy": accuracy
            }

print("\nValidation comparison")
print(pd.DataFrame(results).sort_values(
    ["macro_f1", "accuracy"],
    ascending=False
).to_string(index=False))

print("\nSelected configuration:", best)

# --------------------------------------------------
# 5. Retrain selected configuration on TRAIN + VAL
#    Test remains untouched until final evaluation
# --------------------------------------------------

trainval = pd.concat([tr, va], ignore_index=True)

final_scaler = StandardScaler().fit(trainval[FEATURES])

Xtrainval = final_scaler.transform(trainval[FEATURES])
Xtest = final_scaler.transform(te[FEATURES])

ytrainval = trainval[TARGET].to_numpy()

Xfinal, yfinal = make_training_data(
    Xtrainval,
    ytrainval,
    best["strategy"]
)

mlp = MLPClassifier(
    hidden_layer_sizes=best["hidden"],
    activation="relu",
    solver="adam",
    alpha=0.001,
    batch_size="auto",
    learning_rate_init=0.001,
    max_iter=2000,
    tol=0.0001,
    n_iter_no_change=50,
    random_state=42
)

mlp.fit(Xfinal, yfinal)

# --------------------------------------------------
# 6. Final TEST evaluation
# --------------------------------------------------

pred = mlp.predict(Xtest)

report = classification_report(
    yte,
    pred,
    labels=[0, 1, 2, 3],
    target_names=CLASS_NAMES,
    digits=3,
    zero_division=0
)

cm = confusion_matrix(yte, pred, labels=[0, 1, 2, 3])

test_acc = accuracy_score(yte, pred)
test_macro_f1 = f1_score(
    yte,
    pred,
    labels=[0, 1, 2, 3],
    average="macro",
    zero_division=0
)

print("\nFINAL TEST RESULTS")
print("Accuracy:", round(test_acc, 4))
print("Macro F1:", round(test_macro_f1, 4))
print("\nClassification report:")
print(report)
print("Confusion matrix:")
print(cm)

with open("mlp_v2_report.txt", "w") as f:
    f.write("MLP V2 RESULTS\n")
    f.write(f"Selected configuration: {best}\n")
    f.write(f"Test accuracy: {test_acc:.4f}\n")
    f.write(f"Test macro F1: {test_macro_f1:.4f}\n\n")
    f.write(report)
    f.write("\nConfusion matrix:\n")
    f.write(np.array2string(cm))

# --------------------------------------------------
# 7. Export weights to C header
# --------------------------------------------------

def arr(name, a):
    values = np.asarray(a, dtype=float).ravel()
    values[np.abs(values) < 1e-30] = 0.0

    flat = ", ".join(f"{v:.8e}f" for v in values)

    return (
        f"static const float {name}[{values.size}] "
        f"= {{{flat}}};\n"
    )


(W1, W2, W3), (b1, b2, b3) = mlp.coefs_, mlp.intercepts_

with open("mlp_weights.h", "w") as f:
    f.write("#pragma once\n")
    f.write("// Generated by train_mlp_v2.py\n")
    f.write("// Output classes: 0 Normal, 1 Warning, 2 Danger, 3 Critical\n")
    f.write("// Hidden activation: ReLU\n")
    f.write("// Feature order must match the ESP32 inference code\n")

    f.write(f"#define N_IN {W1.shape[0]}\n")
    f.write(f"#define H1 {W1.shape[1]}\n")
    f.write(f"#define H2 {W2.shape[1]}\n")
    f.write(f"#define N_OUT {W3.shape[1]}\n")

    f.write("// Feature order: " + ", ".join(FEATURES) + "\n")

    f.write(arr("MEAN", final_scaler.mean_))
    f.write(arr("STD", final_scaler.scale_))

    f.write(arr("W1", W1))
    f.write(arr("BIAS1", b1))
    f.write(arr("W2", W2))
    f.write(arr("B2", b2))
    f.write(arr("W3", W3))
    f.write(arr("B3", b3))

params = sum(
    a.size for a in (W1, W2, W3, b1, b2, b3)
)

print("\nExported mlp_weights.h")
print("Input:", W1.shape[0])
print("Hidden:", W1.shape[1], W2.shape[1])
print("Output:", W3.shape[1])
print("Parameters:", params)

# --------------------------------------------------
# 8. Export test rows for ESP32 comparison
# --------------------------------------------------

rng = np.random.default_rng(1)
sample_count = min(10, len(te))
sample_idx = rng.choice(len(te), sample_count, replace=False)

chk = te.iloc[sample_idx][FEATURES].copy()
chk["expected"] = mlp.predict(
    final_scaler.transform(chk[FEATURES])
)

chk.to_csv("check_rows.csv", index=False)

print("\nESP32 check rows:")
print(chk.to_string(index=False))
print("\nDone.")
