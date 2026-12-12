# Mô tả Chi tiết Bộ Slide & Kịch bản Thuyết trình (16 Slide — 10–12 phút)

Tài liệu này mô tả mục tiêu, nội dung trực quan và lời dẫn gợi ý cho từng slide trong bộ [Slide_Song_Song_Hoa_Huffman_PCAM_Visual.pptx](Slide_Song_Song_Hoa_Huffman_PCAM_Visual.pptx) (tạo bởi `scripts/build_slides_visual_pptx.py`, không trích code, dùng sơ đồ khối trực quan).

---

## Cấu trúc tổng thể & Phân bổ thời gian
- **Phần 1 — Đặt vấn đề & Chọn pha (Slide 1–3, ~2 phút):** Giới thiệu 4 pha tuần tự của Huffman và trả lời câu hỏi trọng tâm: *chọn pha nào để song song hóa, pha nào giữ tuần tự?*
- **Phần 2 — Thiết kế song song theo quy trình PCAM (Slide 4–8, ~4,5 phút):** Trình bày chi tiết từng bước `P → C → A → M` bằng sơ đồ khối trực quan, bao gồm cấu trúc tệp `.phuff`, Exclusive Prefix Sum và 3 cạm bẫy OpenMP.
- **Phần 3 — Kiến trúc tiến hóa & Kết quả thực nghiệm (Slide 9–13, ~3,5 phút):** Lộ trình `Case 1 → Case 4`, 3 thực nghiệm cốt lõi (Độ hạt Pha 2, Strong Scaling & Amdahl, Cây chung vs Khối độc lập) và kiểm chứng toàn vẹn CRC32.
- **Phần 4 — Tổ chức nhóm Git & Kết luận (Slide 14–16, ~1,5 phút):** Phân công 3 thành viên không xung đột tệp, lộ trình 4 mốc Git và bài học rút ra.

---

## Mô tả chi tiết từng Slide

### Slide 1 — Trang bìa
- **Hình ảnh/Bố cục:** Nền xanh đậm học thuật, bên phải là 4 khối biểu tượng P (Phân hoạch) – C (Giao tiếp) – A (Gom nhóm) – M (Ánh xạ).
- **Ý cần nói:** Giới thiệu tên đề tài, học phần MI4364 — Tính toán song song (HUST), mục tiêu song song hóa Huffman trên CPU đa nhân bằng OpenMP theo quy trình PCAM.

### Slide 2 — Thuật toán Huffman tuần tự gồm 4 pha nối tiếp
- **Hình ảnh/Bố cục:** Sơ đồ 4 khối ngang nối mũi tên tuần tự (Pha 1 Đếm tần suất `O(N)` → Pha 2 Dựng cây `O(|Σ| log |Σ|)` → Pha 3 Nén & Ghép bit `O(N)` → Pha 4 Giải mã `O(N)`) kèm 3 thẻ nguyên lý và điểm nghẽn ở dưới.
- **Ý cần nói:** Giải thích ngắn gọn vì sao Huffman nén được (ký tự hay gặp dùng mã ngắn) và chỉ ra 2 điểm khó nhất khi song song hóa: độ dài bit thay đổi ở Pha 3 và phụ thuộc đọc từng bit ở Pha 4.

### Slide 3 — Phân tích quyết định: Chọn pha nào để song song hóa?
- **Hình ảnh/Bố cục:** 4 thanh ngang đối chiếu quyết định với nhãn màu xanh (`SONG SONG HÓA` cho Pha 1, 3, 4) và nhãn đỏ (`GIỮ TUẦN TỰ` cho Pha 2).
- **Ý cần nói:** Nhấn mạnh thông điệp cốt lõi: **không song song hóa mù quáng cả 4 pha**. Với bảng mã byte (`|Σ| = 256`), Pha 2 tuần tự chỉ mất ~`2,3 µs`, nên song song hóa sẽ tốn chi phí điều phối luồng gấp hàng trăm lần.

