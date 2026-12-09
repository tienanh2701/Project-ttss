#include "common.hpp"
#include "decoder.hpp"
#include "encoder.hpp"
#include "format_phuff.hpp"
#include "histogram.hpp"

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

constexpr uint32_t BLOCK_SIZE_256K = 256u * 1024u;

struct OverheadRow {
    uint32_t blockKb = 0;
    uint32_t numBlocks = 0;
    uint64_t origBytes = 0;
    uint64_t rawBitstreamBytes = 0;
    uint64_t archiveBytes = 0;
    uint64_t overheadBytes = 0;
    double overheadPct = 0.0;
    double ratioPct = 0.0;
};

struct ScalingRow {
    std::string mode;
    int threads = 0;
    double tCompressMs = 0.0;
    double tDecodeMs = 0.0;
    double compMibS = 0.0;
    double decMibS = 0.0;
    double speedupCompVsT1 = 0.0;
    double speedupDecVsT1 = 0.0;
    double effCompPct = 0.0;
    double effDecPct = 0.0;
    double speedupCompVsCase2b = 0.0;
    double speedupDecVsCase2b = 0.0;
};

double medianOf3(double a, double b, double c) {
    double v[3] = {a, b, c};
    std::sort(v, v + 3);
    return v[1];
}

template <typename EncFn, typename DecFn>
void measureEncDecMs(EncFn&& encFn,
                     DecFn&& decFn,
                     const uint8_t* origData,
                     size_t origBytes,
                     std::vector<uint8_t>& decoded,
                     int repeats,
                     double& outCompMs,
                     double& outDecMs) {
    // Warm-up encode + decode
    double warmEncSec = encFn();
    double warmDecSec = decFn(decoded);
    if (!verifyBuffersEqual(origData, origBytes, decoded.data(), decoded.size())) {
        throw std::runtime_error("Lossless verification failed during warm-up");
    }
    if (repeats <= 1) {
        outCompMs = warmEncSec * 1000.0;
        outDecMs = warmDecSec * 1000.0;
        return;
    }

    double encSamples[3] = {0.0, 0.0, 0.0};
    double decSamples[3] = {0.0, 0.0, 0.0};
    const int nRep = std::min(repeats, 3);
    for (int r = 0; r < nRep; ++r) {
        encSamples[r] = encFn();
        decSamples[r] = decFn(decoded);
        if (!verifyBuffersEqual(origData, origBytes, decoded.data(), decoded.size())) {
            throw std::runtime_error("Lossless verification failed during timed repeat");
        }
    }
    const double encSec = (nRep == 3) ? medianOf3(encSamples[0], encSamples[1], encSamples[2]) : encSamples[0];
    const double decSec = (nRep == 3) ? medianOf3(decSamples[0], decSamples[1], decSamples[2]) : decSamples[0];
    outCompMs = encSec * 1000.0;
    outDecMs = decSec * 1000.0;
}

