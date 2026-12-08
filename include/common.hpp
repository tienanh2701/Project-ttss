#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <omp.h>
#include <stdexcept>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace phuff {

inline double nowSec() {
    return omp_get_wtime();
}

struct Timer {
    double start = 0.0;
    Timer() : start(omp_get_wtime()) {}
    void reset() { start = omp_get_wtime(); }
    double elapsed() const { return omp_get_wtime() - start; }
};

struct PhaseTimings {
    double tFreq = 0.0;
    double tTree = 0.0;
    double tEncode = 0.0;
    double tDecode = 0.0;
    double tTotalCompress() const { return tFreq + tTree + tEncode; }
};

inline std::filesystem::path pathFromUtf8(const std::string& utf8) {
#ifdef _WIN32
    if (utf8.empty()) return std::filesystem::path();
    int needed = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), (int)utf8.size(), nullptr, 0);
    if (needed <= 0) return std::filesystem::path(utf8);
    std::wstring w(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), (int)utf8.size(), &w[0], needed);
    return std::filesystem::path(w);
#else
    return std::filesystem::path(utf8);
#endif
}

inline FILE* openFileBin(const std::filesystem::path& p, bool write) {
#ifdef _WIN32
    return _wfopen(p.c_str(), write ? L"wb" : L"rb");
#else
    return std::fopen(p.c_str(), write ? "wb" : "rb");
#endif
}

inline std::vector<uint8_t> readFileBytes(const std::filesystem::path& p) {
    FILE* f = openFileBin(p, false);
    if (!f) {
        throw std::runtime_error("Cannot open file for reading: " + p.string());
    }
#ifdef _WIN32
    if (_fseeki64(f, 0, SEEK_END) != 0) { std::fclose(f); throw std::runtime_error("fseek failed"); }
    long long fsize = _ftelli64(f);
    if (_fseeki64(f, 0, SEEK_SET) != 0) { std::fclose(f); throw std::runtime_error("fseek rewind failed"); }
#else
    if (fseeko(f, 0, SEEK_END) != 0) { std::fclose(f); throw std::runtime_error("fseeko failed"); }
    off_t fsize = ftello(f);
    if (fseeko(f, 0, SEEK_SET) != 0) { std::fclose(f); throw std::runtime_error("fseeko rewind failed"); }
#endif
    if (fsize < 0) { std::fclose(f); throw std::runtime_error("Invalid file size"); }
    std::vector<uint8_t> out(static_cast<size_t>(fsize));
    size_t offset = 0;
    while (offset < out.size()) {
        size_t chunk = std::min<size_t>(out.size() - offset, 64ULL * 1024ULL * 1024ULL);
        size_t got = std::fread(out.data() + offset, 1, chunk, f);
        if (got == 0) {
            std::fclose(f);
            throw std::runtime_error("Unexpected EOF while reading file");
        }
        offset += got;
    }
    std::fclose(f);
    return out;
}

inline bool writeFileBytes(const std::filesystem::path& p, const uint8_t* data, size_t len) {
    if (!p.parent_path().empty()) {
        std::error_code ec;
        std::filesystem::create_directories(p.parent_path(), ec);
    }
    FILE* f = openFileBin(p, true);
    if (!f) return false;
    size_t offset = 0;
    while (offset < len) {
        size_t chunk = std::min<size_t>(len - offset, 64ULL * 1024ULL * 1024ULL);
        size_t put = std::fwrite(data + offset, 1, chunk, f);
        if (put != chunk) {
            std::fclose(f);
            return false;
        }
        offset += put;
    }
    std::fclose(f);
    return true;
}

class MappedFile {
public:
    MappedFile() = default;
    ~MappedFile() { close(); }

    MappedFile(const MappedFile&) = delete;
    MappedFile& operator=(const MappedFile&) = delete;

    MappedFile(MappedFile&& other) noexcept { *this = std::move(other); }
    MappedFile& operator=(MappedFile&& other) noexcept {
        if (this != &other) {
            close();
#ifdef _WIN32
            hFile_ = other.hFile_;
            hMap_ = other.hMap_;
            other.hFile_ = INVALID_HANDLE_VALUE;
            other.hMap_ = nullptr;
#else
            fd_ = other.fd_;
            other.fd_ = -1;
#endif
            data_ = other.data_;
            size_ = other.size_;
            other.data_ = nullptr;
            other.size_ = 0;
        }
        return *this;
    }

    bool open(const std::filesystem::path& p) {
        close();
#ifdef _WIN32
        hFile_ = CreateFileW(
            p.c_str(),
            GENERIC_READ,
            FILE_SHARE_READ,
            nullptr,
            OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN,
            nullptr
        );
        if (hFile_ == INVALID_HANDLE_VALUE) return false;
        LARGE_INTEGER li{};
        if (!GetFileSizeEx(hFile_, &li)) { close(); return false; }
        size_ = static_cast<size_t>(li.QuadPart);
        if (size_ == 0) return true;
        hMap_ = CreateFileMappingW(hFile_, nullptr, PAGE_READONLY, 0, 0, nullptr);
        if (!hMap_) { close(); return false; }
        data_ = static_cast<const uint8_t*>(MapViewOfFile(hMap_, FILE_MAP_READ, 0, 0, 0));
        if (!data_) { close(); return false; }
        return true;
#else
        fd_ = ::open(p.c_str(), O_RDONLY);
        if (fd_ < 0) return false;
        struct stat st{};
        if (fstat(fd_, &st) != 0) { close(); return false; }
        size_ = static_cast<size_t>(st.st_size);
        if (size_ == 0) return true;
        void* ptr = ::mmap(nullptr, size_, PROT_READ, MAP_PRIVATE, fd_, 0);
        if (ptr == MAP_FAILED) { close(); return false; }
        data_ = static_cast<const uint8_t*>(ptr);
        return true;
#endif
    }

