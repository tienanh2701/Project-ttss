#include "common.hpp"
#include "decoder.hpp"
#include "encoder.hpp"
#include "format_phuff.hpp"

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <omp.h>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace phuff;

struct CliOptions {
    std::string inputUtf8;
    std::string outputUtf8;
    int threads = 0; // 0 -> omp_get_max_threads()
    uint32_t blockKb = 256;
    int repeats = 1;
    bool verify = true;
    bool showHelp = false;
};

void printUsage(const char* prog) {
    std::cout
        << "Usage: " << prog << " --input <path> [options]\n"
        << "  Case 2A: Canonical Huffman + Ostadzadeh OMP Tree + Seq LUT Decode\n\n"
        << "Options:\n"
        << "  --input <path>       Input file path (required)\n"
        << "  --output <phuff>     Optional output .phuff archive path\n"
        << "  --threads <T>        OpenMP threads for tree construction (default: max)\n"
        << "  --block-kb <KB>      Block size in KiB (default: 256)\n"
        << "  --repeats <R>        Number of timed repeats (default: 1; >1 runs 1 warmup)\n"
        << "  --verify             Verify CRC32 and byte-exact round-trip (default)\n"
        << "  --no-verify          Skip byte-exact buffer comparison\n"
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
        } else if (arg == "--input") {
            if (i + 1 >= argc) {
                std::cerr << "Missing value for --input\n";
                return false;
            }
            opts.inputUtf8 = argv[++i];
        } else if (arg == "--output") {
            if (i + 1 >= argc) {
                std::cerr << "Missing value for --output\n";
                return false;
            }
            opts.outputUtf8 = argv[++i];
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
        } else if (arg == "--repeats") {
            if (i + 1 >= argc) {
                std::cerr << "Missing value for --repeats\n";
                return false;
            }
            if (!parsePositiveInt(argv[++i], "--repeats", 1, 1000, opts.repeats)) return false;
        } else if (arg == "--verify") {
            opts.verify = true;
        } else if (arg == "--no-verify") {
            opts.verify = false;
        } else {
            std::cerr << "Unknown option: " << arg << "\n";
            return false;
        }
    }

    if (!opts.showHelp && opts.inputUtf8.empty()) {
        std::cerr << "Error: --input <path> is required.\n";
        return false;
    }
    return true;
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
    const uint32_t blockSize = opts.blockKb * 1024u;

    try {
        std::filesystem::path inPath = pathFromUtf8(opts.inputUtf8);
        MappedFile mf;
        if (!mf.open(inPath)) {
            std::cerr << "Failed to open input file: " << opts.inputUtf8 << "\n";
            return 1;
        }

        const uint8_t* data = mf.data();
        const size_t n = mf.size();
        const uint32_t origCrc = computeCRC32(data, n);

        PHuffArchive ar;
        std::vector<uint8_t> decoded;
        PhaseTimings sumPt{};
        double sumDecSec = 0.0;

        auto runOnce = [&](PhaseTimings& pt, double& decSec) {
            encodeCanonSeq(data, n, true, actualThreads, blockSize, ar, pt);
            decodePHuffWithLUT(ar, 1, 10, false, decoded, decSec);
            if (opts.verify) {
                if (ar.header.crc32 != origCrc ||
                    computeCRC32(decoded.data(), decoded.size()) != origCrc ||
                    !verifyBuffersEqual(data, n, decoded.data(), decoded.size())) {
                    throw std::runtime_error("Round-trip verification FAILED");
                }
            }
        };

        const bool hasWarmup = (opts.repeats > 1);
        if (hasWarmup) {
            PhaseTimings warmPt{};
            double warmDec = 0.0;
            runOnce(warmPt, warmDec);
        }

        for (int r = 0; r < opts.repeats; ++r) {
            PhaseTimings pt{};
            double decSec = 0.0;
            runOnce(pt, decSec);
            sumPt.tFreq += pt.tFreq;
            sumPt.tTree += pt.tTree;
            sumPt.tEncode += pt.tEncode;
            sumDecSec += decSec;
        }

        if (!opts.outputUtf8.empty()) {
            std::filesystem::path outPath = pathFromUtf8(opts.outputUtf8);
            if (!saveArchiveToFile(ar, outPath)) {
                std::cerr << "Failed to save archive to: " << opts.outputUtf8 << "\n";
                return 1;
            }
        }

        const double invR = 1.0 / static_cast<double>(opts.repeats);
        const double avgFreqMs = sumPt.tFreq * invR * 1000.0;
        const double avgTreeUs = sumPt.tTree * invR * 1e6;
        const double avgEncMs = sumPt.tEncode * invR * 1000.0;
        const double avgTotalCompMs = (sumPt.tFreq + sumPt.tTree + sumPt.tEncode) * invR * 1000.0;
        const double avgDecMs = sumDecSec * invR * 1000.0;

        const size_t compBytes = ar.totalCompressedBytes();
        const size_t hdrBytes = ar.headerOverheadBytes();
        const double ratioPct = (n > 0) ? (100.0 * static_cast<double>(compBytes) / static_cast<double>(n)) : 0.0;
        const double mib = static_cast<double>(n) / (1024.0 * 1024.0);
        const double compMibs = (n > 0 && avgTotalCompMs > 0.0) ? (mib / (avgTotalCompMs / 1000.0)) : 0.0;
        const double decMibs = (n > 0 && avgDecMs > 0.0) ? (mib / (avgDecMs / 1000.0)) : 0.0;

        std::cout << "=== Case 2A: Canon + OMP Tree ===\n"
                  << "Input       : " << opts.inputUtf8 << " (" << n << " bytes)\n"
                  << "Threads     : " << actualThreads << " (OMP tree), 1 (seq encode/decode)\n"
                  << "BlockSize   : " << opts.blockKb << " KiB\n"
                  << "Repeats     : " << opts.repeats << (hasWarmup ? " (warmup: yes)" : " (warmup: no)") << "\n"
                  << "CompBytes   : " << compBytes << " (header: " << hdrBytes
                  << ", payload: " << ar.payload.size() << ")\n"
                  << std::fixed
                  << "Ratio       : " << std::setprecision(2) << ratioPct << "%\n"
                  << "tFreq       : " << std::setprecision(3) << avgFreqMs << " ms\n"
                  << "tTree       : " << std::setprecision(2) << avgTreeUs << " us\n"
                  << "tEncode     : " << std::setprecision(3) << avgEncMs << " ms\n"
                  << "tTotalComp  : " << std::setprecision(3) << avgTotalCompMs << " ms ("
                  << std::setprecision(2) << compMibs << " MiB/s)\n"
                  << "tDecode     : " << std::setprecision(3) << avgDecMs << " ms ("
                  << std::setprecision(2) << decMibs << " MiB/s)\n";
        if (!opts.outputUtf8.empty()) {
            std::cout << "Saved       : " << opts.outputUtf8 << "\n";
        }
        std::cout << "Verify      : CRC32 PASS (0x" << std::hex << std::uppercase
                  << std::setw(8) << std::setfill('0') << origCrc << std::dec << std::setfill(' ')
                  << ") | " << (opts.verify ? "Byte-exact PASS" : "Buffer compare skipped") << "\n";

        mf.close();
        return 0;
    } catch (const std::exception& ex) {
        std::cerr << "Error: " << ex.what() << "\n";
        return 1;
    }
}