std::vector<uint8_t> makeSmokeZipf(size_t bytes) {
    std::vector<uint8_t> buf(bytes);
    Xoroshiro128Plus rng(0xE3530000ULL);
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

std::vector<OverheadRow> runOverheadSweep(const uint8_t* data,
                                          size_t origBytes,
                                          int maxThreads,
                                          const std::vector<uint32_t>& blockKbs) {
    uint64_t freq[256];
    countFrequencyOMP4Way(data, origBytes, freq, maxThreads);

    std::vector<OverheadRow> rows;
    rows.reserve(blockKbs.size());

    std::cout << "\n--- Exp 3 Part A: Block Framing Overhead Sweep ---\n";
    std::cout << std::right << std::setw(10) << "Block(KB)"
              << std::setw(10) << "Blocks"
              << std::setw(14) << "RawBits(B)"
              << std::setw(14) << "Archive(B)"
              << std::setw(12) << "Overhead(B)"
              << std::setw(11) << "Over(%)"
              << std::setw(10) << "Ratio(%)\n";

    for (uint32_t bkb : blockKbs) {
        const uint32_t blockSize = bkb * 1024u;
        PHuffArchive ar;
        PhaseTimings pt;
        encodeGlobalParallel(data, origBytes, blockSize, maxThreads, ar, pt);

        uint64_t rawBits = 0;
        for (int s = 0; s < 256; ++s) {
            rawBits += freq[s] * static_cast<uint64_t>(ar.globalLengths[static_cast<size_t>(s)]);
        }
        const uint64_t rawBitstreamBytes = (rawBits + 7ULL) / 8ULL;
        const uint64_t archiveBytes = ar.totalCompressedBytes();
        const uint64_t overheadBytes = (archiveBytes > rawBitstreamBytes)
            ? (archiveBytes - rawBitstreamBytes)
            : 0ULL;
        const double overheadPct = 100.0 * static_cast<double>(overheadBytes) / static_cast<double>(origBytes);
        const double ratioPct = 100.0 * static_cast<double>(archiveBytes) / static_cast<double>(origBytes);

        rows.push_back(OverheadRow{
            bkb, ar.header.numBlocks, origBytes, rawBitstreamBytes,
            archiveBytes, overheadBytes, overheadPct, ratioPct
        });

        std::cout << std::right << std::setw(10) << bkb
                  << std::setw(10) << ar.header.numBlocks
                  << std::setw(14) << rawBitstreamBytes
                  << std::setw(14) << archiveBytes
                  << std::setw(12) << overheadBytes
                  << std::fixed
                  << std::setw(11) << std::setprecision(4) << overheadPct
                  << std::setw(10) << std::setprecision(2) << ratioPct << "\n";
    }
    return rows;
}

std::vector<ScalingRow> runScalingSweep(const uint8_t* data,
                                        size_t origBytes,
                                        int maxThreads,
                                        const std::vector<int>& threadSweep,
                                        int repeats) {
    const double origMiB = static_cast<double>(origBytes) / (1024.0 * 1024.0);
    std::vector<uint8_t> decoded(origBytes);

    // Measure Case 2B baseline (Moffat-Katajainen sequential + 1-thread LUT decode)
    double t2bCompMs = 0.0;
    double t2bDecMs = 0.0;
    {
        PHuffArchive ar2b;
        PhaseTimings pt2b;
        measureEncDecMs(
            [&]() {
                encodeCanonSeq(data, origBytes, false, 1, BLOCK_SIZE_256K, ar2b, pt2b);
                return pt2b.tTotalCompress();
            },
            [&](std::vector<uint8_t>& out) {
                double d = 0.0;
                decodePHuffWithLUT(ar2b, 1, 10, false, out, d);
                return d;
            },
            data, origBytes, decoded, repeats, t2bCompMs, t2bDecMs);
    }

    std::cout << "\n--- Exp 3 Part B: Strong Scaling (Block=256 KB, Case 2B base: enc="
              << std::fixed << std::setprecision(2) << t2bCompMs
              << " ms, dec=" << t2bDecMs << " ms) ---\n";
    std::cout << std::left << std::setw(22) << "Mode"
              << std::right << std::setw(4) << "T"
              << std::setw(10) << "Comp(ms)"
              << std::setw(10) << "Dec(ms)"
              << std::setw(10) << "CompMiB/s"
              << std::setw(10) << "DecMiB/s"
              << std::setw(8) << "SpC"
              << std::setw(8) << "SpD"
              << std::setw(8) << "EffC%"
              << std::setw(8) << "vs2B\n";

    std::vector<ScalingRow> rows;
    const char* modeNames[2] = {"Case 3 (Global 2-Pass)", "Case 4 (Block 1-Pass)"};

    for (int modeIdx = 0; modeIdx < 2; ++modeIdx) {
        const std::string modeName = modeNames[modeIdx];
        double t1CompMs = 0.0;
        double t1DecMs = 0.0;

        for (int th : threadSweep) {
            if (th > maxThreads) continue;

            PHuffArchive ar;
            PhaseTimings pt;
            double compMs = 0.0;
            double decMs = 0.0;

            measureEncDecMs(
                [&]() {
                    if (modeIdx == 0) {
                        encodeGlobalParallel(data, origBytes, BLOCK_SIZE_256K, th, ar, pt);
                    } else {
                        encodeBlockAdaptiveParallel(data, origBytes, BLOCK_SIZE_256K, th, ar, pt);
                    }
                    return pt.tTotalCompress();
                },
                [&](std::vector<uint8_t>& out) {
                    double d = 0.0;
                    decodePHuffWithLUT(ar, th, 10, false, out, d);
                    return d;
                },
                data, origBytes, decoded, repeats, compMs, decMs);

            if (th == 1) {
                t1CompMs = compMs;
                t1DecMs = decMs;
            }

            const double compMibS = (compMs > 0.0) ? (origMiB / (compMs / 1000.0)) : 0.0;
            const double decMibS = (decMs > 0.0) ? (origMiB / (decMs / 1000.0)) : 0.0;
            const double spCompT1 = (compMs > 0.0 && t1CompMs > 0.0) ? (t1CompMs / compMs) : 1.0;
            const double spDecT1 = (decMs > 0.0 && t1DecMs > 0.0) ? (t1DecMs / decMs) : 1.0;
            const double effCompPct = 100.0 * spCompT1 / static_cast<double>(th);
            const double effDecPct = 100.0 * spDecT1 / static_cast<double>(th);
            const double vs2bComp = (compMs > 0.0) ? (t2bCompMs / compMs) : 0.0;
            const double vs2bDec = (decMs > 0.0) ? (t2bDecMs / decMs) : 0.0;

            rows.push_back(ScalingRow{
                modeName, th, compMs, decMs, compMibS, decMibS,
                spCompT1, spDecT1, effCompPct, effDecPct, vs2bComp, vs2bDec
            });

            std::cout << std::left << std::setw(22) << modeName
                      << std::right << std::setw(4) << th
                      << std::fixed
                      << std::setw(10) << std::setprecision(2) << compMs
                      << std::setw(10) << std::setprecision(2) << decMs
                      << std::setw(10) << std::setprecision(1) << compMibS
                      << std::setw(10) << std::setprecision(1) << decMibS
                      << std::setw(7) << std::setprecision(2) << spCompT1 << "x"
                      << std::setw(7) << std::setprecision(2) << spDecT1 << "x"
                      << std::setw(8) << std::setprecision(1) << effCompPct
                      << std::setw(7) << std::setprecision(2) << vs2bComp << "x\n";
        }
    }
    return rows;
}

void writeOverheadCsv(const std::filesystem::path& path, const std::vector<OverheadRow>& rows) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    if (!out) {
        throw std::runtime_error("Failed to open output CSV: " + path.string());
    }
    out << "block_kb,num_blocks,orig_bytes,raw_bitstream_bytes,archive_bytes,overhead_bytes,overhead_pct,ratio_pct\n";
    out << std::fixed;
    for (const auto& r : rows) {
        out << r.blockKb << ","
            << r.numBlocks << ","
            << r.origBytes << ","
            << r.rawBitstreamBytes << ","
            << r.archiveBytes << ","
            << r.overheadBytes << ","
            << std::setprecision(6) << r.overheadPct << ","
            << std::setprecision(4) << r.ratioPct << "\n";
    }
}

