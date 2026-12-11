#include "../include/common.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <omp.h>
#include <queue>
#include <sstream>
#include <string>
#include <vector>

namespace {

using phuff::Xoroshiro128Plus;

constexpr size_t CHUNK_SIZE = 256u * 1024u; // 256 KiB parallel generation chunks

std::filesystem::path cliPath(const char* arg) {
#ifdef _WIN32
    if (!arg || !*arg) return std::filesystem::path();
    int len = static_cast<int>(std::strlen(arg));
    int needed = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, arg, len, nullptr, 0);
    if (needed > 0) {
        std::wstring w(static_cast<size_t>(needed), L'\0');
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, arg, len, &w[0], needed);
        return std::filesystem::path(w);
    }
    return std::filesystem::path(arg);
#else
    return std::filesystem::path(arg ? arg : "");
#endif
}

// Compute exact unconstrained Huffman maximum codeword length from frequencies (for D4 verification).
int computeMaxHuffmanLen(const uint64_t freq[256]) {
    struct Node {
        uint64_t w;
        int left;
        int right;
    };
    std::vector<Node> nodes;
    nodes.reserve(512);
    struct QItem {
        uint64_t w;
        int id;
        bool operator>(const QItem& o) const {
            if (w != o.w) return w > o.w;
            return id > o.id;
        }
    };
    std::priority_queue<QItem, std::vector<QItem>, std::greater<QItem>> pq;
    int active = 0;
    for (int s = 0; s < 256; ++s) {
        if (freq[s] > 0) {
            int id = static_cast<int>(nodes.size());
            nodes.push_back({freq[s], -1, -1});
            pq.push({freq[s], id});
            ++active;
        }
    }
    if (active == 0) return 0;
    if (active == 1) return 1;
    while (pq.size() > 1) {
        QItem a = pq.top(); pq.pop();
        QItem b = pq.top(); pq.pop();
        int id = static_cast<int>(nodes.size());
        nodes.push_back({a.w + b.w, a.id, b.id});
        pq.push({a.w + b.w, id});
    }
    int root = pq.top().id;
    int maxDepth = 0;
    std::vector<std::pair<int, int>> st;
    st.push_back({root, 0});
    while (!st.empty()) {
        auto [u, d] = st.back();
        st.pop_back();
        if (nodes[u].left < 0 && nodes[u].right < 0) {
            if (d > maxDepth) maxDepth = d;
        } else {
            if (nodes[u].left >= 0) st.push_back({nodes[u].left, d + 1});
            if (nodes[u].right >= 0) st.push_back({nodes[u].right, d + 1});
        }
    }
    return maxDepth;
}

// Natural Text / Zipf Corpus Builder (uses bee_movie_script.huffinp if found)
// ============================================================================

struct TextCorpus {
    std::vector<std::string> words;
    std::vector<double> cdf; // empty => uniform index into `words`
    bool fromSample = false;
    std::filesystem::path sampleUsed;
};

