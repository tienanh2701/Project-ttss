#include "common.hpp"
#include "format_phuff.hpp"
#include "histogram.hpp"
#include "tree_builder.hpp"
#include "canonical_lut.hpp"
#include "encoder.hpp"
#include "decoder.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace phuff;

namespace {

int g_passCount = 0;

#define CHECK(cond)                                                                      \
    do {                                                                                 \
        if (!(cond)) {                                                                   \
            std::cerr << "FAIL at line " << __LINE__ << ": " << #cond << "\n";           \
            std::abort();                                                                \
        }                                                                                \
    } while (0)

uint64_t computeWPL(const uint64_t* freq, const std::vector<uint8_t>& lengths, int alphabetSize) {
    uint64_t wpl = 0;
    for (int s = 0; s < alphabetSize; ++s) {
        if (freq[s] > 0) {
            CHECK(lengths[static_cast<size_t>(s)] > 0);
            wpl += freq[s] * static_cast<uint64_t>(lengths[static_cast<size_t>(s)]);
        } else {
            CHECK(lengths[static_cast<size_t>(s)] == 0);
        }
    }
    return wpl;
}

void verifyKraftExact(const uint64_t* freq, const uint8_t* lengths, int alphabetSize) {
    int active = 0;
    int maxLen = 0;
    for (int s = 0; s < alphabetSize; ++s) {
        if (freq[s] > 0) {
            ++active;
            CHECK(lengths[s] >= 1);
            if (lengths[s] > maxLen) maxLen = lengths[s];
        } else {
            CHECK(lengths[s] == 0);
        }
    }
    if (active == 0) return;
    if (active == 1) {
        for (int s = 0; s < alphabetSize; ++s) {
            if (freq[s] > 0) CHECK(lengths[s] == 1);
        }
        return;
    }
    if (maxLen <= 62) {
        uint64_t scaledSum = 0;
        for (int s = 0; s < alphabetSize; ++s) {
            if (freq[s] > 0) {
                scaledSum += (1ULL << (maxLen - lengths[s]));
            }
        }
        CHECK(scaledSum == (1ULL << maxLen));
    } else {
        long double kraft = 0.0L;
        for (int s = 0; s < alphabetSize; ++s) {
            if (freq[s] > 0) {
                kraft += std::ldexp(1.0L, -static_cast<int>(lengths[s]));
            }
        }
        CHECK(std::fabsl(kraft - 1.0L) < 1e-12L);
    }
}

void verifyPrefixFreeCodes(const uint8_t* lengths, const CodeEntry* codes, int alphabetSize) {
    int active = 0;
    for (int s = 0; s < alphabetSize; ++s) {
        if (lengths[s] > 0) {
            ++active;
            CHECK(codes[s].len == lengths[s]);
            if (codes[s].len < 64) {
                CHECK((codes[s].code >> codes[s].len) == 0ULL);
            }
        } else {
            CHECK(codes[s].len == 0);
        }
    }
    if (active <= 1) return;

    // Check sorted canonical prefixes have no prefix conflict
    std::vector<std::pair<uint64_t, uint8_t>> entries;
    entries.reserve(static_cast<size_t>(active));
    for (int s = 0; s < alphabetSize; ++s) {
        if (codes[s].len > 0) {
            entries.emplace_back(codes[s].code, codes[s].len);
        }
    }
    // Sort by (len, code) which matches canonical generation order
    std::sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) {
        if (a.second != b.second) return a.second < b.second;
        return a.first < b.first;
    });
    // Left-align in 64-bit integer to verify strictly increasing non-overlapping intervals
    uint64_t prevEnd = 0;
    for (const auto& e : entries) {
        const uint64_t start = (e.second == 64) ? e.first : (e.first << (64 - e.second));
        const uint64_t span = (e.second == 64) ? 1ULL : (1ULL << (64 - e.second));
        CHECK(start >= prevEnd);
        prevEnd = start + span;
    }
}

