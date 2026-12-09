#pragma once

#include "common.hpp"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <omp.h>
#include <vector>

namespace phuff {

inline void countFrequencySeq(const uint8_t* data, size_t n, uint64_t freq[256]) {
    std::memset(freq, 0, 256 * sizeof(uint64_t));
    if (n == 0 || data == nullptr) {
        return;
    }
    for (size_t i = 0; i < n; ++i) {
        ++freq[data[i]];
    }
}

// Fast single-thread 4-way unrolled histogram (breaks store-to-load forwarding stalls).
inline void countFrequencySeq4Way(const uint8_t* data, size_t n, uint64_t freq[256]) {
    std::memset(freq, 0, 256 * sizeof(uint64_t));
    if (n == 0 || data == nullptr) {
        return;
    }
    uint64_t h[4][256] = {};
    size_t i = 0;
    while (i + 4 <= n) {
        ++h[0][data[i]];
        ++h[1][data[i + 1]];
        ++h[2][data[i + 2]];
        ++h[3][data[i + 3]];
        i += 4;
    }
    while (i < n) {
        ++h[0][data[i]];
        ++i;
    }
    for (int s = 0; s < 256; ++s) {
        freq[s] = h[0][s] + h[1][s] + h[2][s] + h[3][s];
    }
}

struct alignas(64) ThreadHist4Way {
    uint64_t h[4][256];
};

inline void countFrequencyOMP4Way(const uint8_t* data, size_t n, uint64_t freq[256], int numThreads) {
    std::memset(freq, 0, 256 * sizeof(uint64_t));
    if (n == 0 || data == nullptr) {
        return;
    }

    int actualThreads = (numThreads > 0) ? numThreads : omp_get_max_threads();
    if (actualThreads < 1) {
        actualThreads = 1;
    }
    if (n < 4096) {
        actualThreads = 1;
    }

    std::vector<ThreadHist4Way> localHists(static_cast<size_t>(actualThreads));

    #pragma omp parallel num_threads(actualThreads)
    {
        const int tid = omp_get_thread_num();
        const int nthreads = omp_get_num_threads();

        const size_t chunk = n / static_cast<size_t>(nthreads);
        const size_t rem = n % static_cast<size_t>(nthreads);
        const size_t tIdx = static_cast<size_t>(tid);
        const size_t start = tIdx * chunk + std::min(tIdx, rem);
        const size_t end = start + chunk + (tIdx < rem ? 1ULL : 0ULL);

        uint64_t (*h)[256] = localHists[tIdx].h;
        std::memset(h, 0, sizeof(ThreadHist4Way));

        size_t i = start;
        while (i + 4 <= end) {
            const uint8_t b0 = data[i];
            const uint8_t b1 = data[i + 1];
            const uint8_t b2 = data[i + 2];
            const uint8_t b3 = data[i + 3];
            ++h[0][b0];
            ++h[1][b1];
            ++h[2][b2];
            ++h[3][b3];
            i += 4;
        }
        while (i < end) {
            ++h[0][data[i]];
            ++i;
        }

        #pragma omp barrier

        #pragma omp for schedule(static)
        for (int s = 0; s < 256; ++s) {
            uint64_t sum = 0;
            for (int t = 0; t < nthreads; ++t) {
                sum += localHists[static_cast<size_t>(t)].h[0][s] +
                       localHists[static_cast<size_t>(t)].h[1][s] +
                       localHists[static_cast<size_t>(t)].h[2][s] +
                       localHists[static_cast<size_t>(t)].h[3][s];
            }
            freq[s] = sum;
        }
    }
}

} // namespace phuff
