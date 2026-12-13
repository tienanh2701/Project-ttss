#!/usr/bin/env python3
"""Pipeline vẽ 6 biểu đồ thực nghiệm (300 DPI) từ các bảng kết quả CSV
cho dự án Song song hóa Thuật toán Nén & Giải mã Huffman (OpenMP).

Đầu vào / đầu ra mặc định:
  --results-dir results
  --fig-dir     report/figures
  --skip-missing  Bỏ qua các CSV chưa có thay vì dừng lỗi.
"""

from __future__ import annotations

import argparse
import csv
import math
import sys
from pathlib import Path
from typing import Any, Dict, List, Optional, Sequence, Tuple

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np


PALETTE = {
    "navy": "#1B365D",
    "blue": "#2B6CB0",
    "teal": "#0D9488",
    "amber": "#D97706",
    "crimson": "#C53030",
    "slate": "#4A5568",
    "purple": "#6B46C1",
    "light_blue": "#DBEAFE",
    "light_teal": "#CCFBF1",
    "light_amber": "#FEF3C7",
    "light_red": "#FEE2E2",
    "grid": "#CBD5E0",
}

CSV_SCHEMAS: Dict[str, List[str]] = {
    "cases_results.csv": [
        "dataset", "case_id", "case_name", "threads", "block_kb",
        "orig_bytes", "comp_bytes", "ratio_pct", "t_freq_ms", "t_tree_us",
        "t_encode_ms", "t_decode_ms", "t_total_compress_ms",
        "comp_mib_s", "dec_mib_s", "crc_ok",
    ],
    "exp1_tree_breakeven.csv": [
        "alphabet_size", "threads", "naive_pq_us",
        "seq_moffat_us", "omp_ostadzadeh_us", "speedup_vs_seq",
    ],
    "exp2_lut_two_level.csv": [
        "dataset", "decoder_name", "k1_bits", "header_bytes", "lut_kb",
        "l1_hits", "l2_hits", "l1_hit_pct", "decode_ms", "decode_mib_s", "crc_ok",
    ],
    "exp3_overhead.csv": [
        "block_kb", "num_blocks", "orig_bytes", "raw_bitstream_bytes",
        "archive_bytes", "overhead_bytes", "overhead_pct", "ratio_pct",
    ],
    "exp3_scaling.csv": [
        "mode", "threads", "t_compress_ms", "t_decode_ms",
        "comp_mib_s", "dec_mib_s", "speedup_comp_vs_t1", "speedup_dec_vs_t1",
        "eff_comp_pct", "eff_dec_pct", "speedup_comp_vs_case2b", "speedup_dec_vs_case2b",
    ],
    "exp4_global_vs_block.csv": [
        "dataset", "mode", "block_kb", "orig_bytes", "comp_bytes",
        "ratio_pct", "t_compress_ms", "t_decode_ms", "comp_mib_s", "dec_mib_s",
    ],
    "exp5_huffman_vs_tans.csv": [
        "p0", "entropy_bpb", "huff_comp_bytes", "huff_bpb",
        "huff_enc_mib_s", "huff_dec_mib_s", "tans_comp_bytes", "tans_bpb",
        "tans_enc_mib_s", "tans_dec_mib_s", "huff_ok", "tans_ok",
    ],
}


def setup_matplotlib_style() -> None:
    """Thiết lập cấu hình đồ họa matplotlib chuẩn xuất bản hỗ trợ tiếng Việt."""
    plt.rcParams.update({
        "font.family": "sans-serif",
        "font.sans-serif": ["Segoe UI", "DejaVu Sans", "Arial"],
        "axes.unicode_minus": False,
        "figure.dpi": 300,
        "savefig.dpi": 300,
        "axes.edgecolor": "#94A3B8",
        "axes.linewidth": 0.9,
        "axes.spines.top": False,
        "axes.spines.right": False,
        "axes.grid": True,
        "grid.color": "#CBD5E0",
        "grid.linestyle": "--",
        "grid.alpha": 0.5,
        "axes.titlesize": 11.5,
        "axes.titleweight": "bold",
        "axes.labelsize": 10,
        "xtick.labelsize": 9,
        "ytick.labelsize": 9,
        "legend.fontsize": 8.8,
        "legend.framealpha": 0.92,
        "legend.edgecolor": "#CBD5E0",
    })


def parse_float(val: Any, default: Optional[float] = None) -> Optional[float]:
    if val is None:
        return default
    s = str(val).strip()
    if s == "" or s.lower() in {"na", "n/a", "nan", "null", "none", "-"}:
        return default
    try:
        v = float(s)
        return default if math.isnan(v) or math.isinf(v) else v
    except ValueError:
        return default


def parse_int(val: Any, default: Optional[int] = None) -> Optional[int]:
    f = parse_float(val, None)
    if f is None:
        return default
    return int(round(f))


def parse_bool(val: Any) -> Optional[bool]:
    if val is None:
        return None
    s = str(val).strip().lower()
    if s in {"1", "true", "pass", "ok", "yes", "y"}:
        return True
    if s in {"0", "false", "fail", "no", "n"}:
        return False
    return None


def fmt_block_kb(kb: int) -> str:
    if kb <= 0:
        return "Toàn tệp"
    if kb >= 1024 and kb % 1024 == 0:
        return f"{kb // 1024} MB"
    return f"{kb} KB"