size_t expectedHuffmanSymbolCount(const PHuffArchive& ar) {
    if (ar.header.originalSize == 0) return 0;
    size_t count = 0;
    for (uint32_t b = 0; b < ar.header.numBlocks; ++b) {
        const size_t start = static_cast<size_t>(b) * ar.header.blockSize;
        const size_t len = std::min<size_t>(ar.header.blockSize, ar.header.originalSize - start);
        if ((ar.index[b].flags & (BLOCK_FLAG_RAW | BLOCK_FLAG_RLE_SINGLE)) == 0) {
            count += len;
        }
    }
    return count;
}

void testHistograms() {
    std::cout << "[Test] Histograms (Seq vs Seq4Way vs OMP4Way)...\n";
    uint64_t fSeq[256], f4Seq[256], fOmp[256];

    // Empty
    countFrequencySeq(nullptr, 0, fSeq);
    countFrequencySeq4Way(nullptr, 0, f4Seq);
    countFrequencyOMP4Way(nullptr, 0, fOmp, 4);
    for (int s = 0; s < 256; ++s) {
        CHECK(fSeq[s] == 0 && f4Seq[s] == 0 && fOmp[s] == 0);
    }

    // Odd sizes around threshold 4096
    Xoroshiro128Plus rng(12345);
    for (size_t sz : {size_t(1), size_t(3), size_t(7), size_t(63), size_t(4095), size_t(4096), size_t(4097), size_t(200000)}) {
        std::vector<uint8_t> buf(sz);
        for (size_t i = 0; i < sz; ++i) {
            buf[i] = static_cast<uint8_t>(rng.next64() & 0xFFu);
        }
        countFrequencySeq(buf.data(), sz, fSeq);
        countFrequencySeq4Way(buf.data(), sz, f4Seq);
        for (int th : {1, 2, 4, 8}) {
            countFrequencyOMP4Way(buf.data(), sz, fOmp, th);
            uint64_t sum = 0;
            for (int s = 0; s < 256; ++s) {
                CHECK(fSeq[s] == f4Seq[s]);
                CHECK(fSeq[s] == fOmp[s]);
                sum += fOmp[s];
            }
            CHECK(sum == sz);
        }
    }

    // 1,000,000 identical bytes (STL forwarding stress)
    std::vector<uint8_t> same(1000000, static_cast<uint8_t>('A'));
    countFrequencySeq(same.data(), same.size(), fSeq);
    countFrequencyOMP4Way(same.data(), same.size(), fOmp, 8);
    CHECK(fSeq['A'] == 1000000ULL && fOmp['A'] == 1000000ULL);
    for (int s = 0; s < 256; ++s) {
        if (s != 'A') CHECK(fSeq[s] == 0 && fOmp[s] == 0);
    }
    ++g_passCount;
}