TextCorpus buildTextCorpus(const std::filesystem::path& explicitSample, bool explicitRequested) {
    TextCorpus corpus;

    auto tryLoad = [&](const std::filesystem::path& p) -> bool {
        std::error_code ec;
        if (!std::filesystem::exists(p, ec) || !std::filesystem::is_regular_file(p, ec)) {
            return false;
        }
        auto raw = phuff::readFileBytes(p);
        std::string cur;
        for (uint8_t ch : raw) {
            if (ch == '\r' || ch == '\n' || ch == ' ' || ch == '\t') {
                if (!cur.empty()) {
                    corpus.words.push_back(cur);
                    cur.clear();
                }
            } else if (ch >= 33 && ch <= 126) {
                cur.push_back(static_cast<char>(ch));
            }
        }
        if (!cur.empty()) corpus.words.push_back(cur);
        if (corpus.words.size() >= 100) {
            corpus.fromSample = true;
            corpus.sampleUsed = p;
            return true;
        }
        corpus.words.clear();
        return false;
    };

    if (explicitRequested) {
        if (explicitSample == "none" || explicitSample == "NONE") {
            // Fall through to built-in Zipf generator
        } else if (!tryLoad(explicitSample)) {
            throw std::runtime_error("Requested --sample file not found or empty: " + explicitSample.string());
        } else {
            return corpus;
        }
    }

    // Fallback built-in English vocabulary with Zipf weighting P(r) ~ 1 / (r + 2.7)^1.05
    static const char* kFallbackWords[] = {
        "the","be","to","of","and","a","in","that","have","I","it","for","not","on","with","he","as","you",
        "do","at","this","but","his","by","from","they","we","say","her","she","or","an","will","my","one",
        "all","would","there","their","what","so","up","out","if","about","who","get","which","go","me",
        "when","make","can","like","time","no","just","him","know","take","people","into","year","your",
        "good","some","could","them","see","other","than","then","now","look","only","come","its","over",
        "think","also","back","after","use","two","how","our","work","first","well","way","even","new",
        "want","because","any","these","give","day","most","us","data","stream","block","parallel","tree",
        "code","table","entropy","symbol","byte","fast","thread","cache","memory","buffer","state","decode",
        "encode","compress","archive","search","chunk","index","value","count","length","level","branch",
        "signal","frame","packet","record","system","window","clock","scale","speed","ratio","model","check",
        "input","output","header","payload","worker","queue","stack","vector","array","field","order","total",
        "small","large","high","low","long","short","right","left","next","last","first","second","third",
        "true","false","zero","three","four","five","six","seven","eight","nine","ten","hundred","thousand",
        "million","always","never","often","sometimes","maybe","perhaps","while","during","before","under",
        "above","between","through","across","around","behind","inside","outside","near","far","early","late",
        "bright","dark","warm","cold","light","heavy","clear","sharp","quiet","loud","quick","slow","clean",
        "solid","steady","random","uniform","natural","sparse","dense","deep","flat","round","square","exact",
        "simple","complex","modern","classic","local","global","shared","private","static","dynamic","direct",
        "yellow","black","honey","hive","wings","flight","garden","flower","summer","morning","evening","night"
    };
    constexpr size_t nw = sizeof(kFallbackWords) / sizeof(kFallbackWords[0]);
    corpus.words.assign(kFallbackWords, kFallbackWords + nw);
    corpus.cdf.resize(nw);
    double sum = 0.0;
    for (size_t i = 0; i < nw; ++i) {
        double w = 1.0 / std::pow(static_cast<double>(i) + 2.7, 1.05);
        sum += w;
        corpus.cdf[i] = sum;
    }
    for (size_t i = 0; i < nw; ++i) corpus.cdf[i] /= sum;
    corpus.cdf.back() = 1.0;
    return corpus;
}

void generateNaturalZipfChunk(uint8_t* dst, size_t len, uint64_t seed, const TextCorpus& corpus) {
    Xoroshiro128Plus rng(seed);
    size_t pos = 0;
    size_t wordsOnLine = 0;
    size_t lineTarget = 7u + (rng.next64() % 7u);
    const size_t nw = corpus.words.size();
    static const char punct[] = {'.', ',', ',', '!', '?', ';', ':'};

    while (pos < len) {
        size_t idx = 0;
        if (corpus.cdf.empty()) {
            idx = static_cast<size_t>(rng.next64() % nw);
        } else {
            double u = rng.nextDouble();
            idx = static_cast<size_t>(std::lower_bound(corpus.cdf.begin(), corpus.cdf.end(), u) - corpus.cdf.begin());
            if (idx >= nw) idx = nw - 1;
        }
        const std::string& w = corpus.words[idx];
        for (size_t j = 0; j < w.size() && pos < len; ++j) {
            char ch = w[j];
            // Light deterministic perturbation across chunks so every 256 KB block stays distinct
            if (j == 0 && wordsOnLine == 0 && ch >= 'a' && ch <= 'z' && (rng.next64() & 3u) == 0) {
                ch = static_cast<char>(ch - 'a' + 'A');
            }
            dst[pos++] = static_cast<uint8_t>(ch);
        }
        if (pos >= len) break;

        // Occasional numeric tag / punctuation variation (~3% of words)
        uint64_t r = rng.next64();
        if ((r % 40u) == 0 && pos + 2 < len) {
            dst[pos++] = static_cast<uint8_t>(punct[(r >> 8) % sizeof(punct)]);
        } else if ((r % 60u) == 1 && pos + 4 < len) {
            dst[pos++] = ' ';
            dst[pos++] = static_cast<uint8_t>('0' + ((r >> 12) % 10u));
            dst[pos++] = static_cast<uint8_t>('0' + ((r >> 16) % 10u));
        }

        if (pos >= len) break;
        ++wordsOnLine;
        if (wordsOnLine >= lineTarget) {
            dst[pos++] = '\n';
            wordsOnLine = 0;
            lineTarget = 7u + (rng.next64() % 7u);
        } else {
            dst[pos++] = ' ';
        }
    }
}

