#include "common.hpp"
#include "decoder.hpp"
#include "encoder.hpp"
#include "format_phuff.hpp"

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <omp.h>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace phuff;

struct CliOptions {
    std::string dataDirUtf8 = "data";
    std::string outDirUtf8 = "results";
    int repeats = 3;
    int threads = 0; // 0 -> omp_get_max_threads()
    uint32_t blockKb = 256;
    bool smoke = false;
    bool showHelp = false;
};

struct DatasetSpec {
    std::string name;
    std::string filename;
};

enum class CaseKind {
    CASE1,
    CASE2A,
    CASE2B,
    CASE3,
    CASE4
};

struct CaseSpec {
    CaseKind kind;
    std::string caseId;
    std::string caseName;
};

struct BenchRow {
    std::string dataset;
    std::string caseId;
    std::string caseName;
    int threads = 1;
    uint32_t blockKb = 0;
    size_t origBytes = 0;
    size_t compBytes = 0;
    double ratioPct = 0.0;
    double tFreqMs = 0.0;
    double tTreeUs = 0.0;
    double tEncodeMs = 0.0;
    double tDecodeMs = 0.0;
    double tTotalCompMs = 0.0;
    double compMibs = 0.0;
    double decMibs = 0.0;
    int crcOk = 0;
};

void printUsage(const char* prog) {
    std::cout
        << "Usage: " << prog << " [options]\n"
        << "  Unified Benchmark Runner for Parallel Huffman Cases 1..4\n\n"
        << "Options:\n"
        << "  --data-dir <dir>     Dataset directory (default: data)\n"
        << "  --out-dir <dir>      Output directory for CSV/MD (default: results)\n"
        << "  --repeats <R>        Timed repeats per case after 1 warmup (default: 3)\n"
        << "  --threads <T>        OpenMP threads for parallel phases (default: max)\n"
        << "  --block-kb <KB>      Block size in KiB for Cases 2A..4 (default: 256)\n"
        << "  --smoke              Run in-memory 1 MiB smoke check (1 repeat, no disk output)\n"
        << "  -h, --help           Show this help message\n";
}

bool parsePositiveInt(const char* s, const char* flag, int minVal, int maxVal, int& out) {
    try {
        size_t idx = 0;
        long long v = std::stoll(s, &idx, 10);
        if (s[idx] != '\0' || v < minVal || v > maxVal) {
            std::cerr << "Invalid value for " << flag << ": " << s << "\n";
            return false;
        }
        out = static_cast<int>(v);
        return true;
    } catch (const std::exception&) {
        std::cerr << "Invalid integer for " << flag << ": " << s << "\n";
        return false;
    }
}

bool parseCli(int argc, char** argv, CliOptions& opts) {
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "-h" || arg == "--help") {
            opts.showHelp = true;
            return true;
        } else if (arg == "--data-dir") {
            if (i + 1 >= argc) {
                std::cerr << "Missing value for --data-dir\n";
                return false;
            }
            opts.dataDirUtf8 = argv[++i];
        } else if (arg == "--out-dir") {
            if (i + 1 >= argc) {
                std::cerr << "Missing value for --out-dir\n";
                return false;
            }
            opts.outDirUtf8 = argv[++i];
        } else if (arg == "--repeats") {
            if (i + 1 >= argc) {
                std::cerr << "Missing value for --repeats\n";
                return false;
            }
            if (!parsePositiveInt(argv[++i], "--repeats", 1, 1000, opts.repeats)) return false;
        } else if (arg == "--threads") {
            if (i + 1 >= argc) {
                std::cerr << "Missing value for --threads\n";
                return false;
            }
            if (!parsePositiveInt(argv[++i], "--threads", 1, 1024, opts.threads)) return false;
        } else if (arg == "--block-kb") {
            if (i + 1 >= argc) {
                std::cerr << "Missing value for --block-kb\n";
                return false;
            }
            int kb = 256;
            if (!parsePositiveInt(argv[++i], "--block-kb", 1, 1048576, kb)) return false;
            opts.blockKb = static_cast<uint32_t>(kb);
        } else if (arg == "--smoke") {
            opts.smoke = true;
        } else {
            std::cerr << "Unknown option: " << arg << "\n";
            return false;
        }
    }
    return true;
}