### Slide 4 — Tổng quan quy trình PCAM (Ian Foster)
- **Hình ảnh/Bố cục:** 4 cột liên hoàn `P → C → A → M` nối mũi tên, phía dưới là 2 thẻ giới thiệu 2 hướng thiết kế nhóm triển khai: **Hướng 1A (Chia khối + 1 Cây chung — Case 3)** và **Hướng 1B (Chia khối độc lập — Case 4)**.
- **Ý cần nói:** Nêu cách nhóm áp dụng đúng giáo trình PCAM từ phân rã bài toán trừu tượng đến tối ưu ánh xạ lên phần cứng CPU 6 nhân / 12 luồng.

### Slide 5 — Bước P: Phân hoạch (Partitioning)
- **Hình ảnh/Bố cục:** Sơ đồ rẽ nhánh từ tệp đầu vào `128 MiB` (512 khối `256 KiB`) sang 2 khung so sánh trực quan: bên trái là Hướng 1A (2 lượt đọc, có điểm đồng bộ barrier ở giữa để dựng 1 cây chung); bên phải là Hướng 1B (1 lượt đọc, mỗi khối tự đếm → dựng cây riêng → nén tại chỗ).
- **Ý cần nói:** Chỉ rõ lợi thế của Hướng 1B: loại bỏ barrier giữa Pha 1 và Pha 3, giữ dữ liệu nằm ấm trong Cache L2.

### Slide 6 — Bước C: Giao tiếp (Communication), Prefix Sum & Khung `.phuff`
- **Hình ảnh/Bố cục:** Phần trên minh họa 3 khối nén kích thước khác nhau (`140 KB`, `195 KB`, `110 KB`) qua **Exclusive Prefix Sum** ra vị trí ghi (`0`, `140`, `335`). Phần giữa vẽ cấu trúc tệp `.phuff` (Header 28B + Bảng chỉ mục 5B/khối + dữ liệu các khối) và 3 mũi tên luồng giải mã nhảy thẳng vào từng khối.
- **Ý cần nói:** Nhấn mạnh kết quả đẹp nhất của bước C: **Pha 4 giải mã có chi phí giao tiếp bằng 0** nhờ bảng chỉ mục khối; kèm cơ chế cờ `RAW`/`RLE` để không bao giờ phình dung lượng hay lỗi ca biên.

### Slide 7 — Bước A: Gom nhóm (Agglomeration) — Chọn khối 256 KiB
- **Hình ảnh/Bố cục:** 3 cột trực quan so sánh khối quá nhỏ (`4–16 KiB`), **điểm vàng `256 KiB`** (vừa khít Cache L2 `512 KiB/nhân`, 512 khối chia đều 12 luồng, phụ phí chỉ `0,0023%`) và khối quá lớn (`16–32 MiB`), kèm bảng số liệu ở dưới.
- **Ý cần nói:** Giải thích tại sao `256 KiB` là điểm cân bằng tối ưu giữa độ hạt tác vụ, tận dụng Cache L2 và tỷ lệ nén.

### Slide 8 — Bước M: Ánh xạ (Mapping) & 3 cạm bẫy hiệu năng OpenMP
- **Hình ảnh/Bố cục:** 3 cột minh họa trực quan cặp *Vấn đề (đỏ) → Giải pháp (xanh)* mà không cần trích code:
  1. **False Sharing (Pha 1):** Hai lõi cùng ghi 1 dòng Cache 64B → Căn lề đệm 64 byte tách biệt.
  2. **Load Imbalance (Pha 3 & 4):** Chia tĩnh gây lõi ngồi chờ → Lập lịch động (`schedule(dynamic)`).
  3. **Branch Misprediction (Pha 4):** Duyệt cây từng bit xả pipeline → Mã Canonical kết hợp bảng tra cứu nhiều bit.
- **Ý cần nói:** Đây là slide ghi điểm cao nhất về kiến thức kiến trúc máy tính & OpenMP — trình bày chậm, rõ từng hình vẽ.

### Slide 9 — Lộ trình tiến hóa 5 phiên bản (`Case 1 → Case 4`)
- **Hình ảnh/Bố cục:** Sơ đồ 5 hộp tiến hóa nối tiếp và hộp giải thích vì sao phải dùng `Case 2B` làm đường cơ sở công bằng $T_1$ để tránh "tăng tốc giả" (inflated speedup).
- **Ý cần nói:** Nhấn mạnh tính khoa học của phương pháp đo đạc.

