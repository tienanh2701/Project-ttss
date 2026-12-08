#pragma once

#include "canonical_lut.hpp"
#include "common.hpp"
#include "format_phuff.hpp"
#include "histogram.hpp"
#include "tree_builder.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <omp.h>
#include <stdexcept>
#include <string>
#include <vector>

namespace phuff {

namespace detail {

inline void encodeGlobalBlocksSeq(
    const uint8_t* data,
    size_t n,
    uint32_t blockSize,
    const CodeEntry codes[256],
    PHuffArchive& outArchive) {
    const uint32_t numBlocks = static_cast<uint32_t>((n + blockSize - 1) / blockSize);
    outArchive.header.numBlocks = numBlocks;
    outArchive.index.resize(numBlocks);

    std::vector<uint8_t> tmpBuf;
    tmpBuf.reserve(static_cast<size_t>(blockSize) + 64);

    for (uint32_t b = 0; b < numBlocks; ++b) {
        const size_t start = static_cast<size_t>(b) * blockSize;
        const size_t len = std::min<size_t>(blockSize, n - start);
        const uint8_t* blk = data + start;

        tmpBuf.clear();
        BitWriter64 bw(tmpBuf);
        bool fallbackRaw = false;
        for (size_t i = 0; i < len; ++i) {
            const CodeEntry& ce = codes[blk[i]];
            bw.writeBitsFast(ce.code, ce.len);
            if (tmpBuf.size() > len) {
                fallbackRaw = true;
                break;
            }
        }
        uint8_t padBits = 0;
        if (!fallbackRaw) {
            padBits = bw.flush();
            if (tmpBuf.size() > len || (len > 64 && tmpBuf.size() >= len)) {
                fallbackRaw = true;
            }
        }

        if (fallbackRaw) {
            outArchive.payload.insert(outArchive.payload.end(), blk, blk + len);
            outArchive.index[b] = BlockIndexEntry{static_cast<uint32_t>(len), BLOCK_FLAG_RAW};
        } else {
            outArchive.payload.insert(outArchive.payload.end(), tmpBuf.begin(), tmpBuf.end());
            outArchive.index[b] = BlockIndexEntry{
                static_cast<uint32_t>(tmpBuf.size()),
                static_cast<uint8_t>(padBits & BLOCK_PAD_MASK)
            };
        }
    }
}

} // namespace detail

// ============================================================================
// Case 1: Naive Sequential Encoder (priority queue + std::string codes)
// ============================================================================

inline void encodeNaiveSeq(
    const uint8_t* data,
    size_t n,
    PHuffArchive& outArchive,
    PhaseTimings& timings) {
    if (n > 0 && data == nullptr) {
        throw std::invalid_argument("encodeNaiveSeq: null data with non-zero length");
    }
    if (n > static_cast<size_t>(std::numeric_limits<uint32_t>::max())) {
        throw std::invalid_argument("encodeNaiveSeq: input exceeds 4 GiB single-block limit");
    }

    outArchive = PHuffArchive{};
    timings = PhaseTimings{};

    outArchive.header.mode = static_cast<uint8_t>(PHuffMode::NAIVE_TREE);
    outArchive.header.originalSize = n;
    outArchive.header.blockSize = static_cast<uint32_t>(n);
    outArchive.header.crc32 = computeCRC32(data, n);

    if (n == 0) {
        outArchive.header.numBlocks = 0;
        return;
    }

    Timer t;
    uint64_t freq[256];
    countFrequencySeq(data, n, freq);
    timings.tFreq = t.elapsed();

    outArchive.naiveFreqs.reserve(256);
    for (int s = 0; s < 256; ++s) {
        if (freq[s] > 0) {
            outArchive.naiveFreqs.emplace_back(static_cast<uint8_t>(s), freq[s]);
        }
    }

    t.reset();
    NaiveNode* root = buildNaiveTree(freq);
    std::array<std::string, 256> codes;
    extractNaiveCodes(root, codes);
    freeNaiveTree(root);
    timings.tTree = t.elapsed();

    t.reset();
    outArchive.payload.reserve(n + 64);
    BitWriter64 bw(outArchive.payload);
    for (size_t i = 0; i < n; ++i) {
        const std::string& cs = codes[data[i]];
        for (char ch : cs) {
            bw.writeBits(ch == '1' ? 1ULL : 0ULL, 1);
        }
    }
    const uint8_t padBits = bw.flush();
    outArchive.header.numBlocks = 1;
    outArchive.index.push_back(BlockIndexEntry{
        static_cast<uint32_t>(outArchive.payload.size()),
        static_cast<uint8_t>(padBits & BLOCK_PAD_MASK)
    });
    timings.tEncode = t.elapsed();
}

// ============================================================================
// Case 2A / 2B: Canonical Sequential Encoder (Ostadzadeh OMP or Moffat-Katajainen)
// ============================================================================

inline void encodeCanonSeq(
    const uint8_t* data,
    size_t n,
    bool useOmpTree,
    int ompTreeThreads,
    uint32_t blockSize,
    PHuffArchive& outArchive,
    PhaseTimings& timings) {
    if (n > 0 && data == nullptr) {
        throw std::invalid_argument("encodeCanonSeq: null data with non-zero length");
    }
    if (blockSize == 0) {
        blockSize = 256u * 1024u;
    }

    outArchive = PHuffArchive{};
    timings = PhaseTimings{};

    outArchive.header.mode = static_cast<uint8_t>(PHuffMode::GLOBAL_TREE);
    outArchive.header.originalSize = n;
    outArchive.header.blockSize = blockSize;
    outArchive.header.crc32 = computeCRC32(data, n);

    if (n == 0) {
        outArchive.header.numBlocks = 0;
        return;
    }

    Timer t;
    uint64_t freq[256];
    countFrequencySeq(data, n, freq);
    timings.tFreq = t.elapsed();

    t.reset();
    std::vector<uint8_t> lengths(256, 0);
    if (useOmpTree) {
        buildLengthsOstadzadehOMP(freq, 256, lengths, ompTreeThreads);
    } else {
        buildLengthsMoffatKatajainen(freq, 256, lengths);
    }
    bool needLimit = false;
    for (int s = 0; s < 256; ++s) {
        if (lengths[static_cast<size_t>(s)] > 20) {
            needLimit = true;
            break;
        }
    }
    if (needLimit) {
        limitLengthsPackageMerge(freq, lengths.data(), 20);
    }
    std::copy_n(lengths.data(), 256, outArchive.globalLengths.data());
    CodeEntry codes[256];
    buildCanonicalCodes(outArchive.globalLengths.data(), 256, codes);
    timings.tTree = t.elapsed();

    t.reset();
    detail::encodeGlobalBlocksSeq(data, n, blockSize, codes, outArchive);
    timings.tEncode = t.elapsed();
}

// ============================================================================
// Case 3: Global-Tree Parallel Encoder (4-Way OMP Hist + Moffat + Parallel Blocks)
// ============================================================================

inline void encodeGlobalParallel(
    const uint8_t* data,
    size_t n,
    uint32_t blockSize,
    int numThreads,
    PHuffArchive& outArchive,
    PhaseTimings& timings) {
    if (n > 0 && data == nullptr) {
        throw std::invalid_argument("encodeGlobalParallel: null data with non-zero length");
    }
    if (blockSize == 0) {
        blockSize = 256u * 1024u;
    }
    int actualThreads = (numThreads > 0) ? numThreads : omp_get_max_threads();
    if (actualThreads < 1) {
        actualThreads = 1;
    }

    outArchive = PHuffArchive{};
    timings = PhaseTimings{};

    outArchive.header.mode = static_cast<uint8_t>(PHuffMode::GLOBAL_TREE);
    outArchive.header.originalSize = n;
    outArchive.header.blockSize = blockSize;
    outArchive.header.crc32 = computeCRC32(data, n);

    if (n == 0) {
        outArchive.header.numBlocks = 0;
        return;
    }

    Timer t;
    uint64_t freq[256];
    countFrequencyOMP4Way(data, n, freq, actualThreads);
    timings.tFreq = t.elapsed();

    t.reset();
    std::vector<uint8_t> lengths(256, 0);
    buildLengthsMoffatKatajainen(freq, 256, lengths);
    bool needLimit = false;
    for (int s = 0; s < 256; ++s) {
        if (lengths[static_cast<size_t>(s)] > 20) {
            needLimit = true;
            break;
        }
    }
    if (needLimit) {
        limitLengthsPackageMerge(freq, lengths.data(), 20);
    }
    std::copy_n(lengths.data(), 256, outArchive.globalLengths.data());
    CodeEntry codes[256];
    buildCanonicalCodes(outArchive.globalLengths.data(), 256, codes);
    timings.tTree = t.elapsed();

    t.reset();
    const uint32_t numBlocks = static_cast<uint32_t>((n + blockSize - 1) / blockSize);
    outArchive.header.numBlocks = numBlocks;
    outArchive.index.resize(numBlocks);

    if (actualThreads == 1 || numBlocks == 1) {
        detail::encodeGlobalBlocksSeq(data, n, blockSize, codes, outArchive);
    } else {
        std::vector<std::vector<uint8_t>> blockBufs(numBlocks);
        std::vector<uint32_t> compSizes(numBlocks, 0);

        #pragma omp parallel for num_threads(actualThreads) schedule(dynamic, 1)
        for (int64_t bi = 0; bi < static_cast<int64_t>(numBlocks); ++bi) {
            const uint32_t b = static_cast<uint32_t>(bi);
            const size_t start = static_cast<size_t>(b) * blockSize;
            const size_t len = std::min<size_t>(blockSize, n - start);
            const uint8_t* blk = data + start;

            auto& buf = blockBufs[b];
            buf.reserve(len + 32);
            BitWriter64 bw(buf);
            bool fallbackRaw = false;
            for (size_t i = 0; i < len; ++i) {
                const CodeEntry& ce = codes[blk[i]];
                bw.writeBitsFast(ce.code, ce.len);
                if (buf.size() > len) {
                    fallbackRaw = true;
                    break;
                }
            }
            uint8_t padBits = 0;
            if (!fallbackRaw) {
                padBits = bw.flush();
                if (buf.size() > len || (len > 64 && buf.size() >= len)) {
                    fallbackRaw = true;
                }
            }

            if (fallbackRaw) {
                buf.assign(blk, blk + len);
                outArchive.index[b] = BlockIndexEntry{static_cast<uint32_t>(len), BLOCK_FLAG_RAW};
            } else {
                outArchive.index[b] = BlockIndexEntry{
                    static_cast<uint32_t>(buf.size()),
                    static_cast<uint8_t>(padBits & BLOCK_PAD_MASK)
                };
            }
            compSizes[b] = outArchive.index[b].compBytes;
        }

        uint64_t totalPayload = 0;
        auto offsets = exclusivePrefixSum(compSizes, totalPayload);
        outArchive.payload.resize(totalPayload);

        #pragma omp parallel for num_threads(actualThreads) schedule(static)
        for (int64_t bi = 0; bi < static_cast<int64_t>(numBlocks); ++bi) {
            const uint32_t b = static_cast<uint32_t>(bi);
            if (compSizes[b] > 0) {
                std::memcpy(
                    outArchive.payload.data() + offsets[b],
                    blockBufs[b].data(),
                    compSizes[b]
                );
            }
        }
    }
    timings.tEncode = t.elapsed();
}

// ============================================================================
// Case 4: 1-Pass Block-Adaptive Parallel Encoder
// ============================================================================

inline void encodeBlockAdaptiveParallel(
    const uint8_t* data,
    size_t n,
    uint32_t blockSize,
    int numThreads,
    PHuffArchive& outArchive,
    PhaseTimings& timings) {
    if (n > 0 && data == nullptr) {
        throw std::invalid_argument("encodeBlockAdaptiveParallel: null data with non-zero length");
    }
    if (blockSize == 0) {
        blockSize = 256u * 1024u;
    }
    int actualThreads = (numThreads > 0) ? numThreads : omp_get_max_threads();
    if (actualThreads < 1) {
        actualThreads = 1;
    }

    outArchive = PHuffArchive{};
    timings = PhaseTimings{};

    outArchive.header.mode = static_cast<uint8_t>(PHuffMode::BLOCK_TREE);
    outArchive.header.originalSize = n;
    outArchive.header.blockSize = blockSize;
    outArchive.header.crc32 = computeCRC32(data, n);

    if (n == 0) {
        outArchive.header.numBlocks = 0;
        return;
    }

    Timer t;
    const uint32_t numBlocks = static_cast<uint32_t>((n + blockSize - 1) / blockSize);
    outArchive.header.numBlocks = numBlocks;
    outArchive.index.resize(numBlocks);

    std::vector<std::vector<uint8_t>> blockBufs(numBlocks);
    std::vector<uint32_t> compSizes(numBlocks, 0);

    const int runThreads = (numBlocks == 1) ? 1 : actualThreads;

    #pragma omp parallel num_threads(runThreads)
    {
        std::vector<uint8_t> localLengths(256, 0);

        #pragma omp for schedule(dynamic, 1)
        for (int64_t bi = 0; bi < static_cast<int64_t>(numBlocks); ++bi) {
            const uint32_t b = static_cast<uint32_t>(bi);
            const size_t start = static_cast<size_t>(b) * blockSize;
            const size_t len = std::min<size_t>(blockSize, n - start);
            const uint8_t* blk = data + start;
            auto& buf = blockBufs[b];

            uint64_t lfreq[256];
            countFrequencySeq4Way(blk, len, lfreq);

            int uniqueSyms = 0;
            for (int s = 0; s < 256; ++s) {
                if (lfreq[s] > 0) {
                    ++uniqueSyms;
                }
            }

            if (uniqueSyms == 1) {
                buf.resize(1);
                buf[0] = blk[0];
                outArchive.index[b] = BlockIndexEntry{1u, BLOCK_FLAG_RLE_SINGLE};
                compSizes[b] = 1u;
                continue;
            }

            buildLengthsMoffatKatajainen(lfreq, 256, localLengths);
            bool needLimit = false;
            for (int s = 0; s < 256; ++s) {
                if (localLengths[static_cast<size_t>(s)] > 20) {
                    needLimit = true;
                    break;
                }
            }
            if (needLimit) {
                limitLengthsPackageMerge(lfreq, localLengths.data(), 20);
            }

            CodeEntry codes[256];
            buildCanonicalCodes(localLengths.data(), 256, codes);

            if (len <= 256) {
                buf.assign(blk, blk + len);
                outArchive.index[b] = BlockIndexEntry{static_cast<uint32_t>(len), BLOCK_FLAG_RAW};
                compSizes[b] = static_cast<uint32_t>(len);
                continue;
            }

            buf.reserve(len + 32);
            buf.resize(256);
            std::memcpy(buf.data(), localLengths.data(), 256);

            BitWriter64 bw(buf);
            bool fallbackRaw = false;
            for (size_t i = 0; i < len; ++i) {
                const CodeEntry& ce = codes[blk[i]];
                bw.writeBitsFast(ce.code, ce.len);
                if (buf.size() >= len) {
                    fallbackRaw = true;
                    break;
                }
            }
            uint8_t padBits = 0;
            if (!fallbackRaw) {
                padBits = bw.flush();
                if (buf.size() >= len) {
                    fallbackRaw = true;
                }
            }

            if (fallbackRaw) {
                buf.assign(blk, blk + len);
                outArchive.index[b] = BlockIndexEntry{static_cast<uint32_t>(len), BLOCK_FLAG_RAW};
            } else {
                outArchive.index[b] = BlockIndexEntry{
                    static_cast<uint32_t>(buf.size()),
                    static_cast<uint8_t>(padBits & BLOCK_PAD_MASK)
                };
            }
            compSizes[b] = outArchive.index[b].compBytes;
        }
    }

    uint64_t totalPayload = 0;
    auto offsets = exclusivePrefixSum(compSizes, totalPayload);
    outArchive.payload.resize(totalPayload);

    if (runThreads == 1 || numBlocks == 1) {
        for (uint32_t b = 0; b < numBlocks; ++b) {
            if (compSizes[b] > 0) {
                std::memcpy(
                    outArchive.payload.data() + offsets[b],
                    blockBufs[b].data(),
                    compSizes[b]
                );
            }
        }
    } else {
        #pragma omp parallel for num_threads(runThreads) schedule(static)
        for (int64_t bi = 0; bi < static_cast<int64_t>(numBlocks); ++bi) {
            const uint32_t b = static_cast<uint32_t>(bi);
            if (compSizes[b] > 0) {
                std::memcpy(
                    outArchive.payload.data() + offsets[b],
                    blockBufs[b].data(),
                    compSizes[b]
                );
            }
        }
    }
    timings.tEncode = t.elapsed();
}

} // namespace phuff