std::vector<uint8_t> makeSmokeBuffer1MiB() {
    constexpr size_t N = 1024ULL * 1024ULL;
    std::vector<uint8_t> buf(N);
    Xoroshiro128Plus rng(20261115ULL);
    for (size_t i = 0; i < N; ++i) {
        const double u = rng.nextDouble();
        uint8_t sym = static_cast<uint8_t>(std::min<int>(255, static_cast<int>(std::pow(u, 5.0) * 255.0)));
        if (i >= N / 2) {
            sym = static_cast<uint8_t>((sym + 128u) & 0xFFu);
        }
        buf[i] = sym;
    }
    return buf;
}

void runCaseOnce(
    CaseKind kind,
    const uint8_t* data,
    size_t n,
    uint32_t blockSize,
    int actualThreads,
    PHuffArchive& ar,
    PhaseTimings& pt,
    std::vector<uint8_t>& decoded,
    double& decSec) {
    switch (kind) {
    case CaseKind::CASE1:
        encodeNaiveSeq(data, n, ar, pt);
        decodeNaiveSeq(ar, decoded, decSec);
        break;
    case CaseKind::CASE2A:
        encodeCanonSeq(data, n, true, actualThreads, blockSize, ar, pt);
        decodePHuffWithLUT(ar, 1, 10, false, decoded, decSec);
        break;
    case CaseKind::CASE2B:
        encodeCanonSeq(data, n, false, 1, blockSize, ar, pt);
        decodePHuffWithLUT(ar, 1, 10, false, decoded, decSec);
        break;
    case CaseKind::CASE3:
        encodeGlobalParallel(data, n, blockSize, actualThreads, ar, pt);
        decodePHuffWithLUT(ar, actualThreads, 10, false, decoded, decSec);
        break;
    case CaseKind::CASE4:
        encodeBlockAdaptiveParallel(data, n, blockSize, actualThreads, ar, pt);
        decodePHuffWithLUT(ar, actualThreads, 10, false, decoded, decSec);
        break;
    }
}

int effectiveThreadsForCase(CaseKind kind, int actualThreads) {
    switch (kind) {
    case CaseKind::CASE1:
    case CaseKind::CASE2B:
        return 1;
    case CaseKind::CASE2A:
    case CaseKind::CASE3:
    case CaseKind::CASE4:
        return actualThreads;
    }
    return 1;
}

uint32_t effectiveBlockKbForCase(CaseKind kind, uint32_t blockKb) {
    return (kind == CaseKind::CASE1) ? 0u : blockKb;
}

