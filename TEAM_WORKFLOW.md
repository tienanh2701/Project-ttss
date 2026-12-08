# Quy trình Làm việc Nhóm & Lộ trình Đẩy Git (Bản Cốt lõi — 3 Thành viên)

Tài liệu này dùng để **Trưởng nhóm** điều phối 3 thành viên đẩy mã nguồn, slide và báo cáo dần lên GitHub theo từng nhánh độc lập, **không trùng tệp và không xung đột merge**.

---

## 1. Sơ đồ Phụ thuộc Mô-đun (Không xung đột)

```text
Tầng 0 (Trưởng nhóm đẩy trước lên main):
    .gitignore, README.md, TEAM_WORKFLOW.md, include/common.hpp, include/format_phuff.hpp
                                      │
          ┌───────────────────────────┼───────────────────────────┐
          ▼                           ▼                           ▼
   [Nhánh TV 1 — Trưởng nhóm]    [Nhánh TV 2]                [Nhánh TV 3]
   feature/core-encoder-test     feature/tree-decoder-slides feature/datasets-charts-report
   - include/histogram.hpp       - include/tree_builder.hpp  - tools/gen_datasets.cpp
   - include/encoder.hpp         - include/canonical_lut.hpp - results/*.csv, *.md
   - cases/case3, case4, bench   - include/decoder.hpp       - report/figures/*.png
   - tests/test_correctness.cpp  - cases/case1, case2a, 2b   - scripts/generate_charts.py
   - experiments/exp3, exp4      - experiments/exp1          - scripts/build_report_docx.py
   - scripts/run_all_benchmarks  - scripts/build_slides_*    - report/Bao_Cao_*.docx, .pdf
                                 - slides/*.pptx, MO_TA_*.md
```

---

## 2. Phân công Chi tiết & Lộ trình Commit đẩy dần lên Git

### Bước 0 — Trưởng nhóm khởi tạo kho chung (`main`)
- Đẩy các tệp nền tảng: `.gitignore`, `README.md`, `TEAM_WORKFLOW.md`, `include/common.hpp`, `include/format_phuff.hpp`.
- Sau bước này, cả 3 thành viên cùng `git pull` và tách nhánh riêng để làm song song.

### Thành viên 1 (Trưởng nhóm — `feature/core-encoder-test`)
- **Phụ trách:** Pha 1 (Đếm tần suất chống False Sharing), Pha 3 (Nén song song `.phuff` + Prefix Sum), Bộ kiểm thử toàn vẹn CRC32, Thực nghiệm Strong Scaling (Exp 3) & So sánh Case 3 vs Case 4 (Exp 4), duyệt & merge PR.
- **Lộ trình 3 commit:**
  1. `feat(histogram): parallel frequency counter with 64B cache-line padding`
  2. `feat(encoder): parallel block encoder for Case 3 and Case 4`
  3. `test(core): add CRC32 integrity suite and scaling experiments (Exp 3, Exp 4)`

### Thành viên 2 (`feature/tree-decoder-slides`)
- **Phụ trách:** Pha 2 (Dựng cây tuần tự vs OpenMP + Exp 1), Pha 4 (Giải mã song song Canonical + LUT), các bản nền Case 1/2A/2B, **và toàn bộ bộ Slide thuyết trình trực quan + tài liệu mô tả slides**.
- **Lộ trình 4 commit:**
  1. `feat(tree): implement sequential and OpenMP Huffman tree builders + Exp 1`
  2. `feat(decoder): canonical lookup table and parallel block decoder`
  3. `feat(cases): add baseline Case 1, Case 2A and Case 2B`
  4. `docs(slides): add visual PCAM slides generator, PPTX deck and speaker notes`

### Thành viên 3 (`feature/datasets-charts-report`)
- **Phụ trách:** Bộ sinh dữ liệu chuẩn hóa `D1–D4`, tổng hợp bảng kết quả & biểu đồ 300 DPI, **và biên soạn hoàn chỉnh Báo cáo cuối kỳ (`.docx`, `.pdf` kèm mã nguồn dựng biểu đồ & báo cáo)**.
- **Lộ trình 4 commit:**
  1. `feat(tools): add deterministic benchmark dataset generator (D1-D4)`
  2. `docs(results): add benchmark tables and 300-DPI figures`
  3. `feat(scripts): add chart and DOCX report generator scripts`
  4. `docs(report): add final project report (.docx and .pdf)`

---

## 3. Thứ tự Merge Pull Request về `main`
1. **PR #1 (TV 2 — `feature/tree-decoder-slides`)** → merge vào `main` trước (vì `encoder.hpp` và `tests` dùng `tree_builder.hpp`, `canonical_lut.hpp`, `decoder.hpp`).
2. **PR #2 (TV 1 — `feature/core-encoder-test`)** → rebase theo `main`, chạy `test_correctness.exe` PASS 100%, rồi merge vào `main`.
3. **PR #3 (TV 3 — `feature/datasets-charts-report`)** → rebase theo `main`, kiểm tra lại bảng số liệu, biểu đồ và báo cáo, rồi merge vào `main`.