void writeOverheadMarkdown(const std::filesystem::path& path, const std::vector<OverheadRow>& rows) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    if (!out) {
        throw std::runtime_error("Failed to open output Markdown: " + path.string());
    }
    out << "# Experiment 3A: Block Framing Overhead vs Block Size\n\n";
    out << "| block_kb | num_blocks | orig_bytes | raw_bitstream_bytes | archive_bytes | overhead_bytes | overhead_pct | ratio_pct |\n";
    out << "| ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |\n";
    out << std::fixed;
    for (const auto& r : rows) {
        out << "| " << r.blockKb
            << " | " << r.numBlocks
            << " | " << r.origBytes
            << " | " << r.rawBitstreamBytes
            << " | " << r.archiveBytes
            << " | " << r.overheadBytes
            << " | " << std::setprecision(6) << r.overheadPct
            << " | " << std::setprecision(4) << r.ratioPct << " |\n";
    }
}

void writeScalingCsv(const std::filesystem::path& path, const std::vector<ScalingRow>& rows) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    if (!out) {
        throw std::runtime_error("Failed to open output CSV: " + path.string());
    }
    out << "mode,threads,t_compress_ms,t_decode_ms,comp_mib_s,dec_mib_s,"
           "speedup_comp_vs_t1,speedup_dec_vs_t1,eff_comp_pct,eff_dec_pct,"
           "speedup_comp_vs_case2b,speedup_dec_vs_case2b\n";
    out << std::fixed;
    for (const auto& r : rows) {
        out << r.mode << ","
            << r.threads << ","
            << std::setprecision(3) << r.tCompressMs << ","
            << std::setprecision(3) << r.tDecodeMs << ","
            << std::setprecision(2) << r.compMibS << ","
            << std::setprecision(2) << r.decMibS << ","
            << std::setprecision(4) << r.speedupCompVsT1 << ","
            << std::setprecision(4) << r.speedupDecVsT1 << ","
            << std::setprecision(2) << r.effCompPct << ","
            << std::setprecision(2) << r.effDecPct << ","
            << std::setprecision(4) << r.speedupCompVsCase2b << ","
            << std::setprecision(4) << r.speedupDecVsCase2b << "\n";
    }
}

