#pragma once

#include "common.hpp"
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <stdexcept>
#include <vector>

namespace phuff {

enum class PHuffMode : uint8_t {
    GLOBAL_TREE = 0,
    BLOCK_TREE  = 1,
    NAIVE_TREE  = 2
};

constexpr uint8_t BLOCK_FLAG_RAW        = 0x80u;
constexpr uint8_t BLOCK_FLAG_RLE_SINGLE = 0x40u;
constexpr uint8_t BLOCK_PAD_MASK        = 0x07u;

struct PHuffHeader {
    uint8_t  magic[4] = {'P', 'H', 'U', 'F'};
    uint8_t  version  = 1;
    uint8_t  mode     = static_cast<uint8_t>(PHuffMode::GLOBAL_TREE);
    uint16_t flags    = 0; // optional header flags (e.g. k1Bits or reserved)
    uint64_t originalSize = 0;
    uint32_t blockSize    = 256u * 1024u;
    uint32_t numBlocks    = 0;
    uint32_t crc32        = 0;

    static constexpr size_t SERIALIZED_SIZE = 28;
};

struct BlockIndexEntry {
    uint32_t compBytes = 0;
    uint8_t  flags     = 0; // bit 7: RAW, bit 6: RLE single byte, bits 0..2: padBits (0..7)

    static constexpr size_t SERIALIZED_SIZE = 5;
};

struct PHuffArchive {
    PHuffHeader header;
    std::array<uint8_t, 256> globalLengths{};
    std::vector<std::pair<uint8_t, uint64_t>> naiveFreqs; // used only in NAIVE_TREE mode
    std::vector<BlockIndexEntry> index;
    std::vector<uint8_t> payload; // concatenated blocks

    size_t headerOverheadBytes() const {
        size_t base = PHuffHeader::SERIALIZED_SIZE;
        if (header.mode == static_cast<uint8_t>(PHuffMode::GLOBAL_TREE)) {
            base += 256;
        } else if (header.mode == static_cast<uint8_t>(PHuffMode::NAIVE_TREE)) {
            base += 2 + naiveFreqs.size() * 9;
        }
        base += index.size() * BlockIndexEntry::SERIALIZED_SIZE;
        return base;
    }

