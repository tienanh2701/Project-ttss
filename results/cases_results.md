# Parallel Huffman Progressive Cases Benchmark

- **Threads**: `12` (for parallel phases; Case 1 & Case 2B use `1`)
- **Block Size**: `256 KiB` (`0` for Case 1 single-block)
- **Repeats**: `3` (after 1 warmup run)
- **LUT Config**: 2-Level Canonical LUT with `k1Bits = 10`

| Dataset | Case | Method | Threads | Block (KiB) | Orig Bytes | Comp Bytes | Ratio (%) | tFreq (ms) | tTree (us) | tEncode (ms) | tDecode (ms) | tTotalComp (ms) | Comp (MiB/s) | Dec (MiB/s) | CRC |
|---|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| D1_uniform_random | Case 1 | Naive Sequential | 1 | 0 | 67108864 | 55803601 | 83.15 | 35.667 | 0.00 | 1103.667 | 1850.667 | 1139.333 | 56.17 | 34.58 | PASS |
| D1_uniform_random | Case 2A | Canon + OMP Tree | 12 | 256 | 67108864 | 55804389 | 83.16 | 25.333 | 1999.93 | 215.667 | 224.000 | 243.000 | 263.37 | 285.71 | PASS |
| D1_uniform_random | Case 2B | Canon + Seq LUT | 1 | 256 | 67108864 | 55804389 | 83.16 | 26.667 | 0.00 | 217.000 | 244.000 | 243.667 | 262.65 | 262.30 | PASS |
| D1_uniform_random | Case 3 | Global 2-Pass Parallel | 12 | 256 | 67108864 | 55804389 | 83.16 | 5.000 | 0.00 | 149.667 | 24.667 | 154.667 | 413.79 | 2594.59 | PASS |
| D2_natural_zipf | Case 1 | Naive Sequential | 1 | 0 | 67108864 | 35378774 | 52.72 | 42.667 | 333.39 | 1157.667 | 896.667 | 1200.667 | 53.30 | 71.38 | PASS |
| D2_natural_zipf | Case 2A | Canon + OMP Tree | 12 | 256 | 67108864 | 35379794 | 52.72 | 24.667 | 2666.55 | 244.000 | 238.000 | 271.333 | 235.87 | 268.91 | PASS |
| D2_natural_zipf | Case 2B | Canon + Seq LUT | 1 | 256 | 67108864 | 35379794 | 52.72 | 25.333 | 0.00 | 247.333 | 245.667 | 272.667 | 234.72 | 260.52 | PASS |
| D2_natural_zipf | Case 3 | Global 2-Pass Parallel | 12 | 256 | 67108864 | 35379794 | 52.72 | 6.000 | 0.00 | 124.667 | 27.333 | 130.667 | 489.80 | 2341.47 | PASS |
| D3_heterogeneous_tar | Case 1 | Naive Sequential | 1 | 0 | 67108864 | 53050899 | 79.05 | 46.333 | 333.39 | 1097.000 | 1307.333 | 1143.667 | 55.96 | 48.95 | PASS |
| D3_heterogeneous_tar | Case 2A | Canon + OMP Tree | 12 | 256 | 67108864 | 51181719 | 76.27 | 40.333 | 2333.32 | 209.667 | 182.333 | 252.333 | 253.63 | 351.01 | PASS |
| D3_heterogeneous_tar | Case 2B | Canon + Seq LUT | 1 | 256 | 67108864 | 51181719 | 76.27 | 37.667 | 0.00 | 209.333 | 179.667 | 247.000 | 259.11 | 356.22 | PASS |
| D3_heterogeneous_tar | Case 3 | Global 2-Pass Parallel | 12 | 256 | 67108864 | 51181719 | 76.27 | 5.667 | 0.00 | 144.000 | 23.333 | 149.667 | 427.62 | 2742.84 | PASS |
| D4_pathological_deep | Case 1 | Naive Sequential | 1 | 0 | 67108864 | 16777431 | 25.00 | 67.000 | 0.00 | 983.000 | 591.000 | 1050.000 | 60.95 | 108.29 | PASS |
| D4_pathological_deep | Case 2A | Canon + OMP Tree | 12 | 256 | 67108864 | 16778844 | 25.00 | 58.000 | 3666.64 | 212.667 | 212.667 | 274.333 | 233.29 | 300.94 | PASS |
| D4_pathological_deep | Case 2B | Canon + Seq LUT | 1 | 256 | 67108864 | 16778844 | 25.00 | 58.667 | 666.62 | 220.000 | 215.000 | 279.333 | 229.12 | 297.67 | PASS |
| D4_pathological_deep | Case 3 | Global 2-Pass Parallel | 12 | 256 | 67108864 | 16778844 | 25.00 | 7.333 | 0.00 | 85.333 | 23.333 | 92.667 | 690.65 | 2742.86 | PASS |
