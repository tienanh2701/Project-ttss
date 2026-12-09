# Quy trình Làm việc Nhóm & Lộ trình Đẩy Git (Hướng 1A — 3 Thành viên)

Tài liệu này quy định phân công công việc cho 3 thành viên theo kiến trúc **Hướng 1A (Chia khối + 1 Cây chung — Case 3)**, không trùng tệp và không xung đột merge.

---

## 1. Sơ đồ Phụ thuộc Mô-đun (Không xung đột)

```text
Tầng 0 (Trưởng nhóm khởi tạo trên main):
    .gitignore, README.md, TEAM_WORKFLOW.md, include/common.hpp, include/format_phuff.hpp
                                      │
          ┌───────────────────────────┼───────────────────────────┐
          ▼                           ▼                           ▼
   [TV 1 — Trưởng nhóm]          [Nhánh TV 2]                [Nhánh TV 3]
   feature/core-encoder-test     feature/tree-decoder-slides feature/datasets-charts-report
   - include/histogram.hpp       - include/tree_builder.hpp  - tools/gen_datasets.cpp
   - include/encoder.hpp         - include/canonical_lut.hpp - results/*.csv, *.md
   - cases/case3, bench_cases    - include/decoder.hpp       - report/figures/*.png (3 hình)
   - tests/test_correctness.cpp  - cases/case1, case2a, 2b   - scripts/generate_charts.py
   - experiments/exp3            - experiments/exp1          - scripts/build_report_docx.py
   - scripts/run_all_benchmarks  - scripts/build_slides_*    - report/Bao_Cao_*.docx, .pdf
                                 - slides/*.pptx, MO_TA_*.md
```

---

## 2. Phân công Chi tiết cho 3 Thành viên

### Thành viên 1 (Trưởng nhóm — đã merge về `main`)
- **Phụ trách:** Khung `.phuff` & hàm nền (`common.hpp`, `format_phuff.hpp`), Pha 1 (`histogram.hpp` chống False Sharing), Pha 3 (`encoder.hpp`, `case3_par_global_tree.cpp`, `bench_cases.cpp`), Bộ kiểm thử toàn vẹn CRC32 (`tests/test_correctness.cpp`), Thực nghiệm Strong Scaling (`experiments/exp3_scaling_offset_cost.cpp`), kịch bản chạy chuẩn (`scripts/run_all_benchmarks.ps1`).
- **Điều phối:** Review và merge Pull Request của TV2 và TV3 về `main`.

### Thành viên 2 (`feature/tree-decoder-slides`)
- **Phụ trách:** Pha 2 (`tree_builder.hpp` + `exp1_tree_breakeven.cpp`), Pha 4 (`canonical_lut.hpp`, `decoder.hpp`), các bản nền (`case1`, `case2a`, `case2b`), bộ Slide trực quan 15 trang (`scripts/build_slides_visual_pptx.py`, `slides/*.pptx`) và tài liệu mô tả từng slide (`slides/MO_TA_SLIDES_VA_KICH_BAN_THUYET_TRINH.md`).

### Thành viên 3 (`feature/datasets-charts-report`)
- **Phụ trách:** Bộ sinh dữ liệu chuẩn hóa `D1–D4` (`tools/gen_datasets.cpp`), bảng kết quả (`results/`), 3 biểu đồ 300 DPI (`report/figures/`: `fig1`, `fig2`, `fig4`), mã nguồn dựng biểu đồ & báo cáo (`scripts/generate_charts.py`, `scripts/build_report_docx.py`), và Báo cáo cuối kỳ (`.docx`, `.pdf`).

---

## 3. Thứ tự Merge Pull Request về `main`
1. **TV 1 (Trưởng nhóm)** → Đã merge phần lõi Hướng 1A lên `main`.
2. **TV 2 (`feature/tree-decoder-slides`)** → Kéo `main` mới nhất, đẩy nhánh và mở PR để Trưởng nhóm duyệt & merge.
3. **TV 3 (`feature/datasets-charts-report`)** → Kéo `main` mới nhất, đẩy nhánh và mở PR để chốt bản cuối.