BenchRow benchmarkSingleCase(
    const std::string& datasetName,
    const CaseSpec& spec,
    const uint8_t* data,
    size_t n,
    uint32_t origCrc,
    uint32_t blockKb,
    int actualThreads,
    int repeats,
    bool doWarmup) {
    BenchRow row;
    row.dataset = datasetName;
    row.caseId = spec.caseId;
    row.caseName = spec.caseName;
    row.threads = effectiveThreadsForCase(spec.kind, actualThreads);
    row.blockKb = effectiveBlockKbForCase(spec.kind, blockKb);
    row.origBytes = n;

    const uint32_t blockSize = blockKb * 1024u;
    PHuffArchive ar;
    std::vector<uint8_t> decoded;
    bool allOk = true;

    auto verifyRun = [&]() -> bool {
        if (ar.header.crc32 != origCrc) return false;
        if (computeCRC32(decoded.data(), decoded.size()) != origCrc) return false;
        if (!verifyBuffersEqual(data, n, decoded.data(), decoded.size())) return false;
        return true;
    };

    if (doWarmup) {
        PhaseTimings warmPt{};
        double warmDec = 0.0;
        runCaseOnce(spec.kind, data, n, blockSize, actualThreads, ar, warmPt, decoded, warmDec);
        if (!verifyRun()) {
            allOk = false;
            std::cerr << "[FAIL] Warmup verification failed for " << datasetName
                      << " / " << spec.caseId << "\n";
        }
    }

    double sumFreq = 0.0;
    double sumTree = 0.0;
    double sumEncode = 0.0;
    double sumDecode = 0.0;

    for (int r = 0; r < repeats; ++r) {
        PhaseTimings pt{};
        double decSec = 0.0;
        runCaseOnce(spec.kind, data, n, blockSize, actualThreads, ar, pt, decoded, decSec);
        if (!verifyRun()) {
            allOk = false;
            std::cerr << "[FAIL] Verification failed on repeat " << (r + 1)
                      << " for " << datasetName << " / " << spec.caseId << "\n";
        }
        sumFreq += pt.tFreq;
        sumTree += pt.tTree;
        sumEncode += pt.tEncode;
        sumDecode += decSec;
    }

    const double invR = 1.0 / static_cast<double>(repeats);
    row.compBytes = ar.totalCompressedBytes();
    row.ratioPct = (n > 0) ? (100.0 * static_cast<double>(row.compBytes) / static_cast<double>(n)) : 0.0;

    if (spec.kind == CaseKind::CASE4) {
        row.tFreqMs = 0.0;
        row.tTreeUs = 0.0;
        row.tTotalCompMs = (sumFreq + sumTree + sumEncode) * invR * 1000.0;
        row.tEncodeMs = row.tTotalCompMs;
    } else {
        row.tFreqMs = sumFreq * invR * 1000.0;
        row.tTreeUs = sumTree * invR * 1e6;
        row.tEncodeMs = sumEncode * invR * 1000.0;
        row.tTotalCompMs = (sumFreq + sumTree + sumEncode) * invR * 1000.0;
    }
    row.tDecodeMs = sumDecode * invR * 1000.0;

    const double mib = static_cast<double>(n) / (1024.0 * 1024.0);
    row.compMibs = (n > 0 && row.tTotalCompMs > 0.0) ? (mib / (row.tTotalCompMs / 1000.0)) : 0.0;
    row.decMibs = (n > 0 && row.tDecodeMs > 0.0) ? (mib / (row.tDecodeMs / 1000.0)) : 0.0;
    row.crcOk = allOk ? 1 : 0;
    return row;
}

std::string buildCsv(const std::vector<BenchRow>& rows) {
    std::ostringstream oss;
    oss << "dataset,case_id,case_name,threads,block_kb,orig_bytes,comp_bytes,ratio_pct,"
           "t_freq_ms,t_tree_us,t_encode_ms,t_decode_ms,t_total_compress_ms,"
           "comp_mib_s,dec_mib_s,crc_ok\n";
    oss << std::fixed;
    for (const auto& r : rows) {
        oss << r.dataset << ","
            << r.caseId << ","
            << r.caseName << ","
            << r.threads << ","
            << r.blockKb << ","
            << r.origBytes << ","
            << r.compBytes << ","
            << std::setprecision(4) << r.ratioPct << ","
            << std::setprecision(3) << r.tFreqMs << ","
            << std::setprecision(2) << r.tTreeUs << ","
            << std::setprecision(3) << r.tEncodeMs << ","
            << std::setprecision(3) << r.tDecodeMs << ","
            << std::setprecision(3) << r.tTotalCompMs << ","
            << std::setprecision(2) << r.compMibs << ","
            << std::setprecision(2) << r.decMibs << ","
            << r.crcOk << "\n";
    }
    return oss.str();
}

