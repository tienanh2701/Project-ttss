#pragma once

#include "canonical_lut.hpp"
#include "common.hpp"
#include "format_phuff.hpp"
#include "tree_builder.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <omp.h>
#include <stdexcept>
#include <vector>

namespace phuff {

namespace detail {

inline std::vector<uint64_t> validateAndComputeOffsets(const PHuffArchive& ar) {
    const size_t n = static_cast<size_t>(ar.header.originalSize);
    if (n == 0) {
        return {};
    }
    if (ar.header.blockSize == 0) {
        throw std::runtime_error("Corrupt PHUFF archive: blockSize is 0 for non-empty archive");
    }
    const uint64_t expectedBlocks = (ar.header.originalSize + ar.header.blockSize - 1ULL) / ar.header.blockSize;
    if (ar.header.numBlocks != expectedBlocks || ar.index.size() != ar.header.numBlocks) {
        throw std::runtime_error("Corrupt PHUFF archive: numBlocks/index mismatch");
    }
    std::vector<uint32_t> compSizes(ar.header.numBlocks);
    for (uint32_t b = 0; b < ar.header.numBlocks; ++b) {
        compSizes[b] = ar.index[b].compBytes;
    }
    uint64_t totalPayload = 0;
    auto offsets = exclusivePrefixSum(compSizes, totalPayload);
    if (totalPayload > ar.payload.size()) {
        throw std::runtime_error("Corrupt PHUFF archive: truncated payload");
    }
    return offsets;
}

template <bool CollectStats>
inline void decodeBlockWithLut(
    const PHuffArchive& ar,
    uint32_t b,
    uint64_t offset,
    const TwoLevelLUT& lut,
    uint8_t* outBase,
    uint64_t& l1Hits,
    uint64_t& l2Hits) {
    const size_t n = static_cast<size_t>(ar.header.originalSize);
    const size_t outStart = static_cast<size_t>(b) * ar.header.blockSize;
    const size_t outLen = std::min<size_t>(ar.header.blockSize, n - outStart);
    uint8_t* dst = outBase + outStart;
    const uint8_t* src = ar.payload.data() + offset;
    const uint32_t compBytes = ar.index[b].compBytes;
    const uint8_t flags = ar.index[b].flags;

    if (flags & BLOCK_FLAG_RAW) {
        if (compBytes != outLen) {
            throw std::runtime_error("Corrupt PHUFF archive: RAW block size mismatch");
        }
        std::memcpy(dst, src, outLen);
        return;
    }
    if (flags & BLOCK_FLAG_RLE_SINGLE) {
        if (compBytes < 1) {
            throw std::runtime_error("Corrupt PHUFF archive: empty RLE_SINGLE block");
        }
        std::memset(dst, src[0], outLen);
        return;
    }

    const uint8_t* bitPtr = src;
    size_t bitBytes = compBytes;
    if (ar.header.mode == static_cast<uint8_t>(PHuffMode::BLOCK_TREE)) {
        if (compBytes < 256) {
            throw std::runtime_error("Corrupt PHUFF archive: truncated BLOCK_TREE local codebook");
        }
        bitPtr = src + 256;
        bitBytes = compBytes - 256;
    }

    BitReader64 br(bitPtr, bitBytes);
    for (size_t i = 0; i < outLen; ++i) {
        dst[i] = lut.decodeOne<CollectStats>(br, l1Hits, l2Hits);
    }
}

template <bool CollectStats>
inline void decodeArchiveWithLutDispatch(
    const PHuffArchive& ar,
    const std::vector<uint64_t>& offsets,
    int actualThreads,
    int k1Bits,
    std::vector<uint8_t>& outData,
    uint64_t& totalL1,
    uint64_t& totalL2) {
    const uint32_t numBlocks = ar.header.numBlocks;
    const bool isGlobal = (ar.header.mode == static_cast<uint8_t>(PHuffMode::GLOBAL_TREE));

    TwoLevelLUT globalLut;
    if (isGlobal) {
        globalLut.build(ar.globalLengths.data(), k1Bits);
    }

    totalL1 = 0;
    totalL2 = 0;

    if (actualThreads == 1 || numBlocks == 1) {
        TwoLevelLUT localLut;
        for (uint32_t b = 0; b < numBlocks; ++b) {
            const uint8_t flags = ar.index[b].flags;
            if (!isGlobal && !(flags & (BLOCK_FLAG_RAW | BLOCK_FLAG_RLE_SINGLE))) {
                if (ar.index[b].compBytes < 256) {
                    throw std::runtime_error("Corrupt PHUFF archive: truncated BLOCK_TREE codebook");
                }
                localLut.build(ar.payload.data() + offsets[b], k1Bits);
                decodeBlockWithLut<CollectStats>(
                    ar, b, offsets[b], localLut, outData.data(), totalL1, totalL2
                );
            } else {
                decodeBlockWithLut<CollectStats>(
                    ar, b, offsets[b], globalLut, outData.data(), totalL1, totalL2
                );
            }
        }
        return;
    }

    int hasErrorFlag = 0;
    std::exception_ptr firstErr;
    #pragma omp parallel num_threads(actualThreads) reduction(+ : totalL1, totalL2)
    {
        TwoLevelLUT localLut;
        #pragma omp for schedule(dynamic, 1)
        for (int64_t bi = 0; bi < static_cast<int64_t>(numBlocks); ++bi) {
            int err = 0;
            #pragma omp atomic read
            err = hasErrorFlag;
            if (err) continue;

            try {
                const uint32_t b = static_cast<uint32_t>(bi);
                const uint8_t flags = ar.index[b].flags;
                if (!isGlobal && !(flags & (BLOCK_FLAG_RAW | BLOCK_FLAG_RLE_SINGLE))) {
                    if (ar.index[b].compBytes < 256) {
                        throw std::runtime_error("Corrupt PHUFF archive: truncated BLOCK_TREE codebook");
                    }
                    localLut.build(ar.payload.data() + offsets[b], k1Bits);
                    decodeBlockWithLut<CollectStats>(
                        ar, b, offsets[b], localLut, outData.data(), totalL1, totalL2
                    );
                } else {
                    decodeBlockWithLut<CollectStats>(
                        ar, b, offsets[b], globalLut, outData.data(), totalL1, totalL2
                    );
                }
            } catch (...) {
                #pragma omp critical
                {
                    if (!firstErr) {
                        firstErr = std::current_exception();
                    }
                    #pragma omp atomic write
                    hasErrorFlag = 1;
                }
            }
        }
    }
    if (firstErr) {
        std::rethrow_exception(firstErr);
    }
}

} // namespace detail

// ============================================================================
// Case 1 Decoder: Naive Tree Bit-by-Bit Traversal
// ============================================================================

inline void decodeNaiveSeq(
    const PHuffArchive& ar,
    std::vector<uint8_t>& outData,
    double& outDecodeSec) {
    if (ar.header.mode != static_cast<uint8_t>(PHuffMode::NAIVE_TREE)) {
        throw std::invalid_argument("decodeNaiveSeq: archive mode is not NAIVE_TREE");
    }

    const size_t n = static_cast<size_t>(ar.header.originalSize);
    outData.resize(n);
    if (n == 0) {
        outDecodeSec = 0.0;
        if (computeCRC32(nullptr, 0) != ar.header.crc32) {
            throw std::runtime_error("decodeNaiveSeq: CRC32 mismatch on empty archive");
        }
        return;
    }

    if (ar.header.numBlocks < 1 || ar.index.empty() || ar.index[0].compBytes > ar.payload.size()) {
        throw std::runtime_error("decodeNaiveSeq: corrupt archive block metadata");
    }

    Timer t;
    uint64_t freq[256] = {};
    for (const auto& kv : ar.naiveFreqs) {
        freq[kv.first] = kv.second;
    }

    struct NaiveTreeGuard {
        NaiveNode* root;
        ~NaiveTreeGuard() { freeNaiveTree(root); }
    } guard{buildNaiveTree(freq)};

    const NaiveNode* root = guard.root;
    if (!root) {
        throw std::runtime_error("decodeNaiveSeq: empty frequency table for non-empty archive");
    }

    BitReader64 br(ar.payload.data(), ar.index[0].compBytes);
    if (!root->left && !root->right) {
        const uint8_t sym = static_cast<uint8_t>(root->sym);
        for (size_t i = 0; i < n; ++i) {
            br.ensure(1);
            (void)br.peekBits(1);
            br.consumeBits(1);
            outData[i] = sym;
        }
    } else {
        for (size_t i = 0; i < n; ++i) {
            const NaiveNode* cur = root;
            while (cur->left || cur->right) {
                br.ensure(1);
                const uint32_t bit = br.peekBits(1);
                br.consumeBits(1);
                cur = bit ? cur->right : cur->left;
                if (!cur) {
                    throw std::runtime_error("decodeNaiveSeq: corrupt bitstream traversal");
                }
            }
            outData[i] = static_cast<uint8_t>(cur->sym);
        }
    }
    outDecodeSec = t.elapsed();

    if (computeCRC32(outData.data(), n) != ar.header.crc32) {
        throw std::runtime_error("decodeNaiveSeq: CRC32 verification failed");
    }
}

// ============================================================================
// Case 2 / 3 / 4 Decoder: 2-Level Canonical LUT (Sequential or OpenMP Parallel)
// ============================================================================

inline void decodePHuffWithLUT(
    const PHuffArchive& ar,
    int numThreads,
    int k1Bits,
    bool collectStats,
    std::vector<uint8_t>& outData,
    double& outDecodeSec,
    uint64_t* outL1Hits = nullptr,
    uint64_t* outL2Hits = nullptr) {
    if (outL1Hits) *outL1Hits = 0;
    if (outL2Hits) *outL2Hits = 0;

    if (ar.header.mode != static_cast<uint8_t>(PHuffMode::GLOBAL_TREE) &&
        ar.header.mode != static_cast<uint8_t>(PHuffMode::BLOCK_TREE)) {
        throw std::invalid_argument("decodePHuffWithLUT: unsupported archive mode");
    }

    const size_t n = static_cast<size_t>(ar.header.originalSize);
    outData.resize(n);
    if (n == 0) {
        outDecodeSec = 0.0;
        if (computeCRC32(nullptr, 0) != ar.header.crc32) {
            throw std::runtime_error("decodePHuffWithLUT: CRC32 mismatch on empty archive");
        }
        return;
    }

    int actualThreads = (numThreads > 0) ? numThreads : omp_get_max_threads();
    if (actualThreads < 1) {
        actualThreads = 1;
    }

    auto offsets = detail::validateAndComputeOffsets(ar);

    Timer t;
    uint64_t totalL1 = 0;
    uint64_t totalL2 = 0;
    if (collectStats) {
        detail::decodeArchiveWithLutDispatch<true>(
            ar, offsets, actualThreads, k1Bits, outData, totalL1, totalL2
        );
    } else {
        detail::decodeArchiveWithLutDispatch<false>(
            ar, offsets, actualThreads, k1Bits, outData, totalL1, totalL2
        );
    }
    outDecodeSec = t.elapsed();

    if (outL1Hits) *outL1Hits = totalL1;
    if (outL2Hits) *outL2Hits = totalL2;

    if (computeCRC32(outData.data(), n) != ar.header.crc32) {
        throw std::runtime_error("decodePHuffWithLUT: CRC32 verification failed");
    }
}

// ============================================================================
// Exp 2 Comparison Decoder: Canonical Pointer Tree Traversal (No LUT)
// ============================================================================

inline void decodeGlobalPointerTree(
    const PHuffArchive& ar,
    std::vector<uint8_t>& outData,
    double& outDecodeSec,
    size_t* outTreeBytes = nullptr) {
    if (ar.header.mode != static_cast<uint8_t>(PHuffMode::GLOBAL_TREE)) {
        throw std::invalid_argument("decodeGlobalPointerTree: archive mode must be GLOBAL_TREE");
    }

    const size_t n = static_cast<size_t>(ar.header.originalSize);
    outData.resize(n);
    if (n == 0) {
        outDecodeSec = 0.0;
        if (outTreeBytes) {
            *outTreeBytes = 0;
        }
        if (computeCRC32(nullptr, 0) != ar.header.crc32) {
            throw std::runtime_error("decodeGlobalPointerTree: CRC32 mismatch on empty archive");
        }
        return;
    }

    auto offsets = detail::validateAndComputeOffsets(ar);

    Timer t;
    CodeEntry codes[256];
    buildCanonicalCodes(ar.globalLengths.data(), 256, codes);

    struct NaiveTreeGuard {
        NaiveNode* root = nullptr;
        ~NaiveTreeGuard() { freeNaiveTree(root); }
    } guard{new NaiveNode{0, -1, nullptr, nullptr}};

    size_t numNodes = 1;
    bool hasAnyCode = false;
    for (int s = 0; s < 256; ++s) {
        const uint8_t len = codes[s].len;
        if (len == 0) continue;
        hasAnyCode = true;
        NaiveNode* cur = guard.root;
        for (int b = static_cast<int>(len) - 1; b >= 0; --b) {
            const uint64_t bit = (codes[s].code >> b) & 1ULL;
            NaiveNode*& child = bit ? cur->right : cur->left;
            if (!child) {
                child = new NaiveNode{0, -1, nullptr, nullptr};
                ++numNodes;
            }
            cur = child;
        }
        cur->sym = s;
    }
    if (outTreeBytes) {
        *outTreeBytes = numNodes * sizeof(NaiveNode);
    }

    const NaiveNode* root = guard.root;
    for (uint32_t b = 0; b < ar.header.numBlocks; ++b) {
        const size_t outStart = static_cast<size_t>(b) * ar.header.blockSize;
        const size_t outLen = std::min<size_t>(ar.header.blockSize, n - outStart);
        uint8_t* dst = outData.data() + outStart;
        const uint8_t* src = ar.payload.data() + offsets[b];
        const uint32_t compBytes = ar.index[b].compBytes;
        const uint8_t flags = ar.index[b].flags;

        if (flags & BLOCK_FLAG_RAW) {
            if (compBytes != outLen) {
                throw std::runtime_error("decodeGlobalPointerTree: RAW block size mismatch");
            }
            std::memcpy(dst, src, outLen);
            continue;
        }
        if (flags & BLOCK_FLAG_RLE_SINGLE) {
            if (compBytes < 1) {
                throw std::runtime_error("decodeGlobalPointerTree: empty RLE block");
            }
            std::memset(dst, src[0], outLen);
            continue;
        }
        if (!hasAnyCode) {
            throw std::runtime_error("decodeGlobalPointerTree: empty codebook");
        }

        BitReader64 br(src, compBytes);
        for (size_t i = 0; i < outLen; ++i) {
            const NaiveNode* cur = root;
            while (cur->left || cur->right) {
                br.ensure(1);
                const uint32_t bit = br.peekBits(1);
                br.consumeBits(1);
                cur = bit ? cur->right : cur->left;
                if (!cur) {
                    throw std::runtime_error("decodeGlobalPointerTree: corrupt bitstream traversal");
                }
            }
            if (cur->sym < 0) {
                throw std::runtime_error("decodeGlobalPointerTree: reached invalid node");
            }
            dst[i] = static_cast<uint8_t>(cur->sym);
        }
    }
    outDecodeSec = t.elapsed();

    if (computeCRC32(outData.data(), n) != ar.header.crc32) {
        throw std::runtime_error("decodeGlobalPointerTree: CRC32 verification failed");
    }
}

// ============================================================================
// Exp 2 Comparison Decoder: Canonical FirstCode Scan (No LUT)
// ============================================================================

inline void decodeGlobalCanonicalScan(
    const PHuffArchive& ar,
    std::vector<uint8_t>& outData,
    double& outDecodeSec) {
    if (ar.header.mode != static_cast<uint8_t>(PHuffMode::GLOBAL_TREE)) {
        throw std::invalid_argument("decodeGlobalCanonicalScan: archive mode must be GLOBAL_TREE");
    }

    const size_t n = static_cast<size_t>(ar.header.originalSize);
    outData.resize(n);
    if (n == 0) {
        outDecodeSec = 0.0;
        if (computeCRC32(nullptr, 0) != ar.header.crc32) {
            throw std::runtime_error("decodeGlobalCanonicalScan: CRC32 mismatch on empty archive");
        }
        return;
    }

    auto offsets = detail::validateAndComputeOffsets(ar);

    Timer t;
    int maxLen = 0;
    for (int s = 0; s < 256; ++s) {
        if (ar.globalLengths[static_cast<size_t>(s)] > maxLen) {
            maxLen = static_cast<int>(ar.globalLengths[static_cast<size_t>(s)]);
        }
    }

    std::vector<uint64_t> blCount(static_cast<size_t>(maxLen + 1), 0);
    std::vector<uint64_t> firstCode(static_cast<size_t>(maxLen + 1), 0);
    std::vector<uint32_t> symOffset(static_cast<size_t>(maxLen + 1), 0);
    std::array<uint8_t, 256> sortedSyms{};

    if (maxLen > 0) {
        for (int s = 0; s < 256; ++s) {
            const uint8_t l = ar.globalLengths[static_cast<size_t>(s)];
            if (l > 0) {
                ++blCount[l];
            }
        }
        uint64_t code = 0;
        uint32_t acc = 0;
        for (int len = 1; len <= maxLen; ++len) {
            code = (code + blCount[static_cast<size_t>(len - 1)]) << 1;
            firstCode[static_cast<size_t>(len)] = code;
            symOffset[static_cast<size_t>(len)] = acc;
            acc += static_cast<uint32_t>(blCount[static_cast<size_t>(len)]);
        }
        std::vector<uint32_t> writePos = symOffset;
        for (int s = 0; s < 256; ++s) {
            const uint8_t l = ar.globalLengths[static_cast<size_t>(s)];
            if (l > 0) {
                sortedSyms[writePos[l]++] = static_cast<uint8_t>(s);
            }
        }
    }

    for (uint32_t b = 0; b < ar.header.numBlocks; ++b) {
        const size_t outStart = static_cast<size_t>(b) * ar.header.blockSize;
        const size_t outLen = std::min<size_t>(ar.header.blockSize, n - outStart);
        uint8_t* dst = outData.data() + outStart;
        const uint8_t* src = ar.payload.data() + offsets[b];
        const uint32_t compBytes = ar.index[b].compBytes;
        const uint8_t flags = ar.index[b].flags;

        if (flags & BLOCK_FLAG_RAW) {
            if (compBytes != outLen) {
                throw std::runtime_error("decodeGlobalCanonicalScan: RAW block size mismatch");
            }
            std::memcpy(dst, src, outLen);
            continue;
        }
        if (flags & BLOCK_FLAG_RLE_SINGLE) {
            if (compBytes < 1) {
                throw std::runtime_error("decodeGlobalCanonicalScan: empty RLE block");
            }
            std::memset(dst, src[0], outLen);
            continue;
        }
        if (maxLen == 0) {
            throw std::runtime_error("decodeGlobalCanonicalScan: empty codebook");
        }

        BitReader64 br(src, compBytes);
        for (size_t i = 0; i < outLen; ++i) {
            uint64_t code = 0;
            bool matched = false;
            for (int len = 1; len <= maxLen; ++len) {
                br.ensure(1);
                code = (code << 1) | br.peekBits(1);
                br.consumeBits(1);
                const uint64_t cnt = blCount[static_cast<size_t>(len)];
                const uint64_t fc = firstCode[static_cast<size_t>(len)];
                if (cnt > 0 && code >= fc && (code - fc) < cnt) {
                    dst[i] = sortedSyms[symOffset[static_cast<size_t>(len)] + static_cast<uint32_t>(code - fc)];
                    matched = true;
                    break;
                }
            }
            if (!matched) {
                throw std::runtime_error("decodeGlobalCanonicalScan: invalid codeword in bitstream");
            }
        }
    }
    outDecodeSec = t.elapsed();

    if (computeCRC32(outData.data(), n) != ar.header.crc32) {
        throw std::runtime_error("decodeGlobalCanonicalScan: CRC32 verification failed");
    }
}

// ============================================================================
// Exp 2 Comparison Decoder: 1-Level Flat LUT
// ============================================================================

inline void decodeGlobalOneLevelLUT(
    const PHuffArchive& ar,
    int kBits,
    std::vector<uint8_t>& outData,
    double& outDecodeSec) {
    if (ar.header.mode != static_cast<uint8_t>(PHuffMode::GLOBAL_TREE)) {
        throw std::invalid_argument("decodeGlobalOneLevelLUT: archive mode must be GLOBAL_TREE");
    }

    const size_t n = static_cast<size_t>(ar.header.originalSize);
    outData.resize(n);
    if (n == 0) {
        outDecodeSec = 0.0;
        if (computeCRC32(nullptr, 0) != ar.header.crc32) {
            throw std::runtime_error("decodeGlobalOneLevelLUT: CRC32 mismatch on empty archive");
        }
        return;
    }

    auto offsets = detail::validateAndComputeOffsets(ar);

    Timer t;
    OneLevelLUT lut;
    if (!lut.build(ar.globalLengths.data(), kBits)) {
        throw std::runtime_error("decodeGlobalOneLevelLUT: kBits too small or invalid codebook");
    }

    for (uint32_t b = 0; b < ar.header.numBlocks; ++b) {
        const size_t outStart = static_cast<size_t>(b) * ar.header.blockSize;
        const size_t outLen = std::min<size_t>(ar.header.blockSize, n - outStart);
        uint8_t* dst = outData.data() + outStart;
        const uint8_t* src = ar.payload.data() + offsets[b];
        const uint32_t compBytes = ar.index[b].compBytes;
        const uint8_t flags = ar.index[b].flags;

        if (flags & BLOCK_FLAG_RAW) {
            if (compBytes != outLen) {
                throw std::runtime_error("decodeGlobalOneLevelLUT: RAW block size mismatch");
            }
            std::memcpy(dst, src, outLen);
            continue;
        }
        if (flags & BLOCK_FLAG_RLE_SINGLE) {
            if (compBytes < 1) {
                throw std::runtime_error("decodeGlobalOneLevelLUT: empty RLE block");
            }
            std::memset(dst, src[0], outLen);
            continue;
        }

        BitReader64 br(src, compBytes);
        for (size_t i = 0; i < outLen; ++i) {
            dst[i] = lut.decodeOne(br);
        }
    }
    outDecodeSec = t.elapsed();

    if (computeCRC32(outData.data(), n) != ar.header.crc32) {
        throw std::runtime_error("decodeGlobalOneLevelLUT: CRC32 verification failed");
    }
}

} // namespace phuff
