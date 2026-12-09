# Kịch bản biên dịch và chạy toàn bộ kiểm thử + thực nghiệm cốt lõi (Core OpenMP Huffman)
param(
    [switch]$Smoke
)

$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $PSScriptRoot
Set-Location $Root

New-Item -ItemType Directory -Force -Path "bin","data","results" | Out-Null

$CXX = "g++"
$FLAGS = @("-std=c++17", "-Wall", "-Wextra", "-O3", "-fopenmp", "-march=native", "-Iinclude")

Write-Host "=== 1. Biên dịch bộ kiểm thử và công cụ sinh dữ liệu ===" -ForegroundColor Cyan
& $CXX @FLAGS "tests/test_correctness.cpp" -o "bin/test_correctness.exe"
& $CXX @FLAGS "tools/gen_datasets.cpp" -o "bin/gen_datasets.exe"

Write-Host "=== 2. Chạy kiểm thử toàn vẹn 19 nhóm ca biên (CRC32) ===" -ForegroundColor Cyan
& ".\bin\test_correctness.exe"

Write-Host "=== 3. Biên dịch 4 phiên bản tiến hóa (Case 1..3) và 2 thực nghiệm cốt lõi (Exp 1, 3) ===" -ForegroundColor Cyan
$targets = @(
    @("cases/case1_seq_naive.cpp", "bin/case1_seq_naive.exe"),
    @("cases/case2a_canon_omp_tree.cpp", "bin/case2a_canon_omp_tree.exe"),
    @("cases/case2b_canon_seq_lut.cpp", "bin/case2b_canon_seq_lut.exe"),
    @("cases/case3_par_global_tree.cpp", "bin/case3_par_global_tree.exe"),
    @("cases/bench_cases.cpp", "bin/bench_cases.exe"),
    @("experiments/exp1_tree_breakeven.cpp", "bin/exp1_tree_breakeven.exe"),
    @("experiments/exp3_scaling_offset_cost.cpp", "bin/exp3_scaling_offset_cost.exe")
)
foreach ($t in $targets) {
    & $CXX @FLAGS $t[0] -o $t[1]
}

Write-Host "=== 4. Sinh dữ liệu chuẩn hóa D1..D4 ===" -ForegroundColor Cyan
if ($Smoke) {
    & ".\bin\gen_datasets.exe" --out-dir data --size-mb 4 --scaling-mb 8 --only D1,D2,D3,D4
    & ".\bin\exp1_tree_breakeven.exe" --smoke
    & ".\bin\exp3_scaling_offset_cost.exe" --smoke
} else {
    & ".\bin\gen_datasets.exe" --out-dir data --size-mb 64 --scaling-mb 128 --only D1,D2,D3,D4
    & ".\bin\bench_cases.exe"
    & ".\bin\exp1_tree_breakeven.exe"
    & ".\bin\exp3_scaling_offset_cost.exe"
}

Write-Host "Hoàn tất toàn bộ quy trình kiểm thử và thực nghiệm cốt lõi!" -ForegroundColor Green