def load_csv_table(
    csv_path: Path,
    expected_cols: Sequence[str],
    skip_missing: bool = False,
) -> Tuple[Optional[List[Dict[str, str]]], Optional[str]]:
    """Đọc CSV và kiểm tra đúng bộ cột theo schema thực nghiệm."""
    if not csv_path.exists():
        msg = f"Thiếu tệp CSV: {csv_path}"
        if skip_missing:
            return None, msg
        raise FileNotFoundError(msg)

    with csv_path.open("r", encoding="utf-8-sig", newline="") as f:
        reader = csv.DictReader(f)
        if reader.fieldnames is None:
            msg = f"Tệp CSV rỗng hoặc thiếu dòng tiêu đề: {csv_path}"
            if skip_missing:
                return None, msg
            raise ValueError(msg)
        fieldnames = [c.strip() for c in reader.fieldnames]
        missing_cols = [c for c in expected_cols if c not in fieldnames]
        if missing_cols:
            raise ValueError(
                f"CSV {csv_path.name} sai schema! Thiếu cột: {missing_cols}. "
                f"Cột thực tế: {fieldnames}"
            )
        rows: List[Dict[str, str]] = []
        for raw_row in reader:
            cleaned = {k.strip(): (v.strip() if v is not None else "") for k, v in raw_row.items() if k is not None}
            if any(cleaned.values()):
                rows.append(cleaned)
    return rows, None


def load_all_csvs(
    results_dir: Path,
    skip_missing: bool = False,
) -> Tuple[Dict[str, Optional[List[Dict[str, str]]]], List[str]]:
    tables: Dict[str, Optional[List[Dict[str, str]]]] = {}
    warnings: List[str] = []
    for fname, cols in CSV_SCHEMAS.items():
        rows, warn = load_csv_table(results_dir / fname, cols, skip_missing=skip_missing)
        tables[fname] = rows
        if warn:
            warnings.append(warn)
    return tables, warnings


def match_dataset_rows(rows: List[Dict[str, str]], tag: str) -> List[Dict[str, str]]:
    """Lọc dòng theo mã dataset (ví dụ 'D2' khớp 'D2_natural_zipf' hoặc 'd2')."""
    t = tag.lower()
    exact = [r for r in rows if r.get("dataset", "").lower() == t]
    if exact:
        return exact
    pref = [r for r in rows if r.get("dataset", "").lower().startswith(t)]
    if pref:
        return pref
    return [r for r in rows if t in r.get("dataset", "").lower()]


def normalize_case_key(case_id: str) -> str:
    s = case_id.strip().lower().replace("_", " ").replace("-", " ")
    if "2a" in s:
        return "Case 2A"
    if "2b" in s:
        return "Case 2B"
    if "1" in s and "case" in s or s == "1":
        return "Case 1"
    if "3" in s:
        return "Case 3"
    if "4" in s:
        return "Case 4"
    return case_id.strip()


def normalize_decoder_key(name: str) -> str:
    s = name.strip().lower().replace("_", " ").replace("-", " ")
    if "pointer" in s or "tree" in s:
        return "Pointer Tree"
    if "scan" in s or ("canon" in s and "lut" not in s):
        return "Canonical Scan"
    if "1" in s and "level" in s or "1level" in s or "single" in s:
        return "1-Level LUT"
    if "2" in s and "level" in s or "2level" in s or "two" in s:
        return "2-Level LUT"
    return name.strip()


def normalize_mode_key(mode: str) -> str:
    s = mode.strip().lower()
    if "block" in s or "case 4" in s or "case4" in s or "1-pass" in s or "1pass" in s:
        return "Case 4 (Block 1-Pass)"
    if "global" in s or "case 3" in s or "case3" in s or "2-pass" in s or "2pass" in s:
        return "Case 3 (Global 2-Pass)"
    return mode.strip()


def plot_fig1_cases_comparison(rows: Optional[List[Dict[str, str]]], out_path: Path, dry_run: bool = False) -> bool:
    """Hình 1: So sánh tốc độ Nén & Giải mã (MiB/s) qua 5 cấu hình Case 1..Case 4."""
    if not rows:
        return False
    setup_matplotlib_style()

    d2_rows = match_dataset_rows(rows, "D2")
    d3_rows = match_dataset_rows(rows, "D3")
    panels: List[Tuple[str, List[Dict[str, str]]]] = []
    if d2_rows:
        panels.append(("Bộ dữ liệu D2 (Văn bản/Zipf — Đồng nhất)", d2_rows))
    if d3_rows:
        panels.append(("Bộ dữ liệu D3 (Hỗn hợp TAR — Không đồng nhất)", d3_rows))
    if not panels:
        unique_ds = list(dict.fromkeys(r["dataset"] for r in rows))[:2]
        for ds in unique_ds:
            panels.append((f"Bộ dữ liệu {ds}", [r for r in rows if r["dataset"] == ds]))

    case_order = ["Case 1", "Case 2A", "Case 2B", "Case 3", "Case 4"]
    fig, axes = plt.subplots(1, len(panels), figsize=(7.2 * len(panels), 5.6), squeeze=False)
    axes_list = axes[0]

    for ax, (title, ds_rows) in zip(axes_list, panels):
        by_case: Dict[str, Dict[str, str]] = {}
        for r in ds_rows:
            by_case[normalize_case_key(r["case_id"])] = r
        present_cases = [c for c in case_order if c in by_case]
        if not present_cases:
            present_cases = list(by_case.keys())

        comp_vals = [parse_float(by_case[c].get("comp_mib_s"), 0.0) or 0.0 for c in present_cases]
        dec_vals = [parse_float(by_case[c].get("dec_mib_s"), 0.0) or 0.0 for c in present_cases]

        x = np.arange(len(present_cases))
        w = 0.34
        b1 = ax.bar(x - w / 2 - 0.02, comp_vals, width=w, color=PALETTE["blue"], label="Tốc độ Nén (MiB/s)", zorder=3)
        b2 = ax.bar(x + w / 2 + 0.02, dec_vals, width=w, color=PALETTE["teal"], label="Tốc độ Giải mã (MiB/s)", zorder=3)

        ymax = max(comp_vals + dec_vals + [10.0])
        ax.set_ylim(0, ymax * 1.24)
        ax.set_xticks(x)
        ax.set_xticklabels(present_cases, fontweight="bold")
        ax.set_ylabel("Thông lượng (MiB/s)")
        ax.set_title(title, pad=10)
        ax.legend(loc="upper left")

        for bar, v in zip(b1, comp_vals):
            ax.text(
                bar.get_x() + bar.get_width() / 2, v + ymax * 0.02,
                f"{v:.1f}", ha="center", va="bottom", fontsize=8.2, fontweight="bold", color=PALETTE["navy"],
            )
        for bar, v in zip(b2, dec_vals):
            if v > 0.05:
                ax.text(
                    bar.get_x() + bar.get_width() / 2, v + ymax * 0.02,
                    f"{v:.1f}", ha="center", va="bottom", fontsize=8.2, fontweight="bold", color=PALETTE["teal"],
                )
            else:
                ax.text(
                    bar.get_x() + bar.get_width() * 0.56, ymax * 0.025,
                    "N/A", ha="center", va="bottom", fontsize=7.0,
                    color=PALETTE["crimson"], style="italic",
                )

    fig.suptitle(
        "So sánh Tốc độ Nén & Giải mã (.phuff) qua 5 Cấu hình Tiến hóa (Case 1 → Case 4)",
        fontsize=12.2, fontweight="bold", color=PALETTE["navy"], y=1.02,
    )
    fig.tight_layout()
    if not dry_run:
        out_path.parent.mkdir(parents=True, exist_ok=True)
        fig.savefig(out_path, dpi=300, bbox_inches="tight")
    plt.close(fig)
    return True


