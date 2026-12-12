#include "common.hpp"
#include "tree_builder.hpp"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <omp.h>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace phuff;

namespace {

volatile uint64_t g_sink = 0;

struct Exp1Row {
    int alphabetSize = 0;
    int threads = 0;
    double naivePqUs = 0.0;
    double seqMoffatUs = 0.0;
    double ompOstadzadehUs = 0.0;
    double speedupVsSeq = 0.0;
};

uint64_t computeWPL(const uint64_t* freq, const std::vector<uint8_t>& lengths, int alphabetSize) {
    if (static_cast<int>(lengths.size()) != alphabetSize) {
        throw std::runtime_error("Length vector size mismatch");
    }
    uint64_t wpl = 0;
    for (int s = 0; s < alphabetSize; ++s) {
        if (freq[s] > 0) {
            if (lengths[static_cast<size_t>(s)] == 0) {
                throw std::runtime_error("Active symbol assigned code length 0");
            }
            wpl += freq[s] * static_cast<uint64_t>(lengths[static_cast<size_t>(s)]);
        } else if (lengths[static_cast<size_t>(s)] != 0) {
            throw std::runtime_error("Inactive symbol assigned non-zero code length");
        }
    }
    return wpl;
}

std::vector<uint64_t> makeZipfFreq(int alphabetSize) {
    std::vector<uint64_t> freq(static_cast<size_t>(alphabetSize));
    for (int s = 0; s < alphabetSize; ++s) {
        freq[static_cast<size_t>(s)] = static_cast<uint64_t>(10000000.0 / (1.0 + s)) + 1ULL;
    }
    return freq;
}

void warmUpOpenMP(int threads) {
    volatile int acc = 0;
    #pragma omp parallel num_threads(threads) reduction(+ : acc)
    {
        acc += omp_get_thread_num() + 1;
    }
    g_sink ^= static_cast<uint64_t>(acc);
}

int naiveRepeatsFor(int alpha, bool smoke) {
    if (smoke) {
        if (alpha <= 256) return 100;
        if (alpha <= 1024) return 30;
        return 3;
    }
    if (alpha <= 1024) return 200;
    if (alpha == 4096) return 50;
    if (alpha == 16384) return 20;
    return 5;
}

int moffatRepeatsFor(int alpha, bool smoke) {
    if (smoke) {
        if (alpha <= 1024) return 500;
        return 20;
    }
    if (alpha <= 1024) return 5000;
    if (alpha == 4096) return 1000;
    if (alpha == 16384) return 200;
    return 30;
}

int ostadzadehRepeatsFor(int alpha, bool smoke) {
    if (smoke) return (alpha <= 1024) ? 5 : 2;
    if (alpha <= 1024) return 200;
    if (alpha == 4096) return 100;
    if (alpha == 16384) return 50;
    return 20;
}

void writeCsv(const std::filesystem::path& path, const std::vector<Exp1Row>& rows) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    if (!out) {
        throw std::runtime_error("Failed to open output CSV: " + path.string());
    }
    out << "alphabet_size,threads,naive_pq_us,seq_moffat_us,omp_ostadzadeh_us,speedup_vs_seq\n";
    out << std::fixed;
    for (const auto& r : rows) {
        out << r.alphabetSize << ","
            << r.threads << ","
            << std::setprecision(2) << r.naivePqUs << ","
            << std::setprecision(2) << r.seqMoffatUs << ","
            << std::setprecision(2) << r.ompOstadzadehUs << ","
            << std::setprecision(4) << r.speedupVsSeq << "\n";
    }
}