void generateJsonLogChunk(uint8_t* dst, size_t len, uint64_t seed, uint64_t chunkIdx) {
    Xoroshiro128Plus rng(seed);
    size_t pos = 0;
    uint64_t ts = 1731642000ULL + chunkIdx * 1024ULL;
    char line[160];
    while (pos < len) {
        uint64_t r0 = rng.next64();
        uint64_t r1 = rng.next64();
        ts += 1u + (r0 & 3u);
        uint32_t node = static_cast<uint32_t>((r0 >> 4) % 64u);
        uint32_t lat = static_cast<uint32_t>(10u + ((r0 >> 16) % 990u));
        uint32_t mem = static_cast<uint32_t>(128u + ((r1) % 3968u));
        uint32_t loadInt = static_cast<uint32_t>((r1 >> 16) % 100u);
        int ok = ((r1 >> 32) % 20u) != 0 ? 1 : 0;
        int n = std::snprintf(
            line, sizeof(line),
            "{\"ts\":%llu,\"node\":%u,\"lat\":%u,\"mem\":%u,\"load\":0.%02u,\"ok\":%s}\n",
            static_cast<unsigned long long>(ts), node, lat, mem, loadInt, ok ? "true" : "false");
        size_t copyLen = std::min<size_t>(static_cast<size_t>(n), len - pos);
        std::memcpy(dst + pos, line, copyLen);
        pos += copyLen;
    }
}

void generateBinaryRecordsChunk(uint8_t* dst, size_t len, uint64_t seed, uint64_t chunkIdx) {
    Xoroshiro128Plus rng(seed);
    size_t pos = 0;
    uint32_t recId = static_cast<uint32_t>(chunkIdx * (CHUNK_SIZE / 32u));
    uint8_t rec[32];
    while (pos < len) {
        uint64_t r0 = rng.next64();
        uint64_t r1 = rng.next64();
        rec[0] = 0x52u; rec[1] = 0x45u; rec[2] = 0x43u; rec[3] = 0x01u;
        rec[4] = static_cast<uint8_t>(recId & 0xFFu);
        rec[5] = static_cast<uint8_t>((recId >> 8) & 0xFFu);
        rec[6] = static_cast<uint8_t>((recId >> 16) & 0xFFu);
        rec[7] = static_cast<uint8_t>((recId >> 24) & 0xFFu);
        rec[8]  = static_cast<uint8_t>(r0 & 0x0Fu);
        rec[9]  = static_cast<uint8_t>((r0 >> 8) & 0x07u);
        rec[10] = 0x00u;
        rec[11] = static_cast<uint8_t>((r0 >> 16) & 0x03u);
        for (int k = 12; k < 20; ++k) {
            rec[k] = static_cast<uint8_t>((r0 >> (8 * (k - 12))) & 0x3Fu);
        }
        for (int k = 20; k < 32; ++k) {
            rec[k] = static_cast<uint8_t>(0x10u + ((r1 >> ((k - 20) * 5)) & 0x1Fu));
        }
        size_t copyLen = std::min<size_t>(32u, len - pos);
        std::memcpy(dst + pos, rec, copyLen);
        pos += copyLen;
        ++recId;
    }
}