    size_t totalCompressedBytes() const {
        return headerOverheadBytes() + payload.size();
    }
};

namespace detail {
inline void putU16(uint8_t* dst, uint16_t v) {
    dst[0] = static_cast<uint8_t>(v & 0xFFu);
    dst[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
}
inline void putU32(uint8_t* dst, uint32_t v) {
    dst[0] = static_cast<uint8_t>(v & 0xFFu);
    dst[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    dst[2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    dst[3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
}
inline void putU64(uint8_t* dst, uint64_t v) {
    for (int i = 0; i < 8; ++i) dst[i] = static_cast<uint8_t>((v >> (8 * i)) & 0xFFu);
}
inline uint16_t getU16(const uint8_t* src) {
    return static_cast<uint16_t>(src[0]) | (static_cast<uint16_t>(src[1]) << 8);
}
inline uint32_t getU32(const uint8_t* src) {
    return static_cast<uint32_t>(src[0]) |
           (static_cast<uint32_t>(src[1]) << 8) |
           (static_cast<uint32_t>(src[2]) << 16) |
           (static_cast<uint32_t>(src[3]) << 24);
}
inline uint64_t getU64(const uint8_t* src) {
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) v |= (static_cast<uint64_t>(src[i]) << (8 * i));
    return v;
}
} // namespace detail

inline std::vector<uint8_t> serializeArchive(const PHuffArchive& ar) {
    std::vector<uint8_t> out(ar.totalCompressedBytes());
    size_t pos = 0;

    std::memcpy(out.data() + pos, ar.header.magic, 4); pos += 4;
    out[pos++] = ar.header.version;
    out[pos++] = ar.header.mode;
    detail::putU16(out.data() + pos, ar.header.flags); pos += 2;
    detail::putU64(out.data() + pos, ar.header.originalSize); pos += 8;
    detail::putU32(out.data() + pos, ar.header.blockSize); pos += 4;
    detail::putU32(out.data() + pos, ar.header.numBlocks); pos += 4;
    detail::putU32(out.data() + pos, ar.header.crc32); pos += 4;

    if (ar.header.mode == static_cast<uint8_t>(PHuffMode::GLOBAL_TREE)) {
        std::memcpy(out.data() + pos, ar.globalLengths.data(), 256);
        pos += 256;
    } else if (ar.header.mode == static_cast<uint8_t>(PHuffMode::NAIVE_TREE)) {
        detail::putU16(out.data() + pos, static_cast<uint16_t>(ar.naiveFreqs.size()));
        pos += 2;
        for (const auto& kv : ar.naiveFreqs) {
            out[pos++] = kv.first;
            detail::putU64(out.data() + pos, kv.second);
            pos += 8;
        }
    }

    for (const auto& entry : ar.index) {
        detail::putU32(out.data() + pos, entry.compBytes); pos += 4;
        out[pos++] = entry.flags;
    }

    if (!ar.payload.empty()) {
        std::memcpy(out.data() + pos, ar.payload.data(), ar.payload.size());
    }
    return out;
}

inline PHuffArchive deserializeArchive(const uint8_t* data, size_t len) {
    if (len < PHuffHeader::SERIALIZED_SIZE) {
        throw std::runtime_error("Corrupt PHUFF archive: truncated header");
    }
    PHuffArchive ar;
    size_t pos = 0;
    std::memcpy(ar.header.magic, data + pos, 4); pos += 4;
    if (std::memcmp(ar.header.magic, "PHUF", 4) != 0) {
        throw std::runtime_error("Invalid PHUFF magic");
    }
    ar.header.version = data[pos++];
    ar.header.mode = data[pos++];
    ar.header.flags = detail::getU16(data + pos); pos += 2;
    ar.header.originalSize = detail::getU64(data + pos); pos += 8;
    ar.header.blockSize = detail::getU32(data + pos); pos += 4;
    ar.header.numBlocks = detail::getU32(data + pos); pos += 4;
    ar.header.crc32 = detail::getU32(data + pos); pos += 4;

    if (ar.header.mode == static_cast<uint8_t>(PHuffMode::GLOBAL_TREE)) {
        if (pos + 256 > len) throw std::runtime_error("Truncated global codebook");
        std::memcpy(ar.globalLengths.data(), data + pos, 256);
        pos += 256;
    } else if (ar.header.mode == static_cast<uint8_t>(PHuffMode::NAIVE_TREE)) {
        if (pos + 2 > len) throw std::runtime_error("Truncated naive table count");
        uint16_t cnt = detail::getU16(data + pos); pos += 2;
        if (pos + static_cast<size_t>(cnt) * 9 > len) throw std::runtime_error("Truncated naive freq table");
        ar.naiveFreqs.resize(cnt);
        for (uint16_t i = 0; i < cnt; ++i) {
            uint8_t sym = data[pos++];
            uint64_t f = detail::getU64(data + pos); pos += 8;
            ar.naiveFreqs[i] = {sym, f};
        }
    }

    size_t indexBytes = static_cast<size_t>(ar.header.numBlocks) * BlockIndexEntry::SERIALIZED_SIZE;
    if (pos + indexBytes > len) throw std::runtime_error("Truncated block index");
    ar.index.resize(ar.header.numBlocks);
    for (uint32_t b = 0; b < ar.header.numBlocks; ++b) {
        ar.index[b].compBytes = detail::getU32(data + pos); pos += 4;
        ar.index[b].flags = data[pos++];
    }

    ar.payload.assign(data + pos, data + len);
    return ar;
}

inline bool saveArchiveToFile(const PHuffArchive& ar, const std::filesystem::path& p) {
    auto bytes = serializeArchive(ar);
    return writeFileBytes(p, bytes.data(), bytes.size());
}

inline PHuffArchive loadArchiveFromFile(const std::filesystem::path& p) {
    auto bytes = readFileBytes(p);
    return deserializeArchive(bytes.data(), bytes.size());
}

} // namespace phuff