### Slide 10 — Thực nghiệm 1: Kiểm chứng bài học độ hạt (Pha 2)
- **Hình ảnh/Bố cục:** Trái là biểu đồ `fig2_exp1_tree_breakeven.png`, phải là 3 thẻ phân tích.
- **Ý cần nói:** Tại `|Σ| = 256`, OpenMP mất `1.704 µs` so với tuần tự `2,30 µs` (**chậm hơn 741 lần**); chỉ hòa vốn khi `|Σ| > 17.655`. Điều này chứng minh giữ Pha 2 tuần tự là hoàn toàn chính xác.

### Slide 11 — Thực nghiệm 2: Strong Scaling & Định luật Amdahl
- **Hình ảnh/Bố cục:** Trái là biểu đồ Strong Scaling 1→12 luồng, phải là phân tích 2 đường cong.
- **Ý cần nói:** Giải mã mở rộng rất đẹp (**`7,86×`** trên 12 luồng, **`2.169,5 MiB/s`**, hiệu suất **`81,4%`** trên 6 nhân vật lý). Nén bão hòa quanh **`~1,9×`** là ví dụ thực tế rõ nét của **Định luật Amdahl** (do nút thắt cấp phát bộ nhớ động và bước sao chép ghép khối cuối cùng).

### Slide 12 — Thực nghiệm 3: So sánh Cây chung (Case 3) vs Khối độc lập (Case 4)
- **Hình ảnh/Bố cục:** Trái là biểu đồ trên dữ liệu hỗn hợp D3, phải là bảng so sánh D2/D3 ở khối `256 KiB`.
- **Ý cần nói:** Trên D2 đồng nhất hai hướng tương đương; trên D3 hỗn hợp **Case 4** thắng tuyệt đối (**nhỏ hơn 14,39% dung lượng**, tiết kiệm `18,4 MiB` và **nén nhanh hơn +22,6%**).

### Slide 13 — Tổng hợp hiệu năng & Kiểm chứng toàn vẹn 100%
- **Hình ảnh/Bố cục:** 4 thẻ KPI lớn (`7,86×`, `2.169 MiB/s`, `0,0023%`, `82/82 PASS`), bảng tổng hợp 5 cấu hình và khung tóm tắt 19 nhóm ca biên CRC32.
- **Ý cần nói:** Chốt lại độ tin cậy của hệ thống — không chỉ nhanh mà còn đảm bảo chính xác tuyệt đối đến từng bit.

### Slide 14 — Phân công công việc 3 thành viên (Vai trò Trưởng nhóm)
- **Hình ảnh/Bố cục:** Sơ đồ phân tầng từ Tầng 0 (Hợp đồng `.phuff` của Trưởng nhóm) rẽ xuống 3 cột không trùng tệp: TV1 (Trưởng nhóm — Core Encoder & Test), TV2 (Tree, Decoder & Slides), TV3 (Datasets, Charts & Báo cáo).
- **Ý cần nói:** Giới thiệu ngắn gọn cách nhóm chia việc sạch sẽ, mỗi người chịu trách nhiệm một mảng hoàn chỉnh.

### Slide 15 — Lộ trình 4 mốc đẩy mã dần lên GitHub
- **Hình ảnh/Bố cục:** Timeline ngang 4 mốc (`Mốc 1 → Mốc 4`) và quy tắc bắt buộc trước khi mở Pull Request.
- **Ý cần nói:** Cho giảng viên thấy quy trình làm việc nhóm chuyên nghiệp, có review PR và kiểm thử tự động trước khi merge.

### Slide 16 — Kết luận & Hướng phát triển
- **Hình ảnh/Bố cục:** 2 cột lớn (3 bài học cốt lõi về Tính toán song song & 3 hướng mở rộng: Zero-Copy 2 lượt phá trần nén, Streaming cho tệp lớn, GPU/CUDA) + lời cảm ơn.
- **Ý cần nói:** Tóm gọn 3 thông điệp lớn nhất và mời Thầy/Cô đặt câu hỏi.