def compute_exp1_breakeven(rows: List[Dict[str, str]]) -> Optional[float]:
    """Nội suy log-log tìm ngưỡng |Sigma|* nơi Ostadzadeh OpenMP nhanh hơn Moffat tuần tự."""
    pts = []
    for r in rows:
        sig = parse_float(r.get("alphabet_size"))
        seq = parse_float(r.get("seq_moffat_us"))
        omp = parse_float(r.get("omp_ostadzadeh_us"))
        if sig and seq and omp and seq > 0 and omp > 0:
            pts.append((sig, seq, omp))
    pts.sort(key=lambda t: t[0])
    for i in range(len(pts) - 1):
        s0, q0, o0 = pts[i]
        s1, q1, o1 = pts[i + 1]
        d0 = math.log(o0 / q0)
        d1 = math.log(o1 / q1)
        if d0 > 0 and d1 <= 0:
            frac = d0 / (d0 - d1)
            return 2.0 ** (math.log2(s0) + frac * (math.log2(s1) - math.log2(s0)))
    return None


def compute_exp1_pq_breakeven(rows: List[Dict[str, str]]) -> Optional[float]:
    """Nội suy log-log tìm ngưỡng |Sigma| nơi Ostadzadeh OpenMP nhanh hơn Naive PQ."""
    pts = []
    for r in rows:
        sig = parse_float(r.get("alphabet_size"))
        pq = parse_float(r.get("naive_pq_us"))
        omp = parse_float(r.get("omp_ostadzadeh_us"))
        if sig and pq and omp and pq > 0 and omp > 0:
            pts.append((sig, pq, omp))
    pts.sort(key=lambda t: t[0])
    for i in range(len(pts) - 1):
        s0, q0, o0 = pts[i]
        s1, q1, o1 = pts[i + 1]
        d0 = math.log(o0 / q0)
        d1 = math.log(o1 / q1)
        if d0 > 0 and d1 <= 0:
            frac = d0 / (d0 - d1)
            return 2.0 ** (math.log2(s0) + frac * (math.log2(s1) - math.log2(s0)))
    return None