void testTreeBuildersAndWPL() {
    std::cout << "[Test] Tree builders (MoffatKatajainen vs OstadzadehOMP & Package-Merge)...\n";

    // m = 0 and m = 1
    {
        std::vector<uint64_t> f0(256, 0);
        std::vector<uint8_t> lM, lO;
        buildLengthsMoffatKatajainen(f0.data(), 256, lM);
        buildLengthsOstadzadehOMP(f0.data(), 256, lO, 4);
        for (int s = 0; s < 256; ++s) CHECK(lM[s] == 0 && lO[s] == 0);

        f0[42] = 777;
        buildLengthsMoffatKatajainen(f0.data(), 256, lM);
        buildLengthsOstadzadehOMP(f0.data(), 256, lO, 4);
        CHECK(lM[42] == 1 && lO[42] == 1);
        for (int s = 0; s < 256; ++s) {
            if (s != 42) CHECK(lM[s] == 0 && lO[s] == 0);
        }
    }

    // Compare WPL across alphabetSize = 64, 256, 4096, 16384, 262144
    Xoroshiro128Plus rng(99999);
    for (int alpha : {64, 256, 4096, 16384, 262144}) {
        // Test 1: Zipf-like skewed distribution
        std::vector<uint64_t> freq(static_cast<size_t>(alpha), 0);
        for (int s = 0; s < alpha; ++s) {
            if ((s % 13) == 0 && alpha >= 64) {
                freq[static_cast<size_t>(s)] = 0; // include zero-frequency symbols
            } else {
                freq[static_cast<size_t>(s)] = static_cast<uint64_t>(1000000.0 / (1.0 + s)) + 1ULL;
            }
        }
        // Test 2: Random distribution with lots of ties
        std::vector<uint64_t> freqRand(static_cast<size_t>(alpha), 0);
        for (int s = 0; s < alpha; ++s) {
            freqRand[static_cast<size_t>(s)] = (rng.next64() % 10000ULL) + 1ULL;
        }

        for (const auto& fvec : {freq, freqRand}) {
            std::vector<uint8_t> lenM, lenO;
            buildLengthsMoffatKatajainen(fvec.data(), alpha, lenM);
            uint64_t wplM = computeWPL(fvec.data(), lenM, alpha);
            verifyKraftExact(fvec.data(), lenM.data(), alpha);

            if (alpha <= 4096) {
                std::vector<uint8_t> lenPQ;
                buildLengthsNaivePQ(fvec.data(), alpha, lenPQ);
                uint64_t wplPQ = computeWPL(fvec.data(), lenPQ, alpha);
                verifyKraftExact(fvec.data(), lenPQ.data(), alpha);
                CHECK(wplPQ == wplM);
            }

            for (int th : {1, 2, 4, 8}) {
                buildLengthsOstadzadehOMP(fvec.data(), alpha, lenO, th);
                uint64_t wplO = computeWPL(fvec.data(), lenO, alpha);
                verifyKraftExact(fvec.data(), lenO.data(), alpha);
                CHECK(wplM == wplO);
            }
        }
    }

    // Package-Merge on pathological Fibonacci distribution (m = 28 -> unconstrained maxLen = 27)
    {
        uint64_t fibFreq[256] = {};
        uint64_t a = 1, b = 1;
        for (int i = 0; i < 28; ++i) {
            fibFreq[i * 7] = a;
            uint64_t c = a + b;
            a = b;
            b = c;
        }
        std::vector<uint8_t> unconstrained;
        buildLengthsMoffatKatajainen(fibFreq, 256, unconstrained);
        int maxUnconstrained = *std::max_element(unconstrained.begin(), unconstrained.end());
        CHECK(maxUnconstrained == 27);

        uint8_t limited[256] = {};
        limitLengthsPackageMerge(fibFreq, limited, 20);
        verifyKraftExact(fibFreq, limited, 256);
        int maxLimited = *std::max_element(limited, limited + 256);
        CHECK(maxLimited <= 20 && maxLimited > 15);

        // Verify Package-Merge preserves exact unconstrained WPL when maxLen >= maxUnconstrained
        uint8_t unlimitedViaPM[256] = {};
        limitLengthsPackageMerge(fibFreq, unlimitedViaPM, 28);
        verifyKraftExact(fibFreq, unlimitedViaPM, 256);
        uint64_t wplUnc = computeWPL(fibFreq, unconstrained, 256);
        std::vector<uint8_t> pmVec(unlimitedViaPM, unlimitedViaPM + 256);
        uint64_t wplPM = computeWPL(fibFreq, pmVec, 256);
        CHECK(wplUnc == wplPM);
    }

    // Package-Merge tight limit: m = 256, maxLen = 8 => every symbol MUST have length 8
    {
        uint64_t skewed256[256];
        for (int i = 0; i < 256; ++i) {
            skewed256[i] = static_cast<uint64_t>(i + 1) * static_cast<uint64_t>(i + 1);
        }
        uint8_t len8[256] = {};
        limitLengthsPackageMerge(skewed256, len8, 8);
        for (int i = 0; i < 256; ++i) {
            CHECK(len8[i] == 8);
        }
        verifyKraftExact(skewed256, len8, 256);
    }

    // Package-Merge on m = 5, maxLen = 3 (check optimal WPL against exhaustive valid Kraft codes)
    {
        uint64_t f5[256] = {};
        f5[0] = 1; f5[1] = 1; f5[2] = 2; f5[3] = 3; f5[4] = 100;
        uint8_t l5[256] = {};
        limitLengthsPackageMerge(f5, l5, 3);
        verifyKraftExact(f5, l5, 256);
        for (int i = 0; i < 5; ++i) CHECK(l5[i] >= 1 && l5[i] <= 3);
        // Best possible under maxLen=3 for [1,1,2,3,100]: lengths [3,3,3,3,1]?
        // Kraft sum: 1/2 + 4*(1/8) = 1.0 -> WPL = 100*1 + (1+1+2+3)*3 = 121.
        // Wait: [1, 2, 3, 3]? 1/2 + 1/4 + 1/8 + 1/8 = 1 (only 4 leaves).
        // With 5 leaves & maxLen=3: 1/2 + 4*(1/8) = 121, or 1/4 + 1/4 + 1/4 + 1/8 + 1/8 = 100*2 + 3*2 + 2*2 + 1*3 + 1*3 = 216.
        uint64_t cost = f5[0]*l5[0] + f5[1]*l5[1] + f5[2]*l5[2] + f5[3]*l5[3] + f5[4]*l5[4];
        CHECK(cost == 121ULL);
    }

    ++g_passCount;
}

