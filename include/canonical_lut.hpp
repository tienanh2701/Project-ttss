#pragma once

#include "common.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace phuff {

// ============================================================================
// Canonical Code Assignment
// ============================================================================

struct CodeEntry {
    uint64_t code = 0;
    uint8_t len = 0;
};

inline void buildCanonicalCodes(const uint8_t* lengths, int alphabetSize, CodeEntry* outCodes) {
    if (alphabetSize <= 0 || lengths == nullptr || outCodes == nullptr) {
        return;
    }

    int maxLen = 0;
    for (int s = 0; s < alphabetSize; ++s) {
        outCodes[s] = CodeEntry{0, 0};
        if (lengths[s] > maxLen) {
            maxLen = static_cast<int>(lengths[s]);
        }
    }
    if (maxLen == 0) {
        return;
    }
    if (maxLen > 64) {
        throw std::invalid_argument("buildCanonicalCodes: code length exceeds 64 bits");
    }

    std::vector<uint64_t> blCount(static_cast<size_t>(maxLen + 1), 0);
    for (int s = 0; s < alphabetSize; ++s) {
        if (lengths[s] > 0) {
            ++blCount[lengths[s]];
        }
    }

    std::vector<uint64_t> nextCode(static_cast<size_t>(maxLen + 1), 0);
    uint64_t code = 0;
    for (int bits = 1; bits <= maxLen; ++bits) {
        code = (code + blCount[static_cast<size_t>(bits - 1)]) << 1;
        nextCode[static_cast<size_t>(bits)] = code;
    }

    for (int s = 0; s < alphabetSize; ++s) {
        const uint8_t l = lengths[s];
        if (l > 0) {
            outCodes[s].code = nextCode[l]++;
            outCodes[s].len = l;
        }
    }
}

// ============================================================================
// MSB-first 64-bit BitWriter64 and BitReader64 (bounds-safe)
// ============================================================================

class BitWriter64 {
public:
    explicit BitWriter64(std::vector<uint8_t>& out) : out_(out) {}

    inline void writeBits(uint64_t code, int len) {
        if (len <= 0) return;
        uint64_t masked = (len == 64) ? code : (code & ((1ULL << len) - 1ULL));
        while (bitsInBuf_ + len > 64) {
            const int take = 64 - bitsInBuf_;
            buf_ |= (masked >> (len - take));
            for (int i = 0; i < 8; ++i) {
                out_.push_back(static_cast<uint8_t>(buf_ >> 56));
                buf_ <<= 8;
            }
            bitsInBuf_ = 0;
            len -= take;
            masked &= (len == 64) ? ~0ULL : ((1ULL << len) - 1ULL);
        }
        buf_ |= (masked << (64 - bitsInBuf_ - len));
        bitsInBuf_ += len;
        while (bitsInBuf_ >= 8) {
            out_.push_back(static_cast<uint8_t>(buf_ >> 56));
            buf_ <<= 8;
            bitsInBuf_ -= 8;
        }
    }

    // Fast path for canonical codewords with len <= 24 (after Package-Merge maxLen <= 20)
    inline void writeBitsFast(uint64_t code, int len) {
        buf_ |= (code << (64 - bitsInBuf_ - len));
        bitsInBuf_ += len;
        while (bitsInBuf_ >= 8) {
            out_.push_back(static_cast<uint8_t>(buf_ >> 56));
            buf_ <<= 8;
            bitsInBuf_ -= 8;
        }
    }

    inline uint8_t flush() {
        uint8_t padBits = 0;
        while (bitsInBuf_ >= 8) {
            out_.push_back(static_cast<uint8_t>(buf_ >> 56));
            buf_ <<= 8;
            bitsInBuf_ -= 8;
        }
        if (bitsInBuf_ > 0) {
            padBits = static_cast<uint8_t>(8 - bitsInBuf_);
            out_.push_back(static_cast<uint8_t>(buf_ >> 56));
            buf_ = 0;
            bitsInBuf_ = 0;
        }
        return padBits;
    }

private:
    std::vector<uint8_t>& out_;
    uint64_t buf_ = 0;
    int bitsInBuf_ = 0;
};

class BitReader64 {
public:
    BitReader64() = default;
    BitReader64(const uint8_t* data, size_t len)
        : ptr_(len ? data : nullptr),
          end_(len ? (data + len) : nullptr),
          buf_(0),
          bitsInBuf_(0) {}

    inline void ensure(int need) {
        if (bitsInBuf_ >= need) return;
        refill();
    }

    inline uint32_t peekBits(int k) const {
        if (k <= 0) return 0u;
        return static_cast<uint32_t>(buf_ >> (64 - k));
    }

    inline uint64_t peekBits64(int k) const {
        if (k <= 0) return 0ULL;
        return buf_ >> (64 - k);
    }

