# Song song hóa Thuật toán Nén & Giải mã Huffman bằng OpenMP (Hướng 1A — Chia khối + 1 Cây chung)

Dự án môn học **MI4364 — Tính toán song song** (Đại học Bách khoa Hà Nội), tập trung vào kiến thức cốt lõi của lập trình song song trên CPU đa nhân với **OpenMP** theo quy trình **PCAM** (Partitioning – Communication – Agglomeration – Mapping).

## Trọng tâm kiến trúc (Hướng 1A — Case 3: Chia khối + 1 Cây chung)
- **Pha 1 (Đếm tần suất):** Song song hóa theo miền dữ liệu + căn lề 64 byte chống *False Sharing*, cộng gộp 256 số đếm ở cuối pha.
- **Pha 2 (Dựng cây mã):** Giữ **tuần tự** với bảng mã byte (`|Σ| = 256`), tạo 1 cây Huffman chung cho toàn tệp (kiểm chứng bài học độ hạt tại Thực nghiệm 1).
- **Pha 3 (Nén & Ghép bit):** Song song hóa theo khối `256 KiB` với lập lịch động (`schedule(dynamic, 1)`), tính vị trí ghép bằng *Exclusive Prefix Sum* và lưu vào khung nhị phân `.phuff`.
- **Pha 4 (Giải mã):** Song song hóa hoàn toàn độc lập theo bảng chỉ mục khối kết hợp giải mã Canonical + bảng tra cứu LUT tránh *Branch Misprediction*.

## Biên dịch và Kiểm thử nhanh
```powershell
# Biên dịch & chạy bộ kiểm thử toàn vẹn 19 nhóm ca biên (CRC32)
g++ -std=c++17 -Wall -Wextra -O3 -fopenmp -march=native -Iinclude tests/test_correctness.cpp -o bin/test_correctness.exe
.\bin\test_correctness.exe

# Chạy nhanh toàn bộ quy trình biên dịch + thực nghiệm chế độ nhẹ (-Smoke)
.\scripts\run_all_benchmarks.ps1 -Smoke
```

## Phân công nhóm & Quy trình Git
Xem chi tiết tại tệp `TEAM_WORKFLOW.md`.