void testRoundTripAllModes(const std::string& label, const std::vector<uint8_t>& input, uint32_t blockSize, bool expectL2Hits = false) {
    std::cout << "[Test] Round-trip '" << label << "' (n=" << input.size() << ", bs=" << blockSize << ")...\n";

    std::vector<uint8_t> decoded;
    double dt = 0.0;
    PhaseTimings pt;

    // 1. Naive Seq
    {
        PHuffArchive ar;
        encodeNaiveSeq(input.data(), input.size(), ar, pt);
        CHECK(ar.header.mode == static_cast<uint8_t>(PHuffMode::NAIVE_TREE));
        decodeNaiveSeq(ar, decoded, dt);
        CHECK(verifyBuffersEqual(input.data(), input.size(), decoded.data(), decoded.size()));
    }

    // 2A. Canon Seq (Ostadzadeh OMP)
    {
        PHuffArchive ar;
        encodeCanonSeq(input.data(), input.size(), true, 4, blockSize, ar, pt);
        CHECK(ar.header.mode == static_cast<uint8_t>(PHuffMode::GLOBAL_TREE));

        uint64_t l1 = 0, l2 = 0;
        decodePHuffWithLUT(ar, 1, 10, true, decoded, dt, &l1, &l2);
        CHECK(verifyBuffersEqual(input.data(), input.size(), decoded.data(), decoded.size()));
        CHECK(l1 + l2 == expectedHuffmanSymbolCount(ar));

        decodePHuffWithLUT(ar, 4, 10, false, decoded, dt);
        CHECK(verifyBuffersEqual(input.data(), input.size(), decoded.data(), decoded.size()));

        decodeGlobalCanonicalScan(ar, decoded, dt);
        CHECK(verifyBuffersEqual(input.data(), input.size(), decoded.data(), decoded.size()));

        size_t ptrTreeBytes = 0;
        decodeGlobalPointerTree(ar, decoded, dt, &ptrTreeBytes);
        CHECK(verifyBuffersEqual(input.data(), input.size(), decoded.data(), decoded.size()));

        int maxCodeLen = *std::max_element(ar.globalLengths.begin(), ar.globalLengths.end());
        if (maxCodeLen > 0) {
            decodeGlobalOneLevelLUT(ar, maxCodeLen, decoded, dt);
            CHECK(verifyBuffersEqual(input.data(), input.size(), decoded.data(), decoded.size()));
        }
    }

    // 2B. Canon Seq (Moffat-Katajainen)
    {
        PHuffArchive ar;
        encodeCanonSeq(input.data(), input.size(), false, 1, blockSize, ar, pt);
        decodePHuffWithLUT(ar, 1, 10, false, decoded, dt);
        CHECK(verifyBuffersEqual(input.data(), input.size(), decoded.data(), decoded.size()));
        decodePHuffWithLUT(ar, 4, 10, false, decoded, dt);
        CHECK(verifyBuffersEqual(input.data(), input.size(), decoded.data(), decoded.size()));
    }

    // 3. Global Parallel
    {
        PHuffArchive ar;
        encodeGlobalParallel(input.data(), input.size(), blockSize, 4, ar, pt);
        CHECK(ar.header.mode == static_cast<uint8_t>(PHuffMode::GLOBAL_TREE));

        const size_t expectedHuffSyms = expectedHuffmanSymbolCount(ar);
        for (int k1 : {8, 10, 12}) {
            for (int th : {1, 4}) {
                uint64_t l1 = 0, l2 = 0;
                decodePHuffWithLUT(ar, th, k1, true, decoded, dt, &l1, &l2);
                CHECK(verifyBuffersEqual(input.data(), input.size(), decoded.data(), decoded.size()));
                CHECK(l1 + l2 == expectedHuffSyms);
                if (expectL2Hits) {
                    CHECK(l2 > 0);
                }
            }
        }

        decodeGlobalCanonicalScan(ar, decoded, dt);
        CHECK(verifyBuffersEqual(input.data(), input.size(), decoded.data(), decoded.size()));

        size_t ptrTreeBytes = 0;
        decodeGlobalPointerTree(ar, decoded, dt, &ptrTreeBytes);
        CHECK(verifyBuffersEqual(input.data(), input.size(), decoded.data(), decoded.size()));

        if (expectL2Hits) {
            // OneLevelLUT with kBits=12 must reject maxLen > 12 (our D4 data has maxLen == 20)
            OneLevelLUT smallLut;
            CHECK(!smallLut.build(ar.globalLengths.data(), 12));
            bool threw = false;
            try {
                decodeGlobalOneLevelLUT(ar, 12, decoded, dt);
            } catch (const std::exception&) {
                threw = true;
            }
            CHECK(threw);

            decodeGlobalOneLevelLUT(ar, 20, decoded, dt);
            CHECK(verifyBuffersEqual(input.data(), input.size(), decoded.data(), decoded.size()));
        }
    }

    // 4. Block-Adaptive Parallel
    {
        PHuffArchive ar;
        encodeBlockAdaptiveParallel(input.data(), input.size(), blockSize, 4, ar, pt);
        CHECK(ar.header.mode == static_cast<uint8_t>(PHuffMode::BLOCK_TREE));

        const size_t expectedHuffSyms = expectedHuffmanSymbolCount(ar);
        for (int k1 : {8, 10, 12}) {
            for (int th : {1, 4}) {
                uint64_t l1 = 0, l2 = 0;
                decodePHuffWithLUT(ar, th, k1, true, decoded, dt, &l1, &l2);
                CHECK(verifyBuffersEqual(input.data(), input.size(), decoded.data(), decoded.size()));
                CHECK(l1 + l2 == expectedHuffSyms);
                if (expectL2Hits) {
                    CHECK(l2 > 0);
                }
            }
        }
    }

    ++g_passCount;
}