def plot_fig2_exp1_tree_breakeven(rows: Optional[List[Dict[str, str]]], out_path: Path, dry_run: bool = False) -> bool:
    """Hình 2: Đường cong log-log thời gian dựng cây theo kích thước bảng chữ cái |Sigma|."""
    if not rows:
        return False
    setup_matplotlib_style()

    parsed = []
    threads_lbl = "OpenMP"
    for r in rows:
        sig = parse_int(r.get("alphabet_size"))
        th = parse_int(r.get("threads"))
        pq = parse_float(r.get("naive_pq_us"))
        seq = parse_float(r.get("seq_moffat_us"))
        omp = parse_float(r.get("omp_ostadzadeh_us"))
        if sig and pq and seq and omp:
            parsed.append((sig, pq, seq, omp))
            if th:
                threads_lbl = f"{th}T"
    parsed.sort(key=lambda x: x[0])
    if not parsed:
        return False

    sigs = np.array([p[0] for p in parsed], dtype=float)
    pq_us = np.array([p[1] for p in parsed], dtype=float)
    seq_us = np.array([p[2] for p in parsed], dtype=float)
    omp_us = np.array([p[3] for p in parsed], dtype=float)

    fig, ax = plt.subplots(figsize=(9.5, 5.8))
    ax.axvspan(sigs.min() * 0.75, 256.0 * 1.18, color=PALETTE["light_red"], alpha=0.55,
               label="Vùng bảng chữ cái nhỏ (|Σ| ≤ 256): Chi phí đồng bộ hóa lớn hơn tính toán")

    ax.loglog(sigs, pq_us, marker="s", lw=2.0, markersize=6, color=PALETTE["amber"],
              label="Naive Priority Queue (Min-Heap tuần tự)")
    ax.loglog(sigs, seq_us, marker="o", lw=2.3, markersize=6.5, color=PALETTE["teal"],
              label="Seq Moffat–Katajainen (1995) — Tuần tự tại chỗ")
    ax.loglog(sigs, omp_us, marker="^", lw=2.3, markersize=7, color=PALETTE["crimson"],
              label=f"OpenMP Ostadzadeh (2007) ({threads_lbl})")

    idx_256 = int(np.argmin(np.abs(sigs - 256)))
    if abs(sigs[idx_256] - 256) < 32:
        ratio_256 = omp_us[idx_256] / seq_us[idx_256]
        ax.scatter([sigs[idx_256], sigs[idx_256]], [seq_us[idx_256], omp_us[idx_256]],
                   color=PALETTE["navy"], s=55, zorder=6)
        ax.annotate(
            f"|Σ| = {int(sigs[idx_256])}:\nOstadzadeh chậm hơn\n{ratio_256:,.1f}× ({omp_us[idx_256]:,.0f} vs {seq_us[idx_256]:,.1f} µs)",
            xy=(sigs[idx_256], omp_us[idx_256]),
            xytext=(sigs[idx_256] * 1.8, omp_us[idx_256] * 4.5),
            fontsize=8.3, fontweight="bold", color=PALETTE["crimson"],
            bbox=dict(boxstyle="round,pad=0.35", fc="white", ec=PALETTE["crimson"], alpha=0.96),
            arrowprops=dict(arrowstyle="->", color=PALETTE["crimson"], lw=1.3),
        )

    be = compute_exp1_breakeven(rows)
    if be is not None:
        be_y = float(np.interp(math.log2(be), np.log2(sigs), seq_us))
        ax.axvline(be, color=PALETTE["navy"], linestyle=":", lw=1.4)
        ax.scatter([be], [be_y], color=PALETTE["navy"], s=80, marker="*", zorder=7)
        ax.annotate(
            f"Điểm hòa vốn (Break-even)\n|Σ|* ≈ {be:,.0f} ký hiệu",
            xy=(be, be_y),
            xytext=(be * 0.14, be_y * 0.05),
            fontsize=8.5, fontweight="bold", color=PALETTE["navy"],
            bbox=dict(boxstyle="round,pad=0.35", fc="#EFF6FF", ec=PALETTE["navy"], alpha=0.96),
            arrowprops=dict(arrowstyle="->", color=PALETTE["navy"], lw=1.3),
        )
    else:
        be_pq = compute_exp1_pq_breakeven(rows)
        if be_pq is not None:
            be_y = float(np.interp(math.log2(be_pq), np.log2(sigs), pq_us))
            ax.axvline(be_pq, color=PALETTE["navy"], linestyle=":", lw=1.4)
            ax.scatter([be_pq], [be_y], color=PALETTE["navy"], s=80, marker="*", zorder=7)
            ax.annotate(
                f"Vượt Naive PQ tại\n|Σ| ≈ {be_pq:,.0f} ký hiệu\n(vs Moffat: >{int(sigs.max())//1024}K)",
                xy=(be_pq, be_y),
                xytext=(be_pq * 0.08, be_y * 0.12),
                fontsize=8.3, fontweight="bold", color=PALETTE["navy"],
                bbox=dict(boxstyle="round,pad=0.35", fc="#EFF6FF", ec=PALETTE["navy"], alpha=0.96),
                arrowprops=dict(arrowstyle="->", color=PALETTE["navy"], lw=1.3),
            )

    ax.set_xscale("log", base=2)
    ax.set_ylim(top=max(pq_us.max(), omp_us.max()) * 2.4)
    ax.set_xticks(sigs)
    ax.set_xticklabels([f"{int(s):,}" if s < 1024 else f"{int(s)//1024}K" for s in sigs])
    ax.set_xlabel("Kích thước bảng chữ cái |Σ| (thang log2)")
    ax.set_ylabel("Thời gian dựng cây (µs, thang log10)")
    ax.set_title(
        "Thực nghiệm 1: Thời gian Dựng cây Tuần tự vs Song song OpenMP theo Kích thước |Σ|",
        pad=12, color=PALETTE["navy"],
    )
    ax.legend(loc="lower right")
    fig.tight_layout()
    if not dry_run:
        out_path.parent.mkdir(parents=True, exist_ok=True)
        fig.savefig(out_path, dpi=300, bbox_inches="tight")
    plt.close(fig)
    return True