void writeMarkdown(const std::filesystem::path& path, const std::vector<Exp1Row>& rows) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    if (!out) {
        throw std::runtime_error("Failed to open output Markdown: " + path.string());
    }
    out << "# Experiment 1: Tree Construction Break-Even (|Sigma| Sweep)\n\n";
    out << "| alphabet_size | threads | naive_pq_us | seq_moffat_us | omp_ostadzadeh_us | speedup_vs_seq |\n";
    out << "| ---: | ---: | ---: | ---: | ---: | ---: |\n";
    out << std::fixed;
    for (const auto& r : rows) {
        out << "| " << r.alphabetSize
            << " | " << r.threads
            << " | " << std::setprecision(2) << r.naivePqUs
            << " | " << std::setprecision(2) << r.seqMoffatUs
            << " | " << std::setprecision(2) << r.ompOstadzadehUs
            << " | " << std::setprecision(4) << r.speedupVsSeq << " |\n";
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
    (void)dataDirStr;

    try {
        int threads = omp_get_max_threads();
        if (threads < 1) threads = 1;
        warmUpOpenMP(threads);

        const std::vector<int> fullAlphas = {64, 256, 1024, 4096, 16384, 65536, 262144};
        const std::vector<int> smokeAlphas = {64, 256, 1024, 4096, 16384};
        const auto& alphas = smoke ? smokeAlphas : fullAlphas;

        std::cout << "=== Exp 1: Huffman Tree Construction Break-Even"
                  << (smoke ? " [SMOKE]" : "") << " (threads=" << threads << ") ===\n";
        std::cout << std::left << std::setw(10) << "|Sigma|"
                  << std::right << std::setw(10) << "Threads"
                  << std::setw(14) << "NaivePQ(us)"
                  << std::setw(14) << "Moffat(us)"
                  << std::setw(16) << "Ostadzadeh(us)"
                  << std::setw(12) << "Speedup"
                  << "  WPL\n";

        std::vector<Exp1Row> rows;
        rows.reserve(alphas.size());

        for (int alpha : alphas) {
            auto freq = makeZipfFreq(alpha);
            std::vector<uint8_t> lenPQ, lenMoffat, lenOmp;

            // Warm-up + exact WPL verification
            buildLengthsNaivePQ(freq.data(), alpha, lenPQ);
            buildLengthsMoffatKatajainen(freq.data(), alpha, lenMoffat);
            buildLengthsOstadzadehOMP(freq.data(), alpha, lenOmp, threads);

            const uint64_t wplPQ = computeWPL(freq.data(), lenPQ, alpha);
            const uint64_t wplM = computeWPL(freq.data(), lenMoffat, alpha);
            const uint64_t wplO = computeWPL(freq.data(), lenOmp, alpha);
            if (wplPQ != wplM || wplM != wplO) {
                std::ostringstream oss;
                oss << "WPL mismatch at alpha=" << alpha
                    << " (PQ=" << wplPQ << ", Moffat=" << wplM << ", Ostadzadeh=" << wplO << ")";
                throw std::runtime_error(oss.str());
            }

            const int repPQ = naiveRepeatsFor(alpha, smoke);
            const int repMoffat = moffatRepeatsFor(alpha, smoke);
            const int repOmp = ostadzadehRepeatsFor(alpha, smoke);
            const size_t mid = static_cast<size_t>(alpha / 2);
            const size_t last = static_cast<size_t>(alpha - 1);

            using Clock = std::chrono::steady_clock;

            uint64_t accPQ = 0;
            auto t0 = Clock::now();
            for (int r = 0; r < repPQ; ++r) {
                buildLengthsNaivePQ(freq.data(), alpha, lenPQ);
                accPQ += static_cast<uint64_t>(lenPQ[0]) + lenPQ[mid] + lenPQ[last];
            }
            auto t1 = Clock::now();
            const double naiveUs = std::chrono::duration<double, std::micro>(t1 - t0).count() / static_cast<double>(repPQ);
            g_sink ^= accPQ;

            uint64_t accM = 0;
            t0 = Clock::now();
            for (int r = 0; r < repMoffat; ++r) {
                buildLengthsMoffatKatajainen(freq.data(), alpha, lenMoffat);
                accM += static_cast<uint64_t>(lenMoffat[0]) + lenMoffat[mid] + lenMoffat[last];
            }
            t1 = Clock::now();
            const double moffatUs = std::chrono::duration<double, std::micro>(t1 - t0).count() / static_cast<double>(repMoffat);
            g_sink ^= accM;

            uint64_t accO = 0;
            t0 = Clock::now();
            for (int r = 0; r < repOmp; ++r) {
                buildLengthsOstadzadehOMP(freq.data(), alpha, lenOmp, threads);
                accO += static_cast<uint64_t>(lenOmp[0]) + lenOmp[mid] + lenOmp[last];
            }
            t1 = Clock::now();
            const double ompUs = std::chrono::duration<double, std::micro>(t1 - t0).count() / static_cast<double>(repOmp);
            g_sink ^= accO;

            const double speedup = (ompUs > 0.0) ? (moffatUs / ompUs) : 0.0;
            rows.push_back(Exp1Row{alpha, threads, naiveUs, moffatUs, ompUs, speedup});

            std::cout << std::left << std::setw(10) << alpha
                      << std::right << std::setw(10) << threads
                      << std::fixed
                      << std::setw(14) << std::setprecision(2) << naiveUs
                      << std::setw(14) << std::setprecision(2) << moffatUs
                      << std::setw(16) << std::setprecision(2) << ompUs
                      << std::setw(11) << std::setprecision(4) << speedup << "x"
                      << "  OK (" << wplM << ")\n";
        }

        if (!smoke) {
            std::filesystem::path outDir = pathFromUtf8(outDirStr);
            writeCsv(outDir / "exp1_tree_breakeven.csv", rows);
            writeMarkdown(outDir / "exp1_tree_breakeven.md", rows);
            std::cout << "Saved: " << (outDir / "exp1_tree_breakeven.csv").string()
                      << " and " << (outDir / "exp1_tree_breakeven.md").string() << "\n";
        } else {
            std::cout << "[SMOKE PASS] Exp 1 verified (no files written; sink=" << g_sink << ").\n";
        }
    } catch (const std::exception& e) {
        std::cerr << "Error in exp1_tree_breakeven: " << e.what() << "\n";
        return 1;
    }

    return 0;
}
