"""Huấn luyện, đánh giá và export model TinyML sang C header (T05).

  python train.py                       # dùng mọi file trong data/raw/
  python train.py --version real-v2     # đặt tên phiên bản model (hiện trên dashboard)

Kết quả:
  firmware/node_hub/include/model_data.h   trọng số MLP dạng mảng float
  tools/out/report.txt                      accuracy, classification report
  tools/out/confusion_matrix.png            ma trận nhầm lẫn (đưa vào báo cáo mục 3.5.2)
"""
import argparse
import os
import time

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np
from sklearn.metrics import ConfusionMatrixDisplay, accuracy_score, classification_report, confusion_matrix
from sklearn.model_selection import GroupShuffleSplit
from sklearn.neural_network import MLPClassifier
from sklearn.preprocessing import StandardScaler

from common import CLASSES, FEATURES, ROOT, WINDOW, load_dataset

HEADER = os.path.join(ROOT, "..", "firmware", "node_hub", "include", "model_data.h")
OUT_DIR = os.path.join(ROOT, "out")


def c_array(name, arr):
    vals = ", ".join(f"{v:.7g}f" for v in np.asarray(arr, dtype=np.float32).ravel())
    return f"static const float {name}[] = {{{vals}}};\n"


def export_header(model, scaler, version, n_train, acc):
    weights = model.coefs_          # mỗi phần tử shape (n_in, n_out)
    biases = model.intercepts_
    sizes_in = [w.shape[0] for w in weights]
    sizes_out = [w.shape[1] for w in weights]
    max_width = max(sizes_in + sizes_out)
    n_params = sum(w.size + b.size for w, b in zip(weights, biases))

    s = [
        "// SINH TỰ ĐỘNG bởi tools/train.py – không sửa tay.\n",
        f"// {time.strftime('%Y-%m-%d %H:%M')} · {n_train} mẫu train · test accuracy {acc:.3f}\n",
        f"// {n_params} tham số = {n_params * 4} byte flash\n",
        "#pragma once\n\n",
        f'#define MODEL_VERSION "{version}"\n',
        f"#define MODEL_N_FEATURES {len(FEATURES)}\n",
        f"#define MODEL_N_CLASSES {len(CLASSES)}\n",
        f"#define MODEL_N_LAYERS {len(weights)}\n",
        f"#define MODEL_MAX_WIDTH {max_width}\n",
        f"#define MODEL_WINDOW {WINDOW}\n",
        f"#define MODEL_CLASS_HOT {CLASSES.index('hot')}\n\n",
        f"// Thứ tự đặc trưng: {', '.join(FEATURES)}\n",
        c_array("MODEL_MEAN", scaler.mean_),
        c_array("MODEL_SCALE", scaler.scale_),
        f"static const int MODEL_LAYER_IN[] = {{{', '.join(map(str, sizes_in))}}};\n",
        f"static const int MODEL_LAYER_OUT[] = {{{', '.join(map(str, sizes_out))}}};\n",
    ]
    for i, (w, b) in enumerate(zip(weights, biases)):
        s.append(c_array(f"MODEL_W{i}", w.T))   # lưu [out][in] cho vòng lặp trong firmware
        s.append(c_array(f"MODEL_B{i}", b))
    s.append("static const float *const MODEL_W[] = {" + ", ".join(f"MODEL_W{i}" for i in range(len(weights))) + "};\n")
    s.append("static const float *const MODEL_B[] = {" + ", ".join(f"MODEL_B{i}" for i in range(len(weights))) + "};\n")
    s.append("static const char *const MODEL_CLASSES[] = {" + ", ".join(f'"{c}"' for c in CLASSES) + "};\n")
    with open(HEADER, "w", encoding="utf-8") as f:
        f.writelines(s)
    return n_params


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--version", default=time.strftime("m%Y%m%d"))
    ap.add_argument("--hidden", default="12,8", help="số nơ-ron mỗi lớp ẩn")
    args = ap.parse_args()

    X, y, groups, files = load_dataset()
    if len(X) == 0:
        raise SystemExit("Không có dữ liệu trong tools/data/raw. Chạy collect.py (hoặc synth_data.py để thử).")
    print(f"{len(X)} mẫu từ {len(files)} phiên; phân bố lớp:",
          {c: int((y == i).sum()) for i, c in enumerate(CLASSES)})

    # Tách theo phiên để test là dữ liệu model chưa từng thấy (tránh rò rỉ giữa các mẫu liền kề)
    split = GroupShuffleSplit(n_splits=1, test_size=0.25, random_state=0)
    tr, te = next(split.split(X, y, groups))
    scaler = StandardScaler().fit(X[tr])
    hidden = tuple(int(v) for v in args.hidden.split(","))
    model = MLPClassifier(hidden_layer_sizes=hidden, activation="relu", max_iter=2000, random_state=0)
    model.fit(scaler.transform(X[tr]), y[tr])

    pred = model.predict(scaler.transform(X[te]))
    acc = accuracy_score(y[te], pred)
    labels = list(range(len(CLASSES)))
    report = classification_report(y[te], pred, labels=labels, target_names=CLASSES, zero_division=0)
    print(f"Test accuracy: {acc:.3f}\n{report}")

    os.makedirs(OUT_DIR, exist_ok=True)
    cm = confusion_matrix(y[te], pred, labels=labels)
    ConfusionMatrixDisplay(cm, display_labels=CLASSES).plot(cmap="Greens")
    plt.title(f"Confusion matrix – {args.version} (acc {acc:.2%})")
    plt.savefig(os.path.join(OUT_DIR, "confusion_matrix.png"), dpi=150, bbox_inches="tight")

    n_params = export_header(model, scaler, args.version, len(tr), acc)
    with open(os.path.join(OUT_DIR, "report.txt"), "w", encoding="utf-8") as f:
        f.write(f"model {args.version}, hidden {hidden}, {n_params} params ({n_params * 4} B)\n")
        f.write(f"train {len(tr)} / test {len(te)} mẫu, {len(files)} phiên\n")
        f.write(f"test accuracy {acc:.4f}\n\n{report}\n{cm}\n")
    print(f"Đã ghi {os.path.normpath(HEADER)} ({n_params} tham số)")


if __name__ == "__main__":
    main()