def plot_fig3_exp2_two_level_lut(rows: Optional[List[Dict[str, str]]], out_path: Path, dry_run: bool = False) -> bool:
    """Hình 3: (Trái) Tốc độ giải mã qua 4 bộ giải mã trên D2 & D4; (Phải) L1 Hit % và LUT Size theo K1."""
    if not rows:
        return False
    setup_matplotlib_style()

    fig, (axL, axR) = plt.subplots(1, 2, figsize=(13.8, 5.6))

    dec_order = ["Pointer Tree", "Canonical Scan", "1-Level LUT", "2-Level LUT"]
    d2 = match_dataset_rows(rows, "D2")
    d4 = match_dataset_rows(rows, "D4")

    def extract_dec_speed(sub_rows: List[Dict[str, str]]) -> Dict[str, float]:
        best: Dict[str, Tuple[int, float]] = {}
        for r in sub_rows:
            dk = normalize_decoder_key(r["decoder_name"])
            k1 = parse_int(r.get("k1_bits"), 0) or 0
            sp = parse_float(r.get("decode_mib_s"), 0.0) or 0.0
            if dk not in best or (dk == "2-Level LUT" and k1 == 10):
                best[dk] = (k1, sp)
        return {k: v[1] for k, v in best.items()}

    sp_d2 = extract_dec_speed(d2) if d2 else {}
    sp_d4 = extract_dec_speed(d4) if d4 else {}
    if not sp_d2 and not sp_d4:
        first_ds = rows[0]["dataset"]
        sp_d2 = extract_dec_speed([r for r in rows if r["dataset"] == first_ds])

    present_decs = [d for d in dec_order if (d in sp_d2 or d in sp_d4)]
    ymax = 10.0
    if present_decs:
        x = np.arange(len(present_decs))
        if sp_d2 and sp_d4:
            w = 0.36
            v2 = [sp_d2.get(d, 0.0) for d in present_decs]
            v4 = [sp_d4.get(d, 0.0) for d in present_decs]
            b2 = axL.bar(x - w / 2, v2, width=w, color=PALETTE["blue"], label="D2 (Zipf tự nhiên)", zorder=3)
            b4 = axL.bar(x + w / 2, v4, width=w, color=PALETTE["teal"], label="D4 (Lệch nhị phân — Lmax cao)", zorder=3)
            ymax = max(v2 + v4 + [10.0])
            for b, v in list(zip(b2, v2)) + list(zip(b4, v4)):
                axL.text(b.get_x() + b.get_width() / 2, v + ymax * 0.02, f"{v:.0f}",
                         ha="center", va="bottom", fontsize=8.0, fontweight="bold")
        else:
            vals = [(sp_d2 or sp_d4).get(d, 0.0) for d in present_decs]
            b = axL.bar(x, vals, width=0.5, color=PALETTE["teal"], zorder=3)
            ymax = max(vals + [10.0])
            for bar, v in zip(b, vals):
                axL.text(bar.get_x() + bar.get_width() / 2, v + ymax * 0.02, f"{v:.0f}",
                         ha="center", va="bottom", fontsize=8.2, fontweight="bold")
        axL.set_ylim(0, ymax * 1.2)
        axL.set_xticks(x)
        short_lbls = [
            "Pointer\nTree" if d == "Pointer Tree" else
            "Canonical\nScan" if d == "Canonical Scan" else
            "1-Level\nLUT" if d == "1-Level LUT" else
            "2-Level LUT\n(K1=10)"
            for d in present_decs
        ]
        axL.set_xticklabels(short_lbls, fontweight="bold")
    axL.set_ylabel("Tốc độ Giải mã (MiB/s)")
    axL.set_title("(a) Thông lượng Giải mã qua 4 Kiến trúc Bộ giải mã", color=PALETTE["navy"], pad=10)
    if sp_d2 and sp_d4:
        axL.legend(loc="upper left")

    two_lvl_rows = [
        r for r in rows
        if normalize_decoder_key(r["decoder_name"]) == "2-Level LUT"
        and (parse_int(r.get("k1_bits"), 0) or 0) > 0
    ]
    d4_sweep = match_dataset_rows(two_lvl_rows, "D4")
    d2_sweep = match_dataset_rows(two_lvl_rows, "D2")
    sweep_rows = d4_sweep if len({r["k1_bits"] for r in d4_sweep}) >= 2 else d2_sweep
    if len({r["k1_bits"] for r in sweep_rows}) < 2:
        sweep_rows = two_lvl_rows

    by_k1: Dict[int, Dict[str, float]] = {}
    for r in sweep_rows:
        k1 = parse_int(r.get("k1_bits"))
        hit = parse_float(r.get("l1_hit_pct"))
        lut = parse_float(r.get("lut_kb"))
        if k1 is not None and hit is not None and lut is not None:
            by_k1[k1] = {"hit": hit, "lut": lut}

    if by_k1:
        ks = sorted(by_k1.keys())
        hits = [by_k1[k]["hit"] for k in ks]
        luts = [by_k1[k]["lut"] for k in ks]

        ln1 = axR.plot(ks, hits, marker="o", lw=2.3, color=PALETTE["teal"], label="Tỷ lệ trúng L1 (L1 Hit %)")
        axR.set_xticks(ks)
        axR.set_xlabel("Số bit bảng lớp 1 (K1)")
        axR.set_ylabel("Tỷ lệ trúng L1 (%)", color=PALETTE["teal"])
        axR.tick_params(axis="y", labelcolor=PALETTE["teal"])
        min_hit = min(hits)
        span = max(0.45, 100.0 - min_hit)
        axR.set_ylim(max(0.0, min_hit - span * 0.65), min(102.0, 100.0 + span * 0.45))

        axR2 = axR.twinx()
        axR2.spines["top"].set_visible(False)
        axR2.grid(False)
        ln2 = axR2.plot(ks, luts, marker="s", lw=2.0, linestyle="--", color=PALETTE["amber"], label="Tổng kích thước LUT (KB)")
        axR2.set_ylabel("Kích thước LUT (KB)", color=PALETTE["amber"])
        axR2.tick_params(axis="y", labelcolor=PALETTE["amber"])
        axR2.set_ylim(0, max(luts) * 1.25)

        if 10 in by_k1:
            axR.axvline(10, color=PALETTE["navy"], linestyle=":", lw=1.4)
            axR.annotate(
                f"Điểm tối ưu K1=10\nL1 Hit = {by_k1[10]['hit']:.2f}%\nLUT = {by_k1[10]['lut']:.2f} KB",
                xy=(10, by_k1[10]["hit"]),
                xycoords="data",
                xytext=(0.13, 0.28),
                textcoords="axes fraction",
                fontsize=8.2, fontweight="bold", color=PALETTE["navy"],
                bbox=dict(boxstyle="round,pad=0.3", fc="#EFF6FF", ec=PALETTE["navy"], alpha=0.95),
                arrowprops=dict(arrowstyle="->", color=PALETTE["navy"], lw=1.2),
            )

        lines = ln1 + ln2
        labels = [l.get_label() for l in lines]
        axR.legend(lines, labels, loc="upper left")

    axR.set_title("(b) Đánh đổi L1 Hit % vs Kích thước LUT theo K1 (2-Level LUT)", color=PALETTE["navy"], pad=10)
    fig.suptitle(
        "Thực nghiệm 2: Hiệu quả Giải mã Bảng tra Canonical 2 lớp & Độ nhạy Tham số K1",
        fontsize=12.5, fontweight="bold", color=PALETTE["navy"], y=1.02,
    )
    fig.tight_layout()
    if not dry_run:
        out_path.parent.mkdir(parents=True, exist_ok=True)
        fig.savefig(out_path, dpi=300, bbox_inches="tight")
    plt.close(fig)
    return True


