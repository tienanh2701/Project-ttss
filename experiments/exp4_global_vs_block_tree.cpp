#include "common.hpp"
#include "decoder.hpp"
#include "encoder.hpp"
#include "format_phuff.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <omp.h>
#include <stdexcept>
#include <string>
#include <vector>

using namespace phuff;

namespace {

struct Exp4Row {
    std::string dataset;
    std::string mode;
    uint32_t blockKb = 0;
    uint64_t origBytes = 0;
    uint64_t compBytes = 0;
    double ratioPct = 0.0;
    double tCompressMs = 0.0;
    double tDecodeMs = 0.0;
    double compMibS = 0.0;
    double decMibS = 0.0;
};

double medianOf3(double a, double b, double c) {
    double v[3] = {a, b, c};
    std::sort(v, v + 3);
    return v[1];
}

std::vector<uint8_t> makeSmokeD2(size_t bytes) {
    std::vector<uint8_t> buf(bytes);
    Xoroshiro128Plus rng(0xD2440000ULL);
    std::array<double, 95> cdf{};
    double sum = 0.0;
    for (int i = 0; i < 95; ++i) {
        sum += 1.0 / std::pow(static_cast<double>(i) + 1.8, 1.15);
        cdf[static_cast<size_t>(i)] = sum;
    }
    for (int i = 0; i < 95; ++i) cdf[static_cast<size_t>(i)] /= sum;
    cdf.back() = 1.0;

    for (size_t i = 0; i < bytes; ++i) {
        double u = rng.nextDouble();
        int idx = static_cast<int>(std::lower_bound(cdf.begin(), cdf.end(), u) - cdf.begin());
        if (idx >= 95) idx = 94;
        buf[i] = static_cast<uint8_t>(32 + idx);
    }
    return buf;
}

std::vector<uint8_t> makeSmokeD3Hetero(size_t bytes) {
    std::vector<uint8_t> buf(bytes);
    Xoroshiro128Plus rng(0xD3440000ULL);
    const size_t regimeSize = 256u * 1024u;
    for (size_t i = 0; i < bytes; ++i) {
        size_t regime = (i / regimeSize) % 4u;
        if (regime == 0) {
            // Lowercase ASCII English-like skewed symbols
            buf[i] = static_cast<uint8_t>('a' + (rng.next64() % 12u));
        } else if (regime == 1) {
            // Sparse sensor mostly 0x00
            buf[i] = (rng.nextDouble() < 0.90) ? 0x00u : static_cast<uint8_t>(1u + (rng.next64() % 15u));
        } else if (regime == 2) {
            // High-byte structured records [192..199]
            buf[i] = static_cast<uint8_t>(192u + (rng.next64() % 8u));
        } else {
            // Pure random incompressible
            buf[i] = static_cast<uint8_t>(rng.next64() & 0xFFu);
        }
    }
    return buf;
}

void benchmarkDataset(const std::string& datasetName,
                      const uint8_t* data,
                      size_t origBytes,
                      int threads,
                      const std::vector<uint32_t>& blockKbs,
                      int repeats,
                      std::vector<Exp4Row>& rows) {
    const double origMiB = static_cast<double>(origBytes) / (1024.0 * 1024.0);
    std::vector<uint8_t> decoded(origBytes);
    const char* modeNames[2] = {"Case 3 (Global 2-Pass)", "Case 4 (Block 1-Pass)"};

    for (uint32_t bkb : blockKbs) {
        const uint32_t blockSize = bkb * 1024u;
        for (int modeIdx = 0; modeIdx < 2; ++modeIdx) {
            const std::string modeName = modeNames[modeIdx];
            PHuffArchive ar;
            PhaseTimings pt;

            auto runEnc = [&]() -> double {
                if (modeIdx == 0) {
                    encodeGlobalParallel(data, origBytes, blockSize, threads, ar, pt);
                } else {
                    encodeBlockAdaptiveParallel(data, origBytes, blockSize, threads, ar, pt);
                }
                return pt.tTotalCompress();
            };
            auto runDec = [&]() -> double {
                double d = 0.0;
                decodePHuffWithLUT(ar, threads, 10, false, decoded, d);
                if (!verifyBuffersEqual(data, origBytes, decoded.data(), decoded.size())) {
                    throw std::runtime_error("Lossless check failed: " + datasetName + " / " + modeName);
                }
                return d;
            };

            // Warm-up
            const double wEnc = runEnc();
            const double wDec = runDec();
            double encSec = wEnc;
            double decSec = wDec;

            if (repeats > 1) {
                double encSamples[3] = {0.0, 0.0, 0.0};
                double decSamples[3] = {0.0, 0.0, 0.0};
                const int nRep = std::min(repeats, 3);
                for (int r = 0; r < nRep; ++r) {
                    encSamples[r] = runEnc();
                    decSamples[r] = runDec();
                }
                encSec = (nRep == 3) ? medianOf3(encSamples[0], encSamples[1], encSamples[2]) : encSamples[0];
                decSec = (nRep == 3) ? medianOf3(decSamples[0], decSamples[1], decSamples[2]) : decSamples[0];
            }

            const uint64_t compBytes = ar.totalCompressedBytes();
            const double ratioPct = 100.0 * static_cast<double>(compBytes) / static_cast<double>(origBytes);
            const double tCompMs = encSec * 1000.0;
            const double tDecMs = decSec * 1000.0;
            const double compMibS = (encSec > 0.0) ? (origMiB / encSec) : 0.0;
            const double decMibS = (decSec > 0.0) ? (origMiB / decSec) : 0.0;

            rows.push_back(Exp4Row{
                datasetName, modeName, bkb, origBytes, compBytes,
                ratioPct, tCompMs, tDecMs, compMibS, decMibS
            });

            std::cout << std::left << std::setw(22) << datasetName
                      << std::setw(22) << modeName
                      << std::right << std::setw(6) << bkb
                      << std::fixed
                      << std::setw(9) << std::setprecision(2) << ratioPct
                      << std::setw(10) << std::setprecision(2) << tCompMs
                      << std::setw(10) << std::setprecision(2) << tDecMs
                      << std::setw(10) << std::setprecision(1) << compMibS
                      << std::setw(10) << std::setprecision(1) << decMibS << "\n";
        }
    }
}

void writeCsv(const std::filesystem::path& path, const std::vector<Exp4Row>& rows) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    if (!out) {
        throw std::runtime_error("Failed to open output CSV: " + path.string());
    }
    out << "dataset,mode,block_kb,orig_bytes,comp_bytes,ratio_pct,t_compress_ms,t_decode_ms,comp_mib_s,dec_mib_s\n";
    out << std::fixed;
    for (const auto& r : rows) {
        out << r.dataset << ","
            << r.mode << ","
            << r.blockKb << ","
            << r.origBytes << ","
            << r.compBytes << ","
            << std::setprecision(4) << r.ratioPct << ","
            << std::setprecision(3) << r.tCompressMs << ","
            << std::setprecision(3) << r.tDecodeMs << ","
            << std::setprecision(2) << r.compMibS << ","
            << std::setprecision(2) << r.decMibS << "\n";
    }
}