std::string buildMarkdown(const std::vector<BenchRow>& rows, int actualThreads, uint32_t blockKb, int repeats) {
    std::ostringstream oss;
    oss << "# Parallel Huffman Progressive Cases Benchmark\n\n"
        << "- **Threads**: `" << actualThreads << "` (for parallel phases; Case 1 & Case 2B use `1`)\n"
        << "- **Block Size**: `" << blockKb << " KiB` (`0` for Case 1 single-block)\n"
        << "- **Repeats**: `" << repeats << "` (after 1 warmup run)\n"
        << "- **LUT Config**: 2-Level Canonical LUT with `k1Bits = 10`\n\n"
        << "| Dataset | Case | Method | Threads | Block (KiB) | Orig Bytes | Comp Bytes | Ratio (%) | tFreq (ms) | tTree (us) | tEncode (ms) | tDecode (ms) | tTotalComp (ms) | Comp (MiB/s) | Dec (MiB/s) | CRC |\n"
        << "|---|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|\n";
    oss << std::fixed;
    for (const auto& r : rows) {
        oss << "| " << r.dataset
            << " | " << r.caseId
            << " | " << r.caseName
            << " | " << r.threads
            << " | " << r.blockKb
            << " | " << r.origBytes
            << " | " << r.compBytes
            << " | " << std::setprecision(2) << r.ratioPct
            << " | " << std::setprecision(3) << r.tFreqMs
            << " | " << std::setprecision(2) << r.tTreeUs
            << " | " << std::setprecision(3) << r.tEncodeMs
            << " | " << std::setprecision(3) << r.tDecodeMs
            << " | " << std::setprecision(3) << r.tTotalCompMs
            << " | " << std::setprecision(2) << r.compMibs
            << " | " << std::setprecision(2) << r.decMibs
            << " | " << (r.crcOk ? "PASS" : "FAIL")
            << " |\n";
    }
    return oss.str();
}

void printConsoleRow(const BenchRow& r) {
    std::cout << std::left << std::setw(22) << r.dataset
              << " | " << std::setw(7) << r.caseId
              << " | " << std::setw(22) << r.caseName
              << " | T=" << std::setw(2) << r.threads
              << " | " << std::fixed << std::setprecision(2) << std::setw(6) << r.ratioPct << "%"
              << " | comp=" << std::setprecision(2) << std::setw(8) << r.compMibs << " MiB/s"
              << " | dec=" << std::setprecision(2) << std::setw(8) << r.decMibs << " MiB/s"
              << " | CRC=" << (r.crcOk ? "OK" : "FAIL") << "\n";
}

} // namespace