def plot_fig4_exp3_strong_scaling(
    scaling_rows: Optional[List[Dict[str, str]]],
    overhead_rows: Optional[List[Dict[str, str]]],
    out_path: Path,
    dry_run: bool = False,
) -> bool:
    """Hình 4: (Trái) Strong Scaling 1..T luồng; (Phải) Framing Overhead (%) theo BlockSize."""
    if not scaling_rows and not overhead_rows:
        return False
    setup_matplotlib_style()
    fig, (axL, axR) = plt.subplots(1, 2, figsize=(13.8, 5.6))

    if scaling_rows:
        modes: Dict[str, List[Tuple[int, float, float]]] = {}
        all_t = set()
        for r in scaling_rows:
            m = normalize_mode_key(r["mode"])
            th = parse_int(r.get("threads"))
            sc = parse_float(r.get("speedup_comp_vs_t1"))
            sd = parse_float(r.get("speedup_dec_vs_t1"))
            if th and sc is not None and sd is not None:
                modes.setdefault(m, []).append((th, sc, sd))
                all_t.add(th)
        ts_sorted = sorted(all_t)
        if ts_sorted:
            axL.plot(ts_sorted, ts_sorted, linestyle="--", color="#64748B", lw=1.4, label="Tăng tốc lý tưởng (y = T)")

        style_map = {
            "Case 3 (Global 2-Pass)": (PALETTE["blue"], "o", "-"),
            "Case 4 (Block 1-Pass)": (PALETTE["teal"], "^", "-"),
        }
        for m, pts in modes.items():
            pts.sort(key=lambda x: x[0])
            xs = [p[0] for p in pts]
            yc = [p[1] for p in pts]
            yd = [p[2] for p in pts]
            col, mk, _ = style_map.get(m, (PALETTE["purple"], "s", "-"))
            axL.plot(xs, yc, marker=mk, lw=2.2, color=col, label=f"{m} — Nén")
            axL.plot(xs, yd, marker="D", lw=2.0, linestyle="-.", color=col, alpha=0.82, label=f"{m} — Giải mã")

        if ts_sorted:
            axL.set_xticks(ts_sorted)
            axL.set_xlim(min(ts_sorted) - 0.3, max(ts_sorted) + 0.6)
            axL.set_ylim(0, max(ts_sorted) * 1.05)
        axL.set_xlabel("Số luồng OpenMP (T)")
        axL.set_ylabel("Hệ số tăng tốc so với T = 1 (×)")
        axL.set_title("(a) Khả năng Mở rộng Mạnh (Strong Scaling)", color=PALETTE["navy"], pad=10)
        axL.legend(loc="upper left", fontsize=8.2)

    if overhead_rows:
        pts = []
        for r in overhead_rows:
            bk = parse_int(r.get("block_kb"))
            oh = parse_float(r.get("overhead_pct"))
            rt = parse_float(r.get("ratio_pct"))
            if bk and oh is not None:
                pts.append((bk, oh, rt))
        pts.sort(key=lambda x: x[0])
        if pts:
            bks = np.array([p[0] for p in pts], dtype=float)
            ohs = np.array([p[1] for p in pts], dtype=float)
            axR.plot(bks, ohs, marker="o", lw=2.3, markersize=6.5, color=PALETTE["crimson"], label="Chi phí phụ trợ Overhead (%)")
            axR.fill_between(bks, ohs, alpha=0.14, color=PALETTE["crimson"])
            axR.set_xscale("log", base=2)
            axR.set_xticks(bks)
            axR.set_xticklabels([fmt_block_kb(int(b)) for b in bks], rotation=20)
            axR.set_xlabel("Kích thước Khối BlockSize (thang log2)")
            axR.set_ylabel("Chi phí phụ trợ khung khối Overhead (%)")
            if 256 in [int(b) for b in bks]:
                idx = [int(b) for b in bks].index(256)
                axR.axvline(256, color=PALETTE["teal"], linestyle=":", lw=1.4)
                axR.annotate(
                    f"Mặc định 256 KB\nOverhead = {ohs[idx]:.4f}%",
                    xy=(256, ohs[idx]),
                    xytext=(256 * 0.45, max(ohs) * 0.45 if max(ohs) > ohs[idx] * 2 else ohs[idx] + 0.05),
                    fontsize=8.3, fontweight="bold", color=PALETTE["navy"],
                    bbox=dict(boxstyle="round,pad=0.3", fc="#EFF6FF", ec=PALETTE["teal"], alpha=0.95),
                    arrowprops=dict(arrowstyle="->", color=PALETTE["teal"], lw=1.2),
                )
            axR.legend(loc="upper right")
        axR.set_title("(b) Chi phí Khung khối (Offset Index + Padding) theo BlockSize", color=PALETTE["navy"], pad=10)

    fig.suptitle(
        "Thực nghiệm 3: Đánh giá Khả năng Mở rộng Đa luồng & Chi phí Phân mảnh Khối",
        fontsize=12.5, fontweight="bold", color=PALETTE["navy"], y=1.02,
    )
    fig.tight_layout()
    if not dry_run:
        out_path.parent.mkdir(parents=True, exist_ok=True)
        fig.savefig(out_path, dpi=300, bbox_inches="tight")
    plt.close(fig)
    return True