void generateSparseSensorChunk(uint8_t* dst, size_t len, uint64_t seed) {
    Xoroshiro128Plus rng(seed);
    for (size_t i = 0; i < len; ++i) {
        double u = rng.nextDouble();
        if (u < 0.90) {
            dst[i] = 0x00u;
        } else {
            uint64_t r = rng.next64();
            if ((r & 1u) == 0u) {
                dst[i] = static_cast<uint8_t>(1u + ((r >> 8) % 15u));
            } else {
                dst[i] = static_cast<uint8_t>(16u + ((r >> 16) % 240u));
            }
        }
    }
}

void generateRandomBytesChunk(uint8_t* dst, size_t len, uint64_t seed) {
    Xoroshiro128Plus rng(seed);
    size_t i = 0;
    while (i + 8 <= len) {
        uint64_t v = rng.next64();
        std::memcpy(dst + i, &v, 8);
        i += 8;
    }
    if (i < len) {
        uint64_t v = rng.next64();
        std::memcpy(dst + i, &v, len - i);
    }
}

// ============================================================================
// Dataset Specs & Parallel Driver
// ============================================================================

struct DatasetReport {
    std::string filename;
    size_t bytes = 0;
    int distinctSymbols = 0;
    double entropyBpb = 0.0;
    int maxHuffLen = 0;
    double genSec = 0.0;
};

template <typename ChunkGenFn>
DatasetReport generateAndWriteDataset(const std::filesystem::path& outDir,
                                      const std::string& filename,
                                      size_t totalBytes,
                                      ChunkGenFn&& chunkFn) {
    phuff::Timer timer;
    std::vector<uint8_t> buf(totalBytes);
    size_t numChunks = (totalBytes + CHUNK_SIZE - 1u) / CHUNK_SIZE;

    int maxT = omp_get_max_threads();
    if (maxT < 1) maxT = 1;
    std::vector<std::array<uint64_t, 256>> threadFreq(static_cast<size_t>(maxT));
    for (auto& tf : threadFreq) tf.fill(0);

    #pragma omp parallel for schedule(dynamic, 1)
    for (int64_t c = 0; c < static_cast<int64_t>(numChunks); ++c) {
        int tid = omp_get_thread_num();
        size_t offset = static_cast<size_t>(c) * CHUNK_SIZE;
        size_t len = std::min<size_t>(CHUNK_SIZE, totalBytes - offset);
        uint8_t* ptr = buf.data() + offset;
        chunkFn(ptr, len, static_cast<uint64_t>(c));

        auto& tf = threadFreq[static_cast<size_t>(tid)];
        for (size_t i = 0; i < len; ++i) {
            ++tf[ptr[i]];
        }
    }

    uint64_t totalFreq[256]{};
    for (const auto& tf : threadFreq) {
        for (int s = 0; s < 256; ++s) totalFreq[s] += tf[s];
    }

    int distinct = 0;
    for (int s = 0; s < 256; ++s) {
        if (totalFreq[s] > 0) ++distinct;
    }

    std::filesystem::path outPath = outDir / filename;
    if (!phuff::writeFileBytes(outPath, buf.data(), buf.size())) {
        throw std::runtime_error("Failed to write dataset: " + outPath.string());
    }

    DatasetReport rep;
    rep.filename = filename;
    rep.bytes = totalBytes;
    rep.distinctSymbols = distinct;
    rep.entropyBpb = phuff::computeEntropy(totalFreq, totalBytes);
    rep.maxHuffLen = computeMaxHuffmanLen(totalFreq);
    rep.genSec = timer.elapsed();
    return rep;
}

