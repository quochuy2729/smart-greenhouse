"""Huấn luyện, đánh giá và export model TinyML sang C header (T05).

  python train.py                          # dùng mọi file trong data/raw/
  python train.py --version real-v2        # đặt tên phiên bản model (hiện trên dashboard)
  python train.py --allow-synth            # cho phép dữ liệu giả lập synth_*.csv (chỉ để chạy thử)
  python train.py --out /tmp/model_data.h --out-dir /tmp/out --data "/tmp/raw/*.csv"   # thử nghiệm

Đánh giá (cross-validation theo phiên):
  - Mỗi file CSV là một phiên, chỉ có một nhãn. k = số phiên ít nhất của một lớp (phải >= 2).
  - Fold j giữ ra phiên thứ j của MỖI lớp làm test (phiên dư của lớp nhiều phiên được chia đều vào các
    fold), train trên các phiên còn lại. Mọi phiên được test đúng một lần, mọi fold có đủ 4 lớp ở cả
    train lẫn test.
  - Confusion matrix và classification report lấy từ dự đoán out-of-fold (gộp các fold).
  - Accuracy báo cáo dạng trung bình ± độ lệch chuẩn qua các fold.
  - Baseline luật ngưỡng chạy trên đúng các fold đó để so sánh.
Model export được train lại trên TOÀN BỘ dữ liệu.

Kết quả:
  firmware/node_hub/include/model_data.h   trọng số MLP dạng mảng float (--out để đổi)
  tools/out/report.txt                      số phiên/mẫu, accuracy từng fold, baseline, confusion matrix
  tools/out/confusion_matrix.png            ma trận nhầm lẫn out-of-fold (đưa vào báo cáo mục 3.5.2)
"""
import argparse
import os
import time

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt  # noqa: E402
import numpy as np  # noqa: E402
from sklearn.metrics import (ConfusionMatrixDisplay, accuracy_score, classification_report,  # noqa: E402
                             confusion_matrix, f1_score)
from sklearn.preprocessing import StandardScaler  # noqa: E402

from common import (CLASSES, FEATURE_SET, FEATURES, GAP_RESET_S, HIDDEN_DEFAULT, ROOT, SEED, WINDOW,  # noqa: E402
                    is_synthetic, list_files, load_dataset, make_model)

HEADER = os.path.join(ROOT, "..", "firmware", "node_hub", "include", "model_data.h")
OUT_DIR = os.path.join(ROOT, "out")
SYNTH_WARNING = "SYNTHETIC – KHÔNG DÙNG CHO BÁO CÁO"
MIN_SESSIONS = 2         # tối thiểu để có cross-validation
RECOMMENDED_SESSIONS = 4

# Baseline luật ngưỡng (cùng ngưỡng mặc định với firmware/RuleChain: DEFAULT_TEMP_HIGH = 32)
BASE_TEMP_HIGH = 32.0
BASE_HUM_HIGH = 80.0
BASE_HUM_LOW = 40.0


def c_array(name, arr):
    vals = ", ".join(f"{v:.7g}f" for v in np.asarray(arr, dtype=np.float32).ravel())
    return f"static const float {name}[] = {{{vals}}};\n"


def baseline_predict(X):
    """T > 32 -> hot, H > 80 -> humid, H < 40 -> dry, còn lại normal (xét theo thứ tự đó)."""
    t, h = X[:, 0], X[:, 1]
    pred = np.full(len(X), CLASSES.index("normal"))
    pred[h < BASE_HUM_LOW] = CLASSES.index("dry")
    pred[h > BASE_HUM_HIGH] = CLASSES.index("humid")
    pred[t > BASE_TEMP_HIGH] = CLASSES.index("hot")
    return pred


def check_exportable(model):
    """Chặn export model mà firmware (softmax trên 4 nơ-ron) sẽ hiểu sai."""
    classes = [int(c) for c in model.classes_]
    if classes != list(range(len(CLASSES))):
        raise SystemExit(f"Model chỉ học được các lớp {classes}, cần {list(range(len(CLASSES)))}: thiếu dữ liệu lớp.")
    if model.out_activation_ != "softmax":
        raise SystemExit(f"Lớp ra của model là '{model.out_activation_}', firmware cần softmax.")
    n_out = model.coefs_[-1].shape[1]
    if n_out != len(CLASSES):
        raise SystemExit(f"Lớp ra có {n_out} nơ-ron, cần {len(CLASSES)}.")
    return n_out