int main(int argc, char** argv) {
    std::cout << std::unitbuf;
    std::cerr << std::unitbuf;

    CliOptions opts;
    if (!parseCli(argc, argv, opts)) {
        printUsage(argv[0]);
        return 1;
    }
    if (opts.showHelp) {
        printUsage(argv[0]);
        return 0;
    }

    int actualThreads = (opts.threads > 0) ? opts.threads : omp_get_max_threads();
    if (actualThreads < 1) actualThreads = 1;

    const std::vector<CaseSpec> cases = {
        {CaseKind::CASE1,  "Case 1",  "Naive Sequential"},
        {CaseKind::CASE2A, "Case 2A", "Canon + OMP Tree"},
        {CaseKind::CASE2B, "Case 2B", "Canon + Seq LUT"},
        {CaseKind::CASE3,  "Case 3",  "Global 2-Pass Parallel"},
        {CaseKind::CASE4,  "Case 4",  "Block 1-Pass Parallel"}
    };

    try {
        if (opts.smoke) {
            std::cout << "=== bench_cases SMOKE MODE (1 MiB synthetic, 1 repeat, no disk writes) ===\n"
                      << "Threads: " << actualThreads << ", BlockSize: " << opts.blockKb << " KiB\n";

            std::vector<uint8_t> smokeBuf = makeSmokeBuffer1MiB();
            const uint32_t smokeCrc = computeCRC32(smokeBuf.data(), smokeBuf.size());
            std::vector<BenchRow> rows;
            rows.reserve(cases.size());

            bool allPass = true;
            for (const auto& c : cases) {
                BenchRow row = benchmarkSingleCase(
                    "smoke_1mib",
                    c,
                    smokeBuf.data(),
                    smokeBuf.size(),
                    smokeCrc,
                    opts.blockKb,
                    actualThreads,
                    1,
                    false
                );
                if (!row.crcOk) allPass = false;
                printConsoleRow(row);
                rows.push_back(std::move(row));
            }

            if (!allPass) {
                std::cerr << "SMOKE TEST FAILED: CRC/buffer verification failed!\n";
                return 1;
            }
            std::cout << "SMOKE TEST PASSED (all 5 cases CRC32 + byte-exact match)!\n";
            return 0;
        }

        const std::vector<DatasetSpec> datasets = {
            {"D1_uniform_random",    "D1_uniform_random.bin"},
            {"D2_natural_zipf",      "D2_natural_zipf.bin"},
            {"D3_heterogeneous_tar", "D3_heterogeneous_tar.bin"},
            {"D4_pathological_deep", "D4_pathological_deep.bin"}
        };

        std::filesystem::path dataDir = pathFromUtf8(opts.dataDirUtf8);
        std::filesystem::path outDir = pathFromUtf8(opts.outDirUtf8);

        std::cout << "=== Progressive Cases Benchmark ===\n"
                  << "DataDir: " << opts.dataDirUtf8 << " | OutDir: " << opts.outDirUtf8
                  << " | Threads: " << actualThreads << " | BlockSize: " << opts.blockKb
                  << " KiB | Repeats: " << opts.repeats << " (+1 warmup)\n";

        std::vector<BenchRow> allRows;
        allRows.reserve(datasets.size() * cases.size());
        bool allPass = true;

        for (const auto& ds : datasets) {
            std::filesystem::path fpath = dataDir / ds.filename;
            MappedFile mf;
            if (!mf.open(fpath)) {
                std::cerr << "Failed to open dataset file: " << fpath.u8string() << "\n";
                return 1;
            }

            const uint8_t* data = mf.data();
            const size_t n = mf.size();
            const uint32_t origCrc = computeCRC32(data, n);
            std::cout << "\n-- Dataset: " << ds.name << " (" << n << " bytes) --\n";

            for (const auto& c : cases) {
                BenchRow row = benchmarkSingleCase(
                    ds.name,
                    c,
                    data,
                    n,
                    origCrc,
                    opts.blockKb,
                    actualThreads,
                    opts.repeats,
                    true
                );
                if (!row.crcOk) allPass = false;
                printConsoleRow(row);
                allRows.push_back(std::move(row));
            }
            mf.close();
        }

        const std::string csvText = buildCsv(allRows);
        const std::string mdText = buildMarkdown(allRows, actualThreads, opts.blockKb, opts.repeats);

        std::filesystem::path csvPath = outDir / "cases_results.csv";
        std::filesystem::path mdPath = outDir / "cases_results.md";

        if (!writeFileBytes(csvPath, reinterpret_cast<const uint8_t*>(csvText.data()), csvText.size())) {
            std::cerr << "Failed to write CSV file: " << csvPath.u8string() << "\n";
            return 1;
        }
        if (!writeFileBytes(mdPath, reinterpret_cast<const uint8_t*>(mdText.data()), mdText.size())) {
            std::cerr << "Failed to write Markdown file: " << mdPath.u8string() << "\n";
            return 1;
        }

        std::cout << "\nWrote:\n  " << csvPath.u8string() << "\n  " << mdPath.u8string() << "\n";

        if (!allPass) {
            std::cerr << "Benchmark completed with verification FAILURES!\n";
            return 1;
        }
        return 0;
    } catch (const std::exception& ex) {
        std::cerr << "Error: " << ex.what() << "\n";
        return 1;
    }
}