void writeScalingMarkdown(const std::filesystem::path& path, const std::vector<ScalingRow>& rows) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    if (!out) {
        throw std::runtime_error("Failed to open output Markdown: " + path.string());
    }
    out << "# Experiment 3B: Strong Scaling (256 KB Block)\n\n";
    out << "| mode | threads | t_compress_ms | t_decode_ms | comp_mib_s | dec_mib_s | speedup_comp_vs_t1 | speedup_dec_vs_t1 | eff_comp_pct | eff_dec_pct | speedup_comp_vs_case2b | speedup_dec_vs_case2b |\n";
    out << "| :--- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |\n";
    out << std::fixed;
    for (const auto& r : rows) {
        out << "| " << r.mode
            << " | " << r.threads
            << " | " << std::setprecision(3) << r.tCompressMs
            << " | " << std::setprecision(3) << r.tDecodeMs
            << " | " << std::setprecision(2) << r.compMibS
            << " | " << std::setprecision(2) << r.decMibS
            << " | " << std::setprecision(4) << r.speedupCompVsT1
            << " | " << std::setprecision(4) << r.speedupDecVsT1
            << " | " << std::setprecision(2) << r.effCompPct
            << " | " << std::setprecision(2) << r.effDecPct
            << " | " << std::setprecision(4) << r.speedupCompVsCase2b
            << " | " << std::setprecision(4) << r.speedupDecVsCase2b << " |\n";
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
        int maxThreads = omp_get_max_threads();
        if (maxThreads < 1) maxThreads = 1;

        std::cout << "=== Exp 3: Framing Overhead & OpenMP Strong Scaling"
                  << (smoke ? " [SMOKE]" : "") << " (max_threads=" << maxThreads << ") ===\n";

        if (smoke) {
            constexpr size_t SMOKE_BYTES = 1024ULL * 1024ULL;
            auto buf = makeSmokeZipf(SMOKE_BYTES);
            const std::vector<uint32_t> smokeBlocks = {4, 64, 256};
            std::vector<int> smokeThreads = {1};
            if (maxThreads >= 4) {
                smokeThreads.push_back(4);
            } else if (maxThreads > 1) {
                smokeThreads.push_back(maxThreads);
            }
            auto ohRows = runOverheadSweep(buf.data(), buf.size(), maxThreads, smokeBlocks);
            auto scRows = runScalingSweep(buf.data(), buf.size(), maxThreads, smokeThreads, 1);
            std::cout << "[SMOKE PASS] Exp 3 verified (" << ohRows.size()
                      << " overhead rows, " << scRows.size()
                      << " scaling rows, no files written).\n";
        } else {
            std::filesystem::path dataDir = pathFromUtf8(dataDirStr);
            std::filesystem::path outDir = pathFromUtf8(outDirStr);
            std::filesystem::path inputPath = dataDir / "D2_128mb.bin";
            if (!std::filesystem::exists(inputPath)) {
                std::cout << "[Info] D2_128mb.bin not found, falling back to D2_natural_zipf.bin\n";
                inputPath = dataDir / "D2_natural_zipf.bin";
            }

            MappedFile mf;
            if (!mf.open(inputPath) || mf.size() == 0) {
                throw std::runtime_error("Cannot open non-empty dataset: " + inputPath.string());
            }
            std::cout << "Input: " << inputPath.string() << " (" << mf.size() << " bytes)\n";

            const std::vector<uint32_t> fullBlocks = {4, 16, 64, 256, 1024, 4096};
            const std::vector<int> fullThreads = {1, 2, 4, 6, 8, 12};

            auto ohRows = runOverheadSweep(mf.data(), mf.size(), maxThreads, fullBlocks);
            auto scRows = runScalingSweep(mf.data(), mf.size(), maxThreads, fullThreads, 3);

            writeOverheadCsv(outDir / "exp3_overhead.csv", ohRows);
            writeOverheadMarkdown(outDir / "exp3_overhead.md", ohRows);
            writeScalingCsv(outDir / "exp3_scaling.csv", scRows);
            writeScalingMarkdown(outDir / "exp3_scaling.md", scRows);
            std::cout << "Saved: " << (outDir / "exp3_overhead.csv").string()
                      << ", " << (outDir / "exp3_scaling.csv").string()
                      << " (and .md tables)\n";
        }
    } catch (const std::exception& e) {
        std::cerr << "Error in exp3_scaling_offset_cost: " << e.what() << "\n";
        return 1;
    }

    return 0;
}