void testAllEdgeCases() {
    // 1. 0-byte empty buffer
    testRoundTripAllModes("empty_0B", {}, 4096);

    // 2. 1-byte single byte (including 0x00, 0x1A, 0x5A)
    testRoundTripAllModes("single_0x5A", {0x5A}, 4096);
    testRoundTripAllModes("single_0x00", {0x00}, 4096);
    testRoundTripAllModes("single_0x1A", {0x1A}, 4096);

    // 3. 1,000,000 identical bytes ('A')
    {
        std::vector<uint8_t> same(1000000, static_cast<uint8_t>('A'));
        testRoundTripAllModes("1M_identical_A", same, 262144);

        // Explicitly confirm RLE_SINGLE triggered in BLOCK_TREE
        PHuffArchive ar;
        PhaseTimings pt;
        encodeBlockAdaptiveParallel(same.data(), same.size(), 262144, 4, ar, pt);
        CHECK(ar.header.numBlocks == 4);
        for (const auto& e : ar.index) {
            CHECK((e.flags & BLOCK_FLAG_RLE_SINGLE) != 0);
            CHECK(e.compBytes == 1);
        }
    }

    // 4. All 256 byte values including 0x00, \r\n, 0x1A (Ctrl+Z)
    {
        std::vector<uint8_t> all256(256);
        for (int i = 0; i < 256; ++i) all256[static_cast<size_t>(i)] = static_cast<uint8_t>(i);
        testRoundTripAllModes("all_256_bytes_exact", all256, 4096);

        std::vector<uint8_t> textAndBinary;
        textAndBinary.reserve(32768);
        for (int rep = 0; rep < 64; ++rep) {
            textAndBinary.insert(textAndBinary.end(), all256.begin(), all256.end());
            const char* crlf = "\r\n\x1A\x00hello\r\n";
            textAndBinary.insert(textAndBinary.end(), crlf, crlf + 11);
        }
        testRoundTripAllModes("all_256_with_CRLF_0x1A_0x00", textAndBinary, 4096);
    }

    // 5. Boundary sizes: blockSize - 1, blockSize, blockSize + 1
    {
        Xoroshiro128Plus rng(2026);
        auto makeSkewed = [&](size_t n) {
            std::vector<uint8_t> v(n);
            for (size_t i = 0; i < n; ++i) {
                uint64_t r = rng.next64() % 100;
                if (r < 50) v[i] = 'a';
                else if (r < 80) v[i] = 'b';
                else if (r < 95) v[i] = 'c';
                else v[i] = static_cast<uint8_t>('d' + (r % 10));
            }
            return v;
        };
        for (uint32_t bs : {4096u, 262144u}) {
            testRoundTripAllModes("boundary_bs-1", makeSkewed(bs - 1), bs);
            testRoundTripAllModes("boundary_bs", makeSkewed(bs), bs);
            testRoundTripAllModes("boundary_bs+1", makeSkewed(bs + 1), bs);
        }
    }

    // 6. Uncompressible pure random data (verify BLOCK_FLAG_RAW triggers)
    {
        Xoroshiro128Plus rng(777777);
        std::vector<uint8_t> rnd(600000);
        for (size_t i = 0; i < rnd.size(); ++i) {
            rnd[i] = static_cast<uint8_t>(rng.next64() >> 56);
        }
        testRoundTripAllModes("pure_random_600KB", rnd, 262144);

        PHuffArchive arGlobal, arBlock;
        PhaseTimings pt;
        encodeGlobalParallel(rnd.data(), rnd.size(), 262144, 4, arGlobal, pt);
        encodeBlockAdaptiveParallel(rnd.data(), rnd.size(), 262144, 4, arBlock, pt);
        bool sawRawGlobal = false, sawRawBlock = false;
        for (const auto& e : arGlobal.index) if (e.flags & BLOCK_FLAG_RAW) sawRawGlobal = true;
        for (const auto& e : arBlock.index) if (e.flags & BLOCK_FLAG_RAW) sawRawBlock = true;
        CHECK(sawRawGlobal);
        CHECK(sawRawBlock);
    }

    // 7. Pathological deep distribution (D4 Fibonacci style: unconstrained len > 20, L2 hits > 0)
    {
        std::vector<uint8_t> d4;
        uint64_t f1 = 1, f2 = 1;
        // 26 symbols -> sum = F_28 - 1 = 317,810 bytes; unconstrained depth = 25 > 20!
        std::vector<uint64_t> counts(26);
        for (int i = 0; i < 26; ++i) {
            counts[static_cast<size_t>(i)] = f1;
            uint64_t nxt = f1 + f2;
            f1 = f2;
            f2 = nxt;
        }
        for (int i = 0; i < 26; ++i) {
            d4.insert(d4.end(), static_cast<size_t>(counts[static_cast<size_t>(i)]), static_cast<uint8_t>(i * 9));
        }
        // Deterministic shuffle so symbols are spread across all blocks
        Xoroshiro128Plus rng(424242);
        for (size_t i = d4.size() - 1; i > 0; --i) {
            size_t j = static_cast<size_t>(rng.next64() % (i + 1));
            std::swap(d4[i], d4[j]);
        }

        // Verify unconstrained lengths exceed 20 before Package-Merge
        uint64_t freq[256];
        countFrequencySeq(d4.data(), d4.size(), freq);
        std::vector<uint8_t> uncLens;
        buildLengthsMoffatKatajainen(freq, 256, uncLens);
        int maxUnc = *std::max_element(uncLens.begin(), uncLens.end());
        CHECK(maxUnc > 20);

        testRoundTripAllModes("D4_Fibonacci_deep_distribution", d4, 131072, true);
    }

    // 8. Heterogeneous multi-regime buffer (BLOCK_TREE outperforms GLOBAL_TREE)
    {
        std::vector<uint8_t> hetero(512 * 1024);
        // First block: only symbols 0..3; second block: only symbols 200..203
        for (size_t i = 0; i < 256 * 1024; ++i) {
            hetero[i] = static_cast<uint8_t>(i & 3u);
        }
        for (size_t i = 256 * 1024; i < 512 * 1024; ++i) {
            hetero[i] = static_cast<uint8_t>(200u + (i & 3u));
        }
        testRoundTripAllModes("heterogeneous_blocks", hetero, 262144);

        PHuffArchive arGlobal, arBlock;
        PhaseTimings pt;
        encodeGlobalParallel(hetero.data(), hetero.size(), 262144, 4, arGlobal, pt);
        encodeBlockAdaptiveParallel(hetero.data(), hetero.size(), 262144, 4, arBlock, pt);
        CHECK(arBlock.totalCompressedBytes() < arGlobal.totalCompressedBytes());
    }
}