bool shouldInclude(const std::string& filename, const std::vector<std::string>& filters) {
    if (filters.empty()) return true;
    for (const auto& f : filters) {
        if (filename == f || filename.rfind(f, 0) == 0) return true;
    }
    return false;
}

std::vector<std::string> splitCommaList(const std::string& s) {
    std::vector<std::string> res;
    std::stringstream ss(s);
    std::string item;
    while (std::getline(ss, item, ',')) {
        if (!item.empty()) res.push_back(item);
    }
    return res;
}

void printUsage(const char* prog) {
    std::cout << "Usage: " << prog << " [options]\n"
              << "Options:\n"
              << "  --out-dir <dir>      Output directory for .bin datasets (default: data)\n"
              << "  --size-mb <N>        Size in MiB for D1..D4 and D5_* (default: 64)\n"
              << "  --scaling-mb <M>     Size in MiB for D2_128mb.bin and D3_128mb.bin (default: 128; 0 disables)\n"
              << "  --sample <path>      Optional path to bee_movie_script.huffinp\n"
              << "  --only <list>        Comma-separated dataset name/prefix filter (e.g. D1,D5_skew_p99)\n"
              << "  --help               Show this help\n";
}

} // namespace

int main(int argc, char** argv) {
    std::filesystem::path outDir = "data";
    size_t sizeMb = 64;
    size_t scalingMb = 128;
    std::filesystem::path samplePath;
    bool explicitSample = false;
    std::vector<std::string> onlyFilters;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--help" || arg == "-h") {
            printUsage(argv[0]);
            return 0;
        } else if (arg == "--out-dir" && i + 1 < argc) {
            outDir = cliPath(argv[++i]);
        } else if (arg == "--size-mb" && i + 1 < argc) {
            sizeMb = static_cast<size_t>(std::stoull(argv[++i]));
        } else if (arg == "--scaling-mb" && i + 1 < argc) {
            scalingMb = static_cast<size_t>(std::stoull(argv[++i]));
        } else if (arg == "--sample" && i + 1 < argc) {
            samplePath = cliPath(argv[++i]);
            explicitSample = true;
        } else if (arg == "--only" && i + 1 < argc) {
            onlyFilters = splitCommaList(argv[++i]);
        } else {
            std::cerr << "Unknown or incomplete argument: " << arg << "\n";
            printUsage(argv[0]);
            return 1;
        }
    }


    try {
        std::filesystem::create_directories(outDir);
        TextCorpus corpus = buildTextCorpus(samplePath, explicitSample);
        if (corpus.fromSample) {
            std::cout << "Loaded text sample: " << corpus.sampleUsed.string()
                      << " (" << corpus.words.size() << " word tokens)\n";
        } else {
            std::cout << "Using built-in English Zipf corpus (" << corpus.words.size() << " words)\n";
        }

        const size_t baseBytes = sizeMb * 1024ULL * 1024ULL;
        const size_t scaleBytes = scalingMb * 1024ULL * 1024ULL;
        std::vector<DatasetReport> reports;

        // D1_uniform_random.bin: Uniform printable ASCII [32..126] (95 symbols, H ~ 6.57 bits/B)
        if (shouldInclude("D1_uniform_random.bin", onlyFilters)) {
            reports.push_back(generateAndWriteDataset(
                outDir, "D1_uniform_random.bin", baseBytes,
                [](uint8_t* dst, size_t len, uint64_t chunkIdx) {
                    Xoroshiro128Plus rng(0xD100000000000001ULL ^ (chunkIdx * 0x9E3779B97F4A7C15ULL));
                    for (size_t i = 0; i < len; ++i) {
                        uint64_t r = static_cast<uint32_t>(rng.next64());
                        dst[i] = static_cast<uint8_t>(32u + ((r * 95ULL) >> 32));
                    }
                }));
        }

        // D2_natural_zipf.bin: Natural English text / Zipf distribution (H ~ 4.5-4.8 bits/B)
        if (shouldInclude("D2_natural_zipf.bin", onlyFilters)) {
            reports.push_back(generateAndWriteDataset(
                outDir, "D2_natural_zipf.bin", baseBytes,
                [&](uint8_t* dst, size_t len, uint64_t chunkIdx) {
                    uint64_t seed = 0xD200000000000002ULL ^ (chunkIdx * 0x9E3779B97F4A7C15ULL);
                    generateNaturalZipfChunk(dst, len, seed, corpus);
                }));
        }

        // D3_heterogeneous_tar.bin: 512 KB regimes cycling across 5 sharply distinct distributions
        if (shouldInclude("D3_heterogeneous_tar.bin", onlyFilters)) {
            reports.push_back(generateAndWriteDataset(
                outDir, "D3_heterogeneous_tar.bin", baseBytes,
                [&](uint8_t* dst, size_t len, uint64_t chunkIdx) {
                    uint64_t seed = 0xD300000000000003ULL ^ (chunkIdx * 0x9E3779B97F4A7C15ULL);
                    uint64_t regime = (chunkIdx / 2u) % 5u; // 2 * 256 KB = 512 KB per regime
                    if (regime == 0) {
                        generateNaturalZipfChunk(dst, len, seed, corpus);
                    } else if (regime == 1) {
                        generateJsonLogChunk(dst, len, seed, chunkIdx);
                    } else if (regime == 2) {
                        generateBinaryRecordsChunk(dst, len, seed, chunkIdx);
                    } else if (regime == 3) {
                        generateSparseSensorChunk(dst, len, seed);
                    } else {
                        generateRandomBytesChunk(dst, len, seed);
                    }
                }));
        }

        // D4_pathological_deep.bin: Exponential/Fibonacci-like weights over 96 symbols -> Huffman depth ~20-23
        if (shouldInclude("D4_pathological_deep.bin", onlyFilters)) {
            std::array<double, 96> cdf{};
            double weights[96]{};
            double wSum = 0.0;
            for (int k = 0; k < 96; ++k) {
                if (k < 15) {
                    weights[k] = std::pow(0.50, k);
                } else {
                    // Tail sum sits around 2^-15 and decays gently across 81 symbols down to ~2^-22
                    weights[k] = std::pow(0.50, 15) * 0.032 * std::pow(0.97, k - 15);
                }
                wSum += weights[k];
            }
            double acc = 0.0;
            for (int k = 0; k < 96; ++k) {
                acc += weights[k] / wSum;
                cdf[k] = acc;
            }
            cdf[95] = 1.0;

            reports.push_back(generateAndWriteDataset(
                outDir, "D4_pathological_deep.bin", baseBytes,
                [&](uint8_t* dst, size_t len, uint64_t chunkIdx) {
                    Xoroshiro128Plus rng(0xD400000000000004ULL ^ (chunkIdx * 0x9E3779B97F4A7C15ULL));
                    for (size_t i = 0; i < len; ++i) {
                        double u = rng.nextDouble();
                        int sym = static_cast<int>(std::lower_bound(cdf.begin(), cdf.end(), u) - cdf.begin());
                        if (sym >= 96) sym = 95;
                        dst[i] = static_cast<uint8_t>(sym);
                    }
                }));
        }

        // D5_skew_p*.bin: p0 in {0.50, 0.70, 0.85, 0.95, 0.99}, 1-p0 spread over [1..15] via 1/k^2
        struct SkewSpec {
            const char* name;
            double p0;
            uint64_t salt;
        };
        const SkewSpec skewSpecs[] = {
            {"D5_skew_p50.bin", 0.50, 0xD550000000000050ULL},
            {"D5_skew_p70.bin", 0.70, 0xD570000000000070ULL},
            {"D5_skew_p85.bin", 0.85, 0xD585000000000085ULL},
            {"D5_skew_p95.bin", 0.95, 0xD595000000000095ULL},
            {"D5_skew_p99.bin", 0.99, 0xD599000000000099ULL},
        };
        for (const auto& sp : skewSpecs) {
            if (!shouldInclude(sp.name, onlyFilters)) continue;
            std::array<double, 16> cdf{};
            cdf[0] = sp.p0;
            double tailNorm = 0.0;
            for (int k = 1; k <= 15; ++k) tailNorm += 1.0 / static_cast<double>(k * k);
            double acc = sp.p0;
            for (int k = 1; k <= 15; ++k) {
                acc += (1.0 - sp.p0) * ((1.0 / static_cast<double>(k * k)) / tailNorm);
                cdf[k] = acc;
            }
            cdf[15] = 1.0;

            reports.push_back(generateAndWriteDataset(
                outDir, sp.name, baseBytes,
                [&](uint8_t* dst, size_t len, uint64_t chunkIdx) {
                    Xoroshiro128Plus rng(sp.salt ^ (chunkIdx * 0x9E3779B97F4A7C15ULL));
                    for (size_t i = 0; i < len; ++i) {
                        double u = rng.nextDouble();
                        if (u < cdf[0]) {
                            dst[i] = 0u;
                        } else {
                            uint8_t sym = 15u;
                            for (uint8_t k = 1; k < 15; ++k) {
                                if (u < cdf[k]) {
                                    sym = k;
                                    break;
                                }
                            }
                            dst[i] = sym;
                        }
                    }
                }));
        }

        // Scaling 128 MiB datasets (D2_128mb.bin and D3_128mb.bin)
        if (scaleBytes > 0) {
            if (shouldInclude("D2_128mb.bin", onlyFilters)) {
                reports.push_back(generateAndWriteDataset(
                    outDir, "D2_128mb.bin", scaleBytes,
                    [&](uint8_t* dst, size_t len, uint64_t chunkIdx) {
                        uint64_t seed = 0xD212800000000002ULL ^ (chunkIdx * 0x9E3779B97F4A7C15ULL);
                        generateNaturalZipfChunk(dst, len, seed, corpus);
                    }));
            }
            if (shouldInclude("D3_128mb.bin", onlyFilters)) {
                reports.push_back(generateAndWriteDataset(
                    outDir, "D3_128mb.bin", scaleBytes,
                    [&](uint8_t* dst, size_t len, uint64_t chunkIdx) {
                        uint64_t seed = 0xD312800000000003ULL ^ (chunkIdx * 0x9E3779B97F4A7C15ULL);
                        uint64_t regime = (chunkIdx / 2u) % 5u;
                        if (regime == 0) {
                            generateNaturalZipfChunk(dst, len, seed, corpus);
                        } else if (regime == 1) {
                            generateJsonLogChunk(dst, len, seed, chunkIdx);
                        } else if (regime == 2) {
                            generateBinaryRecordsChunk(dst, len, seed, chunkIdx);
                        } else if (regime == 3) {
                            generateSparseSensorChunk(dst, len, seed);
                        } else {
                            generateRandomBytesChunk(dst, len, seed);
                        }
                    }));
            }
        }

        std::cout << "\nDataset Generation Summary (outDir = " << outDir.string() << "):\n";
        std::cout << std::left << std::setw(26) << "File"
                  << std::right << std::setw(12) << "Bytes"
                  << std::setw(10) << "Symbols"
                  << std::setw(12) << "H(X) b/B"
                  << std::setw(12) << "MaxHuff"
                  << std::setw(10) << "Time(s)" << "\n";
        std::cout << std::string(82, '-') << "\n";
        for (const auto& r : reports) {
            std::cout << std::left << std::setw(26) << r.filename
                      << std::right << std::setw(12) << r.bytes
                      << std::setw(10) << r.distinctSymbols
                      << std::setw(12) << std::fixed << std::setprecision(4) << r.entropyBpb
                      << std::setw(12) << r.maxHuffLen
                      << std::setw(10) << std::setprecision(3) << r.genSec << "\n";
        }

    } catch (const std::exception& e) {
        std::cerr << "Error: " << e.what() << "\n";
        return 1;
    }

    return 0;
}