def plot_fig5_exp4_global_vs_block(rows: Optional[List[Dict[str, str]]], out_path: Path, dry_run: bool = False) -> bool:
    """Hình 5: Lưới 2x2 so sánh Case 3 (Global 2-Pass) vs Case 4 (Block 1-Pass) trên D2 & D3."""
    if not rows:
        return False
    setup_matplotlib_style()

    d2 = match_dataset_rows(rows, "D2")
    d3 = match_dataset_rows(rows, "D3")
    if not d2 or not d3:
        unique_ds = list(dict.fromkeys(r["dataset"] for r in rows))
        d2 = [r for r in rows if r["dataset"] == unique_ds[0]] if unique_ds else []
        d3 = [r for r in rows if r["dataset"] == unique_ds[1]] if len(unique_ds) > 1 else d2

    fig, axes = plt.subplots(2, 2, figsize=(13.6, 9.2))
    datasets_info = [
        (0, "D2 — Dữ liệu Đồng nhất (Zipf tự nhiên)", d2),
        (1, "D3 — Dữ liệu Không đồng nhất (Hỗn hợp TAR)", d3),
    ]

    for col_idx, ds_title, sub_rows in datasets_info:
        ax_ratio = axes[0, col_idx]
        ax_thr = axes[1, col_idx]

        by_mode: Dict[str, List[Tuple[int, float, float, float]]] = {}
        bks_all = set()
        for r in sub_rows:
            mk = normalize_mode_key(r["mode"])
            bk = parse_int(r.get("block_kb"))
            rt = parse_float(r.get("ratio_pct"))
            cm = parse_float(r.get("comp_mib_s"))
            dm = parse_float(r.get("dec_mib_s"))
            if bk and rt is not None and cm is not None and dm is not None:
                by_mode.setdefault(mk, []).append((bk, rt, cm, dm))
                bks_all.add(bk)
        bks_sorted = sorted(bks_all)

        for mk, pts in by_mode.items():
            pts.sort(key=lambda x: x[0])
            xs = [p[0] for p in pts]
            ratios = [p[1] for p in pts]
            comps = [p[2] for p in pts]
            decs = [p[3] for p in pts]
            col = PALETTE["blue"] if "Case 3" in mk else PALETTE["teal"]
            marker = "o" if "Case 3" in mk else "^"

            ax_ratio.plot(xs, ratios, marker=marker, lw=2.3, color=col, label=mk)
            ax_thr.plot(xs, comps, marker=marker, lw=2.2, color=col, label=f"{mk} (Nén)")
            ax_thr.plot(xs, decs, marker="s", lw=1.9, linestyle="--", color=col, alpha=0.8, label=f"{mk} (Giải mã)")

        for ax in (ax_ratio, ax_thr):
            if bks_sorted:
                ax.set_xscale("log", base=2)
                ax.set_xticks(bks_sorted)
                ax.set_xticklabels([fmt_block_kb(b) for b in bks_sorted])
        ax_ratio.set_ylabel("Tỉ lệ kích thước sau nén (%) ↓ tốt hơn")
        ax_ratio.set_title(f"Tỉ lệ Nén: {ds_title}", color=PALETTE["navy"], pad=8)
        ax_ratio.margins(y=0.14)
        ax_ratio.legend(loc="best")

        ax_thr.set_xlabel("Kích thước Khối BlockSize (thang log2)")
        ax_thr.set_ylabel("Thông lượng (MiB/s) ↑ tốt hơn")
        ax_thr.set_title(f"Tốc độ Nén & Giải mã: {ds_title}", color=PALETTE["navy"], pad=8)
        ax_thr.margins(y=0.14)
        ax_thr.legend(loc="best", fontsize=8.0)

    fig.suptitle(
        "Thực nghiệm 4: Đánh đổi 1 Cây Toàn Cục (2-Pass) vs 1 Cây Mỗi Khối (1-Pass L2-Cache)",
        fontsize=12.8, fontweight="bold", color=PALETTE["navy"], y=1.01,
    )
    fig.tight_layout()
    if not dry_run:
        out_path.parent.mkdir(parents=True, exist_ok=True)
        fig.savefig(out_path, dpi=300, bbox_inches="tight")
    plt.close(fig)
    return True