void testFileRoundTripUnicodeAndCorruption() {
    std::cout << "[Test] Unicode path round-trip, MappedFile, and CRC32 corruption checks...\n";

    std::filesystem::path unicodePath =
        pathFromUtf8("data/tmp_test_Tiếng Việt_テスト file.phuf");
    std::filesystem::path emptyPath =
        pathFromUtf8("data/tmp_test_empty file.phuf");

    struct CleanupGuard {
        std::filesystem::path p1, p2;
        ~CleanupGuard() {
            std::error_code ec;
            std::filesystem::remove(p1, ec);
            std::filesystem::remove(p2, ec);
        }
    } guard{unicodePath, emptyPath};

    std::vector<uint8_t> orig(150000);
    Xoroshiro128Plus rng(314159);
    for (size_t i = 0; i < orig.size(); ++i) {
        orig[i] = static_cast<uint8_t>((rng.next64() % 16) * 16);
    }

    for (PHuffMode mode : {PHuffMode::NAIVE_TREE, PHuffMode::GLOBAL_TREE, PHuffMode::BLOCK_TREE}) {
        PHuffArchive ar;
        PhaseTimings pt;
        if (mode == PHuffMode::NAIVE_TREE) {
            encodeNaiveSeq(orig.data(), orig.size(), ar, pt);
        } else if (mode == PHuffMode::GLOBAL_TREE) {
            encodeGlobalParallel(orig.data(), orig.size(), 32768, 4, ar, pt);
        } else {
            encodeBlockAdaptiveParallel(orig.data(), orig.size(), 32768, 4, ar, pt);
        }

        CHECK(saveArchiveToFile(ar, unicodePath));
        PHuffArchive loaded = loadArchiveFromFile(unicodePath);

        MappedFile mf;
        CHECK(mf.open(unicodePath));
        CHECK(mf.size() > 0);
        PHuffArchive fromMap = deserializeArchive(mf.data(), mf.size());
        mf.close();

        std::vector<uint8_t> dec1, dec2;
        double dt = 0.0;
        if (mode == PHuffMode::NAIVE_TREE) {
            decodeNaiveSeq(loaded, dec1, dt);
            decodeNaiveSeq(fromMap, dec2, dt);
        } else {
            decodePHuffWithLUT(loaded, 4, 10, false, dec1, dt);
            decodePHuffWithLUT(fromMap, 4, 10, false, dec2, dt);
        }
        CHECK(verifyBuffersEqual(orig.data(), orig.size(), dec1.data(), dec1.size()));
        CHECK(verifyBuffersEqual(orig.data(), orig.size(), dec2.data(), dec2.size()));
    }

    // Empty file MappedFile check
    {
        CHECK(writeFileBytes(emptyPath, nullptr, 0));
        MappedFile mf;
        CHECK(mf.open(emptyPath));
        CHECK(mf.size() == 0);
        CHECK(mf.data() == nullptr);
        mf.close();
    }

    // CRC32 corruption detection across decoders
    {
        PHuffArchive ar;
        PhaseTimings pt;
        encodeGlobalParallel(orig.data(), orig.size(), 32768, 4, ar, pt);
        ar.header.crc32 ^= 0x00000001u;

        std::vector<uint8_t> bad;
        double dt = 0.0;
        auto expectThrow = [&](auto&& fn) {
            bool threw = false;
            try { fn(); } catch (const std::exception&) { threw = true; }
            CHECK(threw);
        };
        expectThrow([&]() { decodePHuffWithLUT(ar, 1, 10, false, bad, dt); });
        expectThrow([&]() { decodePHuffWithLUT(ar, 4, 10, false, bad, dt); });
        expectThrow([&]() { decodeGlobalCanonicalScan(ar, bad, dt); });
        expectThrow([&]() { decodeGlobalOneLevelLUT(ar, 12, bad, dt); });

        PHuffArchive arNaive;
        encodeNaiveSeq(orig.data(), orig.size(), arNaive, pt);
        arNaive.header.crc32 ^= 0x12345678u;
        expectThrow([&]() { decodeNaiveSeq(arNaive, bad, dt); });
    }

    // Canonical code unit check
    {
        uint8_t lens[4] = {2, 1, 3, 3};
        CodeEntry codes[4];
        buildCanonicalCodes(lens, 4, codes);
        verifyPrefixFreeCodes(lens, codes, 4);
        CHECK(codes[1].code == 0 && codes[1].len == 1);
        CHECK(codes[0].code == 2 && codes[0].len == 2);
        CHECK(codes[2].code == 6 && codes[2].len == 3);
        CHECK(codes[3].code == 7 && codes[3].len == 3);
    }

    // TwoLevelLUT memory footprint check for k1Bits = 10 on normal codebook
    {
        uint8_t lens[256] = {};
        for (int i = 0; i < 256; ++i) lens[i] = 8;
        TwoLevelLUT lut;
        lut.build(lens, 10);
        CHECK(lut.l1.size() == 1024);
        CHECK(lut.l2.empty());
        CHECK(lut.memoryBytes() == 4096);
    }

    ++g_passCount;
}

} // namespace

int main() {
    std::cout << std::unitbuf;
    std::cerr << std::unitbuf;
    std::cout << "=== Parallel Huffman Core Correctness Suite ===\n";
    testHistograms();
    testTreeBuildersAndWPL();
    testAllEdgeCases();
    testFileRoundTripUnicodeAndCorruption();
    std::cout << "ALL TEST GROUPS PASSED (" << g_passCount << " groups)!\n";
    return 0;
}