def session_folds(y, groups, seed):
    """Chia phiên thành k fold, mỗi fold có ít nhất 1 phiên của mỗi lớp.

    Trả về (k, fold_of_session: dict session -> fold, sessions_per_class: dict lớp -> list phiên).
    """
    rng = np.random.default_rng(seed)
    per_class = {c: sorted({int(g) for g in groups[y == i]}) for i, c in enumerate(CLASSES)}
    k = min(len(s) for s in per_class.values())
    fold_of = {}
    for c, sess in per_class.items():
        sess = list(rng.permutation(sess))
        for j, part in enumerate(np.array_split(np.array(sess), k)):
            for g in part:
                fold_of[int(g)] = j
    return k, fold_of, per_class


def export_header(path, model, scaler, version, n_train, cv_text, synthetic):
    weights = model.coefs_          # mỗi phần tử shape (n_in, n_out)
    biases = model.intercepts_
    n_classes = check_exportable(model)
    sizes_in = [w.shape[0] for w in weights]
    sizes_out = [w.shape[1] for w in weights]
    max_width = max(sizes_in + sizes_out)
    n_params = sum(w.size + b.size for w, b in zip(weights, biases))

    s = ["// SINH TỰ ĐỘNG bởi tools/train.py – không sửa tay.\n"]
    if synthetic:
        s.append(f"// {SYNTH_WARNING}\n")
    s += [
        f"// {time.strftime('%Y-%m-%d %H:%M')} · train trên toàn bộ {n_train} mẫu · {cv_text}\n",
        f"// {n_params} tham số = {n_params * 4} byte flash\n",
        "#pragma once\n\n",
        f'#define MODEL_VERSION "{version}"\n',
        f"#define MODEL_FEATURE_SET {FEATURE_SET}\n",
        f"#define MODEL_N_FEATURES {len(FEATURES)}\n",
        f"#define MODEL_N_CLASSES {n_classes}\n",
        f"#define MODEL_N_LAYERS {len(weights)}\n",
        f"#define MODEL_MAX_WIDTH {max_width}\n",
        f"#define MODEL_WINDOW {WINDOW}\n",
        f"#define MODEL_GAP_RESET_S {GAP_RESET_S}\n",
        f"#define MODEL_CLASS_HOT {CLASSES.index('hot')}\n\n",
        f"// Thứ tự đặc trưng: {', '.join(FEATURES)}\n",
        "// d_temp, d_hum: (x - x_ref) * 60 / dt_s (mỗi phút), x_ref cách MODEL_WINDOW mẫu,\n",
        "// reset chuỗi khi hai mẫu liên tiếp cách nhau > MODEL_GAP_RESET_S giây.\n",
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
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    with open(path, "w", encoding="utf-8") as f:
        f.writelines(s)
    return n_params


def fmt_ms(vals):
    vals = np.asarray(vals, dtype=float)
    std = vals.std(ddof=1) if len(vals) > 1 else 0.0
    return f"{vals.mean():.4f} ± {std:.4f}"


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--version", default=time.strftime("m%Y%m%d"))
    ap.add_argument("--hidden", default=",".join(map(str, HIDDEN_DEFAULT)), help="số nơ-ron mỗi lớp ẩn")
    ap.add_argument("--allow-synth", action="store_true",
                    help="cho phép dùng synth_*.csv; version bị gắn hậu tố -SYNTHETIC")
    ap.add_argument("--data", default=None, help="glob file CSV (mặc định tools/data/raw/*.csv)")
    ap.add_argument("--out", default=HEADER, help="đường dẫn header ghi ra (mặc định firmware/.../model_data.h)")
    ap.add_argument("--out-dir", default=OUT_DIR, help="thư mục ghi report.txt và confusion_matrix.png")
    ap.add_argument("--seed", type=int, default=SEED, help="seed chia fold")
    args = ap.parse_args()

    # ---------- 1. Kiểm tra dữ liệu (chưa ghi gì ra đĩa) ----------
    files = list_files(args.data)
    if not files:
        raise SystemExit("Không có dữ liệu. Chạy collect.py (hoặc synth_data.py để thử).")
    synth = [f for f in files if is_synthetic(f)]
    if synth and not args.allow_synth:
        raise SystemExit(f"Có {len(synth)} file dữ liệu giả lập synth_*.csv. Xóa/di chuyển chúng trước khi train "
                         f"bản thật, hoặc thêm --allow-synth nếu chỉ chạy thử.")
    synthetic = bool(synth)
    version = args.version
    if synthetic and not version.endswith("-SYNTHETIC"):
        version += "-SYNTHETIC"

    X, y, groups, files = load_dataset(files=files)
    hidden = tuple(int(v) for v in args.hidden.split(","))
    stats = {c: (len(np.unique(groups[y == i])), int((y == i).sum())) for i, c in enumerate(CLASSES)}
    print(f"{len(X)} mẫu từ {len(files)} phiên; (phiên, mẫu) mỗi lớp: {stats}")
    missing = [c for c, (n_sess, _) in stats.items() if n_sess == 0]
    if missing:
        raise SystemExit(f"Thiếu dữ liệu cho nhãn {missing}. Cần ≥ {MIN_SESSIONS} phiên/nhãn, "
                         f"khuyên ≥ {RECOMMENDED_SESSIONS}. Không ghi header.")
    k, fold_of, per_class = session_folds(y, groups, args.seed)
    if k < MIN_SESSIONS:
        few = [c for c, (n_sess, _) in stats.items() if n_sess < MIN_SESSIONS]
        raise SystemExit(f"Nhãn {few} chỉ có {k} phiên: cần ≥ {MIN_SESSIONS} phiên/nhãn để đánh giá chéo theo phiên, "
                         f"khuyên ≥ {RECOMMENDED_SESSIONS}. Không ghi header.")
    if k < RECOMMENDED_SESSIONS:
        print(f"CẢNH BÁO: chỉ có {k} phiên ở lớp ít nhất, khuyên ≥ {RECOMMENDED_SESSIONS} phiên/nhãn.")

    # ---------- 2. Cross-validation theo phiên ----------
    sample_fold = np.array([fold_of[int(g)] for g in groups])
    oof = np.full(len(y), -1)
    base = baseline_predict(X)
    fold_rows = []
    for j in range(k):
        te = sample_fold == j
        tr = ~te
        scaler = StandardScaler().fit(X[tr])
        model = make_model(hidden, SEED)
        model.fit(scaler.transform(X[tr]), y[tr])
        check_exportable(model)    # mỗi fold train phải đủ 4 lớp
        oof[te] = model.predict(scaler.transform(X[te]))
        test_sessions = sorted({os.path.basename(files[g]) for g in np.unique(groups[te])})
        fold_rows.append((j, int(tr.sum()), int(te.sum()), accuracy_score(y[te], oof[te]),
                          accuracy_score(y[te], base[te]), test_sessions))
        print(f"fold {j}: test {int(te.sum())} mẫu, acc MLP {fold_rows[-1][3]:.3f}, baseline {fold_rows[-1][4]:.3f}")
    assert (oof >= 0).all()

    labels = list(range(len(CLASSES)))
    acc_folds = [r[3] for r in fold_rows]
    base_folds = [r[4] for r in fold_rows]
    acc_oof = accuracy_score(y, oof)
    acc_base = accuracy_score(y, base)
    f1_oof = f1_score(y, oof, labels=labels, average="macro", zero_division=0)
    f1_base = f1_score(y, base, labels=labels, average="macro", zero_division=0)
    report = classification_report(y, oof, labels=labels, target_names=CLASSES, zero_division=0, digits=3)
    report_base = classification_report(y, base, labels=labels, target_names=CLASSES, zero_division=0, digits=3)
    cm = confusion_matrix(y, oof, labels=labels)
    cm_base = confusion_matrix(y, base, labels=labels)
    cv_text = f"CV {k} fold theo phiên: accuracy {fmt_ms(acc_folds)}"
    print(f"{cv_text}\n{report}")

    # ---------- 3. Model export: train trên toàn bộ dữ liệu ----------
    scaler = StandardScaler().fit(X)
    model = make_model(hidden, SEED)
    model.fit(scaler.transform(X), y)
    check_exportable(model)
    train_acc = accuracy_score(y, model.predict(scaler.transform(X)))

    # ---------- 4. Ghi kết quả ----------
    os.makedirs(args.out_dir, exist_ok=True)
    fig, ax = plt.subplots(figsize=(6, 5))
    ConfusionMatrixDisplay(cm, display_labels=CLASSES).plot(cmap="Greens", ax=ax, colorbar=False)
    ax.set_title(f"Confusion matrix out-of-fold – {version}\n{k}-fold theo phiên, acc {fmt_ms(acc_folds)}",
                 fontsize=10)
    if synthetic:
        fig.suptitle(SYNTH_WARNING, color="red", fontweight="bold", y=1.04)
    fig.savefig(os.path.join(args.out_dir, "confusion_matrix.png"), dpi=150, bbox_inches="tight")
    plt.close(fig)

    n_params = export_header(args.out, model, scaler, version, len(X), cv_text, synthetic)

    lines = []
    if synthetic:
        lines += [f"!!! {SYNTH_WARNING} !!!", f"Dữ liệu có {len(synth)}/{len(files)} file synth_*.csv", ""]
    lines += [
        f"model {version}, hidden {hidden}, {n_params} tham số ({n_params * 4} B), feature set {FEATURE_SET}",
        f"đặc trưng: {', '.join(FEATURES)} (d_* theo phút, WINDOW={WINDOW}, GAP_RESET_S={GAP_RESET_S})",
        "",
        "Dữ liệu:",
        f"  {'lớp':<8}{'phiên':>7}{'mẫu':>8}",
    ]
    for c in CLASSES:
        lines.append(f"  {c:<8}{stats[c][0]:>7}{stats[c][1]:>8}")
    lines += [
        f"  {'tổng':<8}{len(files):>7}{len(X):>8}",
        "",
        f"Đánh giá: cross-validation {k} fold theo phiên (mỗi fold giữ ra ≥ 1 phiên của mỗi lớp, seed {args.seed})",
        f"  {'fold':<6}{'train':>7}{'test':>7}{'acc MLP':>10}{'acc luật':>10}  phiên test",
    ]
    for j, ntr, nte, a, b, sess in fold_rows:
        lines.append(f"  {j:<6}{ntr:>7}{nte:>7}{a:>10.4f}{b:>10.4f}  {', '.join(sess)}")
    lines += [
        "",
        f"accuracy MLP (mean ± std qua {k} fold): {fmt_ms(acc_folds)}",
        f"accuracy MLP gộp out-of-fold: {acc_oof:.4f}",
        "",
        "So sánh với baseline luật ngưỡng (T > 32 -> hot, H > 80 -> humid, H < 40 -> dry, còn lại normal):",
        f"  {'phương pháp':<24}{'acc mean ± std':>20}{'acc OOF':>10}{'macro-F1':>10}",
        f"  {'MLP (TinyML)':<24}{fmt_ms(acc_folds):>20}{acc_oof:>10.4f}{f1_oof:>10.4f}",
        f"  {'luật ngưỡng':<24}{fmt_ms(base_folds):>20}{acc_base:>10.4f}{f1_base:>10.4f}",
        "",
        "Classification report MLP (out-of-fold):",
        report,
        "Confusion matrix MLP out-of-fold (hàng = thật, cột = dự đoán, thứ tự " + ", ".join(CLASSES) + "):",
        str(cm),
        "",
        "Classification report luật ngưỡng:",
        report_base,
        "Confusion matrix luật ngưỡng:",
        str(cm_base),
        "",
        f"Model export: train lại trên toàn bộ {len(X)} mẫu; accuracy trên chính tập train {train_acc:.4f} "
        "(chỉ để tham khảo, không phải accuracy kiểm tra).",
    ]
    with open(os.path.join(args.out_dir, "report.txt"), "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")
    if synthetic:
        print(f"!!! {SYNTH_WARNING} !!!")
    print(f"Đã ghi {os.path.normpath(args.out)} ({n_params} tham số, version {version}) và "
          f"{os.path.normpath(args.out_dir)}/report.txt, confusion_matrix.png")


if __name__ == "__main__":
    main()