void writeMarkdown(const std::filesystem::path& path, const std::vector<Exp4Row>& rows) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    if (!out) {
        throw std::runtime_error("Failed to open output Markdown: " + path.string());
    }
    out << "# Experiment 4: Global 2-Pass vs Block-Adaptive 1-Pass\n\n";
    out << "| dataset | mode | block_kb | orig_bytes | comp_bytes | ratio_pct | t_compress_ms | t_decode_ms | comp_mib_s | dec_mib_s |\n";
    out << "| :--- | :--- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |\n";
    out << std::fixed;
    for (const auto& r : rows) {
        out << "| " << r.dataset
            << " | " << r.mode
            << " | " << r.blockKb
            << " | " << r.origBytes
            << " | " << r.compBytes
            << " | " << std::setprecision(4) << r.ratioPct
            << " | " << std::setprecision(3) << r.tCompressMs
            << " | " << std::setprecision(3) << r.tDecodeMs
            << " | " << std::setprecision(2) << r.compMibS
            << " | " << std::setprecision(2) << r.decMibS << " |\n";
    }
}

void printUsage(const char* prog) {
    std::cout << "Usage: " << prog << " [--out-dir <dir>] [--data-dir <dir>] [--smoke]\n";
}

} // namespace

int main(int argc, char** argv) {
    std::cout << std::unitbuf;
    std::cerr << std::unitbuf;

    std::string outDirStr = "results";
    std::string dataDirStr = "data";
    bool smoke = false;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--out-dir" && i + 1 < argc) {
            outDirStr = argv[++i];
        } else if (arg == "--data-dir" && i + 1 < argc) {
            dataDirStr = argv[++i];
        } else if (arg == "--smoke") {
            smoke = true;
        } else if (arg == "--help" || arg == "-h") {
            printUsage(argv[0]);
            return 0;
        } else {
            std::cerr << "Unknown or incomplete argument: " << arg << "\n";
            printUsage(argv[0]);
            return 1;
        }
    }

    try {
        int threads = omp_get_max_threads();
        if (threads < 1) threads = 1;

        std::cout << "=== Exp 4: Global 2-Pass vs Block-Adaptive 1-Pass"
                  << (smoke ? " [SMOKE]" : "") << " (threads=" << threads << ") ===\n";
        std::cout << std::left << std::setw(22) << "Dataset"
                  << std::setw(22) << "Mode"
                  << std::right << std::setw(6) << "BlkKB"
                  << std::setw(9) << "Ratio%"
                  << std::setw(10) << "Comp(ms)"
                  << std::setw(10) << "Dec(ms)"
                  << std::setw(10) << "CompMiB/s"
                  << std::setw(10) << "DecMiB/s\n";

        std::vector<Exp4Row> rows;

        if (smoke) {
            constexpr size_t SMOKE_BYTES = 1024ULL * 1024ULL;
            auto d2 = makeSmokeD2(SMOKE_BYTES);
            auto d3 = makeSmokeD3Hetero(SMOKE_BYTES);
            const std::vector<uint32_t> smokeBlocks = {16, 256};

            benchmarkDataset("D2_natural_zipf", d2.data(), d2.size(), threads, smokeBlocks, 1, rows);
            benchmarkDataset("D3_heterogeneous_tar", d3.data(), d3.size(), threads, smokeBlocks, 1, rows);
            std::cout << "[SMOKE PASS] Exp 4 verified (" << rows.size()
                      << " configs, no files written).\n";
        } else {
            std::filesystem::path dataDir = pathFromUtf8(dataDirStr);
            std::filesystem::path outDir = pathFromUtf8(outDirStr);
            const std::vector<uint32_t> fullBlocks = {4, 16, 64, 256, 1024, 4096};

            struct DsSpec {
                const char* label;
                const char* primary;
                const char* fallback;
            } specs[] = {
                {"D2_natural_zipf", "D2_128mb.bin", "D2_natural_zipf.bin"},
                {"D3_heterogeneous_tar", "D3_128mb.bin", "D3_heterogeneous_tar.bin"},
            };

            for (const auto& s : specs) {
                std::filesystem::path p = dataDir / s.primary;
                if (!std::filesystem::exists(p)) {
                    std::cout << "[Info] " << s.primary << " not found, falling back to " << s.fallback << "\n";
                    p = dataDir / s.fallback;
                }
                MappedFile mf;
                if (!mf.open(p) || mf.size() == 0) {
                    throw std::runtime_error("Cannot open non-empty dataset: " + p.string());
                }
                benchmarkDataset(s.label, mf.data(), mf.size(), threads, fullBlocks, 3, rows);
            }

            writeCsv(outDir / "exp4_global_vs_block.csv", rows);
            writeMarkdown(outDir / "exp4_global_vs_block.md", rows);
            std::cout << "Saved: " << (outDir / "exp4_global_vs_block.csv").string()
                      << " and " << (outDir / "exp4_global_vs_block.md").string() << "\n";
        }
    } catch (const std::exception& e) {
        std::cerr << "Error in exp4_global_vs_block_tree: " << e.what() << "\n";
        return 1;
    }

    return 0;
}