    inline void consumeBits(int len) {
        if (len > bitsInBuf_) {
            throw std::runtime_error("BitReader64: unexpected end of bitstream");
        }
        if (len == 64) {
            buf_ = 0;
            bitsInBuf_ = 0;
        } else {
            buf_ <<= len;
            bitsInBuf_ -= len;
        }
    }

    inline uint32_t readBits(int k) {
        if (k <= 0) return 0u;
        ensure(k);
        const uint32_t v = peekBits(k);
        consumeBits(k);
        return v;
    }

    inline size_t bitsRemainingApprox() const {
        return static_cast<size_t>(bitsInBuf_) + static_cast<size_t>(end_ - ptr_) * 8ULL;
    }

private:
    static inline uint32_t bswap32(uint32_t v) {
#if defined(__GNUC__) || defined(__clang__)
        return __builtin_bswap32(v);
#else
        return ((v & 0x000000FFu) << 24) |
               ((v & 0x0000FF00u) << 8) |
               ((v & 0x00FF0000u) >> 8) |
               ((v & 0xFF000000u) >> 24);
#endif
    }

    inline void refill() {
        if (bitsInBuf_ <= 32 && ptr_ + 4 <= end_) {
            uint32_t v = 0;
            std::memcpy(&v, ptr_, 4);
            v = bswap32(v);
            buf_ |= static_cast<uint64_t>(v) << (32 - bitsInBuf_);
            bitsInBuf_ += 32;
            ptr_ += 4;
        }
        while (bitsInBuf_ <= 56 && ptr_ < end_) {
            buf_ |= static_cast<uint64_t>(*ptr_++) << (56 - bitsInBuf_);
            bitsInBuf_ += 8;
        }
    }

    const uint8_t* ptr_ = nullptr;
    const uint8_t* end_ = nullptr;
    uint64_t buf_ = 0;
    int bitsInBuf_ = 0;
};

// ============================================================================
// 1-Level Flat Canonical LUT (for Exp 2 Comparison)
// Entry layout: bits 0..7 = sym, bits 8..15 = len (0 means invalid).
// ============================================================================

struct OneLevelLUT {
    int kBits = 0;
    std::vector<uint32_t> table;

    bool build(const uint8_t lengths[256], int kBitsIn) {
        if (kBitsIn < 1 || kBitsIn > 24) {
            return false;
        }
        int maxLen = 0;
        for (int s = 0; s < 256; ++s) {
            if (lengths[s] > maxLen) {
                maxLen = static_cast<int>(lengths[s]);
            }
        }
        if (maxLen == 0 || maxLen > kBitsIn) {
            return false;
        }

        kBits = kBitsIn;
        const size_t tableSize = size_t(1) << kBits;
        table.assign(tableSize, 0u);

        CodeEntry codes[256];
        buildCanonicalCodes(lengths, 256, codes);

        for (int s = 0; s < 256; ++s) {
            const uint8_t len = codes[s].len;
            if (len == 0) continue;
            const uint32_t shift = static_cast<uint32_t>(kBits - len);
            const uint32_t base = static_cast<uint32_t>(codes[s].code << shift);
            const uint32_t count = 1u << shift;
            const uint32_t entry = static_cast<uint32_t>(s) | (static_cast<uint32_t>(len) << 8);
            for (uint32_t j = 0; j < count; ++j) {
                table[base + j] = entry;
            }
        }
        return true;
    }

    inline uint8_t decodeOne(BitReader64& br) const {
        br.ensure(kBits);
        const uint32_t e = table[br.peekBits(kBits)];
        const int len = static_cast<int>((e >> 8) & 0xFFu);
        if (len == 0) {
            throw std::runtime_error("OneLevelLUT: invalid LUT entry encountered");
        }
        br.consumeBits(len);
        return static_cast<uint8_t>(e & 0xFFu);
    }

    size_t memoryBytes() const {
        return table.size() * sizeof(uint32_t);
    }
};

// ============================================================================
// 2-Level Cache-Compact Canonical LUT
// Entry layout (uint32_t):
//   bit 31      = isSub (0 = leaf, 1 = L2 subtable pointer)
//   bits 24..30 = len (leaf) or subBits (subtable)
//   bits 0..23  = sym (leaf) or subOffset (subtable)
// ============================================================================

struct TwoLevelLUT {
    int k1Bits = 10;
    int maxCodeLen = 0;
    std::vector<uint32_t> l1;
    std::vector<uint32_t> l2;

