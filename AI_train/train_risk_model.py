import pandas as pd
from sklearn.tree import DecisionTreeClassifier
from sklearn.metrics import classification_report, confusion_matrix

df = pd.read_csv("mascot_heat_synth.csv")
df = df[df.sensor_fault == 0].dropna(subset=["d_temp_1min"])   # drop faults + first 12 rows

FEATURES = ["temp_in", "hum_in", "temp_out", "d_temp_1min",
            "motion_rms_avg_30s", "fan_level", "minutes_since_start"]
tr, va, te = (df[df.split == s] for s in ("train", "val", "test"))

best = None
for d in [3, 4, 5, 6, 8]:
    clf = DecisionTreeClassifier(max_depth=d, class_weight="balanced", random_state=0)
    clf.fit(tr[FEATURES], tr.label_risk)
    acc = clf.score(va[FEATURES], va.label_risk)
    print(f"depth={d} val_acc={acc:.3f}")
    if best is None or acc > best[0] + 0.005:     # prefer shallower on ties
        best = (acc, d, clf)

clf = best[2]
print("chosen depth:", best[1])
pred = clf.predict(te[FEATURES])
print(classification_report(te.label_risk, pred, digits=3))
print(confusion_matrix(te.label_risk, pred))

try:
    from micromlgen import port
    open("model.h", "w").write(port(clf))
    print("wrote model.h")
except ImportError:
    print("pip install micromlgen to export model.h")