def plot_fig6_exp5_huffman_vs_tans(rows: Optional[List[Dict[str, str]]], out_path: Path, dry_run: bool = False) -> bool:
    """Hình 6: Bits/symbol theo p0 — Sàn 1.0 bit/ký hiệu của Huffman vs 4-State Interleaved tANS."""
    if not rows:
        return False
    setup_matplotlib_style()

    pts = []
    for r in rows:
        p0 = parse_float(r.get("p0"))
        ent = parse_float(r.get("entropy_bpb"))
        hb = parse_float(r.get("huff_bpb"))
        tb = parse_float(r.get("tans_bpb"))
        te = parse_float(r.get("tans_enc_mib_s"))
        td = parse_float(r.get("tans_dec_mib_s"))
        if p0 is not None and ent is not None and hb is not None and tb is not None:
            pts.append((p0, ent, hb, tb, te or 0.0, td or 0.0))
    pts.sort(key=lambda x: x[0])
    if not pts:
        return False

    p0s = np.array([p[0] for p in pts])
    ent = np.array([p[1] for p in pts])
    huff = np.array([p[2] for p in pts])
    tans = np.array([p[3] for p in pts])

    fig, ax = plt.subplots(figsize=(9.8, 5.8))
    ax.axhline(1.0, color=PALETTE["crimson"], linestyle=":", lw=1.6,
               label="Giới hạn sàn lý thuyết Huffman (1.0 bit/ký hiệu)")
    ax.plot(p0s, ent, linestyle="--", color="#334155", lw=2.0, label="Giới hạn Entropy Shannon H(X)")
    ax.plot(p0s, huff, marker="o", lw=2.3, color=PALETTE["crimson"], label="Huffman Song Song (bpb)")
    ax.plot(p0s, tans, marker="^", lw=2.4, color=PALETTE["teal"], label="4-State Interleaved tANS / FSE (bpb)")

    ax.fill_between(p0s, tans, huff, where=(huff > tans), color=PALETTE["light_red"], alpha=0.45,
                    label="Khoảng dư thừa bị Huffman lãng phí (vượt Entropy)")

    p_max = p0s[-1]
    h_max = huff[-1]
    t_max = tans[-1]
    e_max = ent[-1]
    ratio_save = (1.0 - t_max / h_max) * 100.0 if h_max > 0 else 0.0
    tans_dec_avg = float(np.mean([p[5] for p in pts if p[5] > 0])) if any(p[5] > 0 for p in pts) else 0.0
    note_txt = (
        f"Tại p0 = {p_max:.2f}:\n"
        f"• Entropy H(X) = {e_max:.3f} bpb\n"
        f"• Huffman      = {h_max:.3f} bpb\n"
        f"• 4-State tANS = {t_max:.3f} bpb\n"
        f"→ tANS nén gọn hơn {ratio_save:.1f}%!"
    )
    if tans_dec_avg > 0:
        note_txt += f"\n(Tốc độ giải mã tANS TB: {tans_dec_avg:.0f} MiB/s)"

    ax.annotate(
        note_txt,
        xy=(p_max, t_max),
        xycoords="data",
        xytext=(0.60, 0.67),
        textcoords="axes fraction",
        fontsize=8.5, fontweight="bold", color=PALETTE["navy"],
        bbox=dict(boxstyle="round,pad=0.4", fc="#F0FDFA", ec=PALETTE["teal"], alpha=0.96),
        arrowprops=dict(arrowstyle="->", color=PALETTE["teal"], lw=1.4),
    )

    ax.set_xlabel("Xác suất ký hiệu trội p0 (nguồn nhị phân thiên lệch)")
    ax.set_ylabel("Số bit trung bình trên mỗi ký hiệu (bits/symbol)")
    ax.set_ylim(0, max(huff.max(), ent.max()) * 1.15)
    ax.set_xlim(max(0.0, p0s.min() - 0.02), min(1.01, p0s.max() + 0.02))
    ax.set_title(
        "Thực nghiệm 5: Sàn 1.0 bit/ký hiệu của Huffman & Khả năng Vượt ngưỡng của 4-State Interleaved tANS",
        pad=12, color=PALETTE["navy"],
    )
    ax.legend(loc="lower left")
    fig.tight_layout()
    if not dry_run:
        out_path.parent.mkdir(parents=True, exist_ok=True)
        fig.savefig(out_path, dpi=300, bbox_inches="tight")
    plt.close(fig)
    return True


def generate_experiment_charts(
    results_dir: Path,
    fig_dir: Path,
    skip_missing: bool = False,
) -> Dict[str, Optional[Path]]:
    """Vẽ 6 biểu đồ thực nghiệm (fig1..fig6) ở 300 DPI vào fig_dir."""
    tables, warnings = load_all_csvs(results_dir, skip_missing=skip_missing)
    for w in warnings:
        print(f"[WARN] {w}", file=sys.stderr)

    specs = [
        ("fig1", fig_dir / "fig1_cases_comparison.png",
         lambda p: plot_fig1_cases_comparison(tables["cases_results.csv"], p)),
        ("fig2", fig_dir / "fig2_exp1_tree_breakeven.png",
         lambda p: plot_fig2_exp1_tree_breakeven(tables["exp1_tree_breakeven.csv"], p)),
        ("fig3", fig_dir / "fig3_exp2_two_level_lut.png",
         lambda p: plot_fig3_exp2_two_level_lut(tables["exp2_lut_two_level.csv"], p)),
        ("fig4", fig_dir / "fig4_exp3_strong_scaling.png",
         lambda p: plot_fig4_exp3_strong_scaling(tables["exp3_scaling.csv"], tables["exp3_overhead.csv"], p)),
        ("fig5", fig_dir / "fig5_exp4_global_vs_block.png",
         lambda p: plot_fig5_exp4_global_vs_block(tables["exp4_global_vs_block.csv"], p)),
        ("fig6", fig_dir / "fig6_exp5_huffman_vs_tans.png",
         lambda p: plot_fig6_exp5_huffman_vs_tans(tables["exp5_huffman_vs_tans.csv"], p)),
    ]

    out: Dict[str, Optional[Path]] = {}
    for key, path, fn in specs:
        ok = fn(path)
        out[key] = path if ok else None
    return out


def main() -> int:
    script_dir = Path(__file__).resolve().parent
    project_root = script_dir.parent
    parser = argparse.ArgumentParser(
        description="Vẽ 6 biểu đồ thực nghiệm (300 DPI) từ các bảng CSV kết quả."
    )
    parser.add_argument("--results-dir", type=Path, default=project_root / "results")
    parser.add_argument("--fig-dir", type=Path, default=project_root / "report" / "figures")
    parser.add_argument("--skip-missing", action="store_true")
    args = parser.parse_args()

    figs = generate_experiment_charts(args.results_dir, args.fig_dir, skip_missing=args.skip_missing)
    created = [str(p) for p in figs.values() if p is not None]
    print(f"[CHARTS OK] Đã tạo {len(created)}/6 biểu đồ tại '{args.fig_dir}'.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