    void build(const uint8_t lengths[256], int k1BitsIn = 10) {
        if (k1BitsIn < 8 || k1BitsIn > 12) {
            throw std::invalid_argument("TwoLevelLUT: k1Bits must be in [8, 12]");
        }
        k1Bits = k1BitsIn;
        const uint32_t l1Size = 1u << k1Bits;
        l1.assign(l1Size, 0u);
        l2.clear();
        maxCodeLen = 0;

        CodeEntry codes[256];
        buildCanonicalCodes(lengths, 256, codes);

        std::array<uint8_t, 4096> bucketMaxSub{};
        std::array<int16_t, 4096> bucketHead{};
        bucketHead.fill(-1);
        std::array<int16_t, 256> symNext{};
        symNext.fill(-1);

        for (int s = 0; s < 256; ++s) {
            const uint8_t len = codes[s].len;
            if (len == 0) continue;
            if (len > maxCodeLen) maxCodeLen = static_cast<int>(len);

            if (len <= k1Bits) {
                const uint32_t shift = static_cast<uint32_t>(k1Bits - len);
                const uint32_t base = static_cast<uint32_t>(codes[s].code << shift);
                const uint32_t count = 1u << shift;
                const uint32_t entry = (static_cast<uint32_t>(len) << 24) | static_cast<uint32_t>(s);
                for (uint32_t j = 0; j < count; ++j) {
                    l1[base + j] = entry;
                }
            } else {
                const uint32_t p1 = static_cast<uint32_t>(codes[s].code >> (len - k1Bits));
                const uint8_t rem = static_cast<uint8_t>(len - k1Bits);
                if (rem > bucketMaxSub[p1]) {
                    bucketMaxSub[p1] = rem;
                }
                symNext[static_cast<size_t>(s)] = bucketHead[p1];
                bucketHead[p1] = static_cast<int16_t>(s);
            }
        }

        for (uint32_t p1 = 0; p1 < l1Size; ++p1) {
            if (bucketMaxSub[p1] == 0) continue;
            const uint32_t subBits = bucketMaxSub[p1];
            const uint32_t subSize = 1u << subBits;
            const uint32_t subOffset = static_cast<uint32_t>(l2.size());
            if (subOffset > 0x00FFFFFFu) {
                throw std::runtime_error("TwoLevelLUT: L2 subtable offset overflow");
            }
            l2.resize(static_cast<size_t>(subOffset) + subSize, 0u);
            l1[p1] = 0x80000000u | (subBits << 24) | subOffset;

            int s = bucketHead[p1];
            while (s >= 0) {
                const uint32_t len = codes[s].len;
                const uint32_t rem = len - static_cast<uint32_t>(k1Bits);
                const uint64_t suffixMask = (1ULL << rem) - 1ULL;
                const uint32_t suffix = static_cast<uint32_t>(codes[s].code & suffixMask);
                const uint32_t shift = subBits - rem;
                const uint32_t idxBase = suffix << shift;
                const uint32_t fillCount = 1u << shift;
                const uint32_t entry = (len << 24) | static_cast<uint32_t>(s);
                for (uint32_t j = 0; j < fillCount; ++j) {
                    l2[static_cast<size_t>(subOffset) + idxBase + j] = entry;
                }
                s = symNext[static_cast<size_t>(s)];
            }
        }
    }

    template <bool CollectStats>
    inline uint8_t decodeOne(BitReader64& br, uint64_t& l1Hits, uint64_t& l2Hits) const {
        br.ensure(k1Bits);
        const uint32_t idx1 = br.peekBits(k1Bits);
        const uint32_t e = l1[idx1];
        if ((e & 0x80000000u) == 0) {
            if constexpr (CollectStats) ++l1Hits;
            const int len = static_cast<int>((e >> 24) & 0x7Fu);
            if (len == 0) {
                throw std::runtime_error("TwoLevelLUT: invalid L1 entry encountered");
            }
            br.consumeBits(len);
            return static_cast<uint8_t>(e & 0xFFu);
        } else {
            if constexpr (CollectStats) ++l2Hits;
            const int subBits = static_cast<int>((e >> 24) & 0x7Fu);
            const uint32_t subOffset = e & 0x00FFFFFFu;
            const int totalBits = k1Bits + subBits;
            br.ensure(totalBits);
            const uint32_t full = br.peekBits(totalBits);
            const uint32_t idx2 = full & ((1u << subBits) - 1u);
            const uint32_t e2 = l2[static_cast<size_t>(subOffset) + idx2];
            const int len = static_cast<int>((e2 >> 24) & 0x7Fu);
            if (len == 0) {
                throw std::runtime_error("TwoLevelLUT: invalid L2 entry encountered");
            }
            br.consumeBits(len);
            return static_cast<uint8_t>(e2 & 0xFFu);
        }
    }

    size_t memoryBytes() const {
        return (l1.size() + l2.size()) * sizeof(uint32_t);
    }
};

} // namespace phuff