    void close() {
#ifdef _WIN32
        if (data_) { UnmapViewOfFile(data_); data_ = nullptr; }
        if (hMap_) { CloseHandle(hMap_); hMap_ = nullptr; }
        if (hFile_ != INVALID_HANDLE_VALUE) { CloseHandle(hFile_); hFile_ = INVALID_HANDLE_VALUE; }
#else
        if (data_) { ::munmap(const_cast<uint8_t*>(data_), size_); data_ = nullptr; }
        if (fd_ >= 0) { ::close(fd_); fd_ = -1; }
#endif
        size_ = 0;
    }

    const uint8_t* data() const { return data_; }
    size_t size() const { return size_; }

private:
#ifdef _WIN32
    HANDLE hFile_ = INVALID_HANDLE_VALUE;
    HANDLE hMap_ = nullptr;
#else
    int fd_ = -1;
#endif
    const uint8_t* data_ = nullptr;
    size_t size_ = 0;
};

namespace detail {
inline const std::array<std::array<uint32_t, 256>, 8>& getCrcTables() {
    static const auto tables = []() {
        std::array<std::array<uint32_t, 256>, 8> t{};
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) {
                c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            }
            t[0][i] = c;
        }
        for (int slice = 1; slice < 8; ++slice) {
            for (uint32_t i = 0; i < 256; ++i) {
                t[slice][i] = (t[slice - 1][i] >> 8) ^ t[0][t[slice - 1][i] & 0xFFu];
            }
        }
        return t;
    }();
    return tables;
}
} // namespace detail

inline uint32_t computeCRC32(const uint8_t* data, size_t len) {
    const auto& t = detail::getCrcTables();
    uint32_t crc = 0xFFFFFFFFu;
    size_t i = 0;
    while (i + 8 <= len) {
        uint32_t d0 = uint32_t(data[i]) | (uint32_t(data[i + 1]) << 8) |
                      (uint32_t(data[i + 2]) << 16) | (uint32_t(data[i + 3]) << 24);
        uint32_t d1 = uint32_t(data[i + 4]) | (uint32_t(data[i + 5]) << 8) |
                      (uint32_t(data[i + 6]) << 16) | (uint32_t(data[i + 7]) << 24);
        crc ^= d0;
        crc = t[7][crc & 0xFFu] ^
              t[6][(crc >> 8) & 0xFFu] ^
              t[5][(crc >> 16) & 0xFFu] ^
              t[4][(crc >> 24) & 0xFFu] ^
              t[3][d1 & 0xFFu] ^
              t[2][(d1 >> 8) & 0xFFu] ^
              t[1][(d1 >> 16) & 0xFFu] ^
              t[0][(d1 >> 24) & 0xFFu];
        i += 8;
    }
    while (i < len) {
        crc = (crc >> 8) ^ t[0][(crc ^ data[i]) & 0xFFu];
        ++i;
    }
    return crc ^ 0xFFFFFFFFu;
}

inline bool verifyBuffersEqual(const uint8_t* a, size_t na, const uint8_t* b, size_t nb) {
    if (na != nb) return false;
    if (na == 0) return true;
    return std::memcmp(a, b, na) == 0;
}

inline double computeEntropy(const uint64_t freq[256], size_t totalBytes) {
    if (totalBytes == 0) return 0.0;
    double invN = 1.0 / static_cast<double>(totalBytes);
    double h = 0.0;
    for (int i = 0; i < 256; ++i) {
        if (freq[i] > 0) {
            double p = static_cast<double>(freq[i]) * invN;
            h -= p * std::log2(p);
        }
    }
    return h;
}

inline std::vector<uint64_t> exclusivePrefixSum(const std::vector<uint32_t>& sizes, uint64_t& totalOut) {
    std::vector<uint64_t> offsets(sizes.size(), 0);
    uint64_t acc = 0;
    for (size_t i = 0; i < sizes.size(); ++i) {
        offsets[i] = acc;
        acc += sizes[i];
    }
    totalOut = acc;
    return offsets;
}

struct SplitMix64 {
    uint64_t state;
    explicit SplitMix64(uint64_t seed = 0x9E3779B97F4A7C15ULL) : state(seed) {}
    uint64_t next64() {
        uint64_t z = (state += 0x9E3779B97F4A7C15ULL);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
        return z ^ (z >> 31);
    }
};

struct Xoroshiro128Plus {
    uint64_t s[2];
    explicit Xoroshiro128Plus(uint64_t seed = 1) {
        SplitMix64 sm(seed);
        s[0] = sm.next64();
        s[1] = sm.next64();
        if ((s[0] | s[1]) == 0) s[0] = 0x123456789ABCDEF0ULL;
    }
    static inline uint64_t rotl(uint64_t x, int k) {
        return (x << k) | (x >> (64 - k));
    }
    uint64_t next64() {
        uint64_t s0 = s[0];
        uint64_t s1 = s[1];
        uint64_t result = s0 + s1;
        s1 ^= s0;
        s[0] = rotl(s0, 24) ^ s1 ^ (s1 << 16);
        s[1] = rotl(s1, 37);
        return result;
    }
    double nextDouble() {
        return static_cast<double>(next64() >> 11) * 0x1.0p-53;
    }
};

} // namespace phuff
