# Song song hóa Thuật toán Nén & Giải mã Huffman bằng OpenMP (Bản Cốt lõi)

Dự án môn học **MI4364 — Tính toán song song** (Đại học Bách khoa Hà Nội), tập trung vào kiến thức cốt lõi của lập trình song song trên CPU đa nhân với **OpenMP** theo quy trình **PCAM** (Partitioning – Communication – Agglomeration – Mapping).

## Trọng tâm kiến trúc
- **Chọn pha song song hóa hợp lý** trong 4 pha tuần tự của Huffman:
  - **Pha 1 (Đếm tần suất):** Song song hóa dữ liệu theo khối + căn lề 64 byte chống *False Sharing*.
  - **Pha 2 (Dựng cây mã):** Giữ **tuần tự** với bảng mã byte (`|Σ| = 256`), được kiểm chứng bằng Thực nghiệm 1.
  - **Pha 3 (Nén & Ghép bit):** Song song hóa theo khối `256 KiB` kết hợp *Exclusive Prefix Sum* và định dạng khung `.phuff`.
  - **Pha 4 (Giải mã):** Song song hóa hoàn toàn độc lập theo bảng chỉ mục khối (`schedule(dynamic, 1)`) kết hợp giải mã Canonical LUT.
- **Đối chiếu 2 hướng thiết kế song song:**
  - `Case 3`: Chia khối + 1 Cây chung (2 lượt đọc).
  - `Case 4`: Chia khối độc lập + Cây riêng từng khối (1 lượt đọc).

## Biên dịch và Kiểm thử nhanh
```powershell
# Biên dịch & chạy bộ kiểm thử toàn vẹn 19 nhóm ca biên (CRC32)
g++ -std=c++17 -Wall -Wextra -O3 -fopenmp -march=native -Iinclude tests/test_correctness.cpp -o bin/test_correctness.exe
.\bin\test_correctness.exe

# Chạy nhanh toàn bộ quy trình biên dịch + thực nghiệm chế độ nhẹ (--Smoke)
.\scripts\run_all_benchmarks.ps1 -Smoke
```

## Phân công nhóm & Quy trình Git
Xem chi tiết tại tệp `TEAM_WORKFLOW.md`.
