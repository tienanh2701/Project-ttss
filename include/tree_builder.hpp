#pragma once

#include "common.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <omp.h>
#include <queue>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace phuff {

// ============================================================================
// Naive Huffman Tree (Case 1 Baseline)
// ============================================================================

struct NaiveNode {
    uint64_t freq = 0;
    int sym = -1;
    NaiveNode* left = nullptr;
    NaiveNode* right = nullptr;
};

inline void freeNaiveTree(NaiveNode* root) {
    if (!root) return;
    std::vector<NaiveNode*> stack;
    stack.reserve(512);
    stack.push_back(root);
    while (!stack.empty()) {
        NaiveNode* cur = stack.back();
        stack.pop_back();
        if (cur->left) stack.push_back(cur->left);
        if (cur->right) stack.push_back(cur->right);
        delete cur;
    }
}

inline NaiveNode* buildNaiveTree(const uint64_t freq[256]) {
    struct QueueItem {
        uint64_t freq;
        uint64_t order;
        NaiveNode* node;
        bool operator>(const QueueItem& other) const {
            if (freq != other.freq) return freq > other.freq;
            return order > other.order;
        }
    };

    std::priority_queue<QueueItem, std::vector<QueueItem>, std::greater<QueueItem>> pq;
    uint64_t nextOrder = 0;

    for (int s = 0; s < 256; ++s) {
        if (freq[s] > 0) {
            NaiveNode* leaf = new NaiveNode{freq[s], s, nullptr, nullptr};
            pq.push(QueueItem{freq[s], nextOrder++, leaf});
        }
    }

    if (pq.empty()) {
        return nullptr;
    }

    while (pq.size() > 1) {
        QueueItem a = pq.top();
        pq.pop();
        QueueItem b = pq.top();
        pq.pop();
        NaiveNode* parent = new NaiveNode{a.freq + b.freq, -1, a.node, b.node};
        pq.push(QueueItem{parent->freq, nextOrder++, parent});
    }

    return pq.top().node;
}

inline void extractNaiveCodes(const NaiveNode* root, std::array<std::string, 256>& outCodes) {
    for (auto& s : outCodes) {
        s.clear();
    }
    if (!root) return;
    if (!root->left && !root->right) {
        if (root->sym >= 0 && root->sym < 256) {
            outCodes[static_cast<size_t>(root->sym)] = "0";
        }
        return;
    }

    struct StackFrame {
        const NaiveNode* node;
        std::string code;
    };
    std::vector<StackFrame> stack;
    stack.reserve(512);
    stack.push_back({root, ""});
    while (!stack.empty()) {
        StackFrame cur = std::move(stack.back());
        stack.pop_back();
        if (!cur.node->left && !cur.node->right) {
            if (cur.node->sym >= 0 && cur.node->sym < 256) {
                outCodes[static_cast<size_t>(cur.node->sym)] = std::move(cur.code);
            }
            continue;
        }
        if (cur.node->right) {
            stack.push_back({cur.node->right, cur.code + '1'});
        }
        if (cur.node->left) {
            stack.push_back({cur.node->left, cur.code + '0'});
        }
    }
}

inline void buildLengthsNaivePQ(
    const uint64_t* freq,
    int alphabetSize,
    std::vector<uint8_t>& outLengths) {
    if (alphabetSize <= 0) {
        outLengths.clear();
        return;
    }
    outLengths.assign(static_cast<size_t>(alphabetSize), 0);

    struct QueueItem {
        uint64_t freq;
        uint64_t order;
        NaiveNode* node;
        bool operator>(const QueueItem& other) const {
            if (freq != other.freq) return freq > other.freq;
            return order > other.order;
        }
    };

    std::priority_queue<QueueItem, std::vector<QueueItem>, std::greater<QueueItem>> pq;
    uint64_t nextOrder = 0;

    for (int s = 0; s < alphabetSize; ++s) {
        if (freq[s] > 0) {
            NaiveNode* leaf = new NaiveNode{freq[s], s, nullptr, nullptr};
            pq.push(QueueItem{freq[s], nextOrder++, leaf});
        }
    }

    if (pq.empty()) {
        return;
    }
    if (pq.size() == 1) {
        NaiveNode* only = pq.top().node;
        if (only->sym >= 0 && only->sym < alphabetSize) {
            outLengths[static_cast<size_t>(only->sym)] = 1;
        }
        freeNaiveTree(only);
        return;
    }

    while (pq.size() > 1) {
        QueueItem a = pq.top();
        pq.pop();
        QueueItem b = pq.top();
        pq.pop();
        NaiveNode* parent = new NaiveNode{a.freq + b.freq, -1, a.node, b.node};
        pq.push(QueueItem{parent->freq, nextOrder++, parent});
    }

    NaiveNode* root = pq.top().node;
    std::vector<std::pair<const NaiveNode*, uint32_t>> stack;
    stack.reserve(512);
    stack.emplace_back(root, 0u);
    while (!stack.empty()) {
        const NaiveNode* cur = stack.back().first;
        const uint32_t depth = stack.back().second;
        stack.pop_back();
        if (!cur->left && !cur->right) {
            if (cur->sym >= 0 && cur->sym < alphabetSize) {
                outLengths[static_cast<size_t>(cur->sym)] = static_cast<uint8_t>(depth);
            }
            continue;
        }
        if (cur->right) {
            stack.emplace_back(cur->right, depth + 1u);
        }
        if (cur->left) {
            stack.emplace_back(cur->left, depth + 1u);
        }
    }
    freeNaiveTree(root);
}

namespace detail {

struct SymFreq {
    uint64_t freq;
    int sym;
};

inline void parallelSortSymFreq(std::vector<SymFreq>& active, int numThreads) {
    const size_t m = active.size();
    auto cmp = [](const SymFreq& a, const SymFreq& b) {
        if (a.freq != b.freq) return a.freq < b.freq;
        return a.sym < b.sym;
    };

    if (m < 4096 || numThreads <= 1) {
        std::sort(active.begin(), active.end(), cmp);
        return;
    }

    int T = std::min(numThreads, 32);
    if (static_cast<size_t>(T) > m / 1024) {
        T = static_cast<int>(std::max<size_t>(1, m / 1024));
    }
    if (T <= 1) {
        std::sort(active.begin(), active.end(), cmp);
        return;
    }

    std::vector<size_t> bounds(static_cast<size_t>(T) + 1, 0);
    for (int t = 0; t <= T; ++t) {
        bounds[static_cast<size_t>(t)] = (static_cast<size_t>(t) * m) / static_cast<size_t>(T);
    }

    #pragma omp parallel num_threads(T)
    {
        int tid = omp_get_thread_num();
        if (tid < T) {
            std::sort(
                active.begin() + static_cast<ptrdiff_t>(bounds[static_cast<size_t>(tid)]),
                active.begin() + static_cast<ptrdiff_t>(bounds[static_cast<size_t>(tid + 1)]),
                cmp
            );
        }
    }

    std::vector<SymFreq> scratch(m);
    std::vector<size_t> curBounds = std::move(bounds);
    while (curBounds.size() > 2) {
        size_t numRuns = curBounds.size() - 1;
        size_t pairs = numRuns / 2;
        std::vector<size_t> nextBounds;
        nextBounds.reserve(pairs + 2);
        nextBounds.push_back(0);
        for (size_t p = 0; p < pairs; ++p) {
            nextBounds.push_back(curBounds[2 * p + 2]);
        }
        if (numRuns % 2 == 1) {
            nextBounds.push_back(curBounds.back());
        }

        #pragma omp parallel for num_threads(static_cast<int>(std::max<size_t>(1, pairs))) schedule(static)
        for (size_t p = 0; p < pairs; ++p) {
            size_t l = curBounds[2 * p];
            size_t mid = curBounds[2 * p + 1];
            size_t r = curBounds[2 * p + 2];
            std::merge(
                active.begin() + static_cast<ptrdiff_t>(l),
                active.begin() + static_cast<ptrdiff_t>(mid),
                active.begin() + static_cast<ptrdiff_t>(mid),
                active.begin() + static_cast<ptrdiff_t>(r),
                scratch.begin() + static_cast<ptrdiff_t>(l),
                cmp
            );
        }
        if (numRuns % 2 == 1) {
            size_t tailStart = curBounds[curBounds.size() - 2];
            std::copy(
                active.begin() + static_cast<ptrdiff_t>(tailStart),
                active.end(),
                scratch.begin() + static_cast<ptrdiff_t>(tailStart)
            );
        }
        active.swap(scratch);
        curBounds.swap(nextBounds);
    }
}

inline int mergePathRank(
    const uint64_t* nodeWeight,
    int lHead,
    int kL,
    int iHead,
    int kI,
    int diag) {
    int lo = std::max(0, diag - kI);
    int hi = std::min(kL, diag);
    while (lo < hi) {
        int mid = lo + (hi - lo + 1) / 2;
        int b = diag - mid;
        if (nodeWeight[lHead + mid - 1] <= nodeWeight[iHead + b]) {
            lo = mid;
        } else {
            hi = mid - 1;
        }
    }
    return lo;
}

} // namespace detail

// ============================================================================
// Moffat & Katajainen (1995) 3-Pass In-Place Huffman Codeword-Length Builder
// Works for ANY alphabetSize >= 0 (e.g. 64 .. 262144+).
// ============================================================================

inline void buildLengthsMoffatKatajainen(
    const uint64_t* freq,
    int alphabetSize,
    std::vector<uint8_t>& outLengths) {
    if (alphabetSize <= 0) {
        outLengths.clear();
        return;
    }
    outLengths.assign(static_cast<size_t>(alphabetSize), 0);

    std::vector<detail::SymFreq> active;
    active.reserve(static_cast<size_t>(std::min(alphabetSize, 65536)));
    for (int s = 0; s < alphabetSize; ++s) {
        if (freq[s] > 0) {
            active.push_back({freq[s], s});
        }
    }

    const int m = static_cast<int>(active.size());
    if (m == 0) {
        return;
    }
    if (m == 1) {
        outLengths[static_cast<size_t>(active[0].sym)] = 1;
        return;
    }

    std::sort(active.begin(), active.end(), [](const detail::SymFreq& a, const detail::SymFreq& b) {
        if (a.freq != b.freq) return a.freq < b.freq;
        return a.sym < b.sym;
    });

    std::vector<uint64_t> A(static_cast<size_t>(m));
    for (int i = 0; i < m; ++i) {
        A[static_cast<size_t>(i)] = active[static_cast<size_t>(i)].freq;
    }

    // Pass 1: Build tree in-place in A[0 .. m-1]
    int leaf = 0;
    int root = 0;
    for (int next = 0; next < m - 1; ++next) {
        uint64_t sum = 0;
        for (int k = 0; k < 2; ++k) {
            if (leaf >= m || (root < next && A[static_cast<size_t>(root)] < A[static_cast<size_t>(leaf)])) {
                sum += A[static_cast<size_t>(root)];
                A[static_cast<size_t>(root)] = static_cast<uint64_t>(next);
                ++root;
            } else {
                sum += A[static_cast<size_t>(leaf)];
                ++leaf;
            }
        }
        A[static_cast<size_t>(next)] = sum;
    }

    // Pass 2: Convert parent indices into internal-node depths
    A[static_cast<size_t>(m - 2)] = 0;
    for (int i = m - 3; i >= 0; --i) {
        A[static_cast<size_t>(i)] = A[static_cast<size_t>(A[static_cast<size_t>(i)])] + 1;
    }

    // Pass 3: Convert internal-node depths into leaf depths (right-to-left)
    int avail = 1;
    int used = 0;
    int depth = 0;
    int rPtr = m - 2;
    int wPtr = m - 1;
    while (avail > 0) {
        while (rPtr >= 0 && static_cast<int>(A[static_cast<size_t>(rPtr)]) == depth) {
            ++used;
            --rPtr;
        }
        while (avail > used) {
            A[static_cast<size_t>(wPtr--)] = static_cast<uint64_t>(depth);
            --avail;
        }
        avail = 2 * used;
        ++depth;
        used = 0;
    }

    for (int i = 0; i < m; ++i) {
        outLengths[static_cast<size_t>(active[static_cast<size_t>(i)].sym)] =
            static_cast<uint8_t>(A[static_cast<size_t>(i)]);
    }
}

// ============================================================================
// Ostadzadeh et al. (2007) CREW PRAM Parallel CLGeneration via OpenMP
// Works for ANY alphabetSize >= 0 (e.g. 64 .. 262144+).
// ============================================================================

inline void buildLengthsOstadzadehOMP(
    const uint64_t* freq,
    int alphabetSize,
    std::vector<uint8_t>& outLengths,
    int numThreads) {
    if (alphabetSize <= 0) {
        outLengths.clear();
        return;
    }
    outLengths.assign(static_cast<size_t>(alphabetSize), 0);

    std::vector<detail::SymFreq> active;
    active.reserve(static_cast<size_t>(std::min(alphabetSize, 65536)));
    for (int s = 0; s < alphabetSize; ++s) {
        if (freq[s] > 0) {
            active.push_back({freq[s], s});
        }
    }

    const int m = static_cast<int>(active.size());
    if (m == 0) {
        return;
    }
    if (m == 1) {
        outLengths[static_cast<size_t>(active[0].sym)] = 1;
        return;
    }

    int actualThreads = (numThreads > 0) ? numThreads : omp_get_max_threads();
    if (actualThreads < 1) {
        actualThreads = 1;
    }

    detail::parallelSortSymFreq(active, actualThreads);

    const int totalNodes = 2 * m - 1;
    const int rootNode = 2 * m - 2;
    const int numInternal = m - 1;
    const int rootIdx = numInternal - 1;

    std::vector<uint64_t> nodeWeight(static_cast<size_t>(totalNodes), 0);
    std::vector<int> parent(static_cast<size_t>(totalNodes), -1);
    std::vector<int> batch(static_cast<size_t>(m), 0);

    std::vector<int> jumpParent(static_cast<size_t>(numInternal));
    std::vector<int> nextParent(static_cast<size_t>(numInternal));
    std::vector<int> jumpDist(static_cast<size_t>(numInternal));
    std::vector<int> nextDist(static_cast<size_t>(numInternal));

    int lHead = 0;
    int iHead = m;
    int iTail = m;
    int kL = 0;
    int kI = 0;
    int roundPairs = 0;
    int usedL = 0;
    int usedI = 0;
    int baseInternal = m;
    bool phase1Stop[2] = {false, false};
    bool parBatch[2] = {false, false};
    bool keepGoingArr[2] = {true, true};
    int changedFlag = 0;

    auto findEnd = [&](int lo, int hi, uint64_t wMin) -> int {
        while (lo < hi) {
            int mid = lo + (hi - lo) / 2;
            if ((nodeWeight[static_cast<size_t>(mid)] - wMin) < wMin) {
                lo = mid + 1;
            } else {
                hi = mid;
            }
        }
        return lo;
    };

    #pragma omp parallel num_threads(actualThreads)
    {
        #pragma omp for schedule(static)
        for (int i = 0; i < m; ++i) {
            nodeWeight[static_cast<size_t>(i)] = active[static_cast<size_t>(i)].freq;
        }

        // Phase 1: Parallel batch-merging over [w_min, 2 * w_min)
        int p1Iter = 0;
        while (true) {
            const int slot = p1Iter & 1;
            #pragma omp single
            {
                phase1Stop[slot] = false;
                parBatch[slot] = false;
                const int remL = m - lHead;
                const int remI = iTail - iHead;
                if (remL + remI <= 1) {
                    phase1Stop[slot] = true;
                } else {
                    uint64_t wMin = 0;
                    if (remL > 0 && remI > 0) {
                        wMin = std::min(
                            nodeWeight[static_cast<size_t>(lHead)],
                            nodeWeight[static_cast<size_t>(iHead)]
                        );
                    } else if (remL > 0) {
                        wMin = nodeWeight[static_cast<size_t>(lHead)];
                    } else {
                        wMin = nodeWeight[static_cast<size_t>(iHead)];
                    }

                    const int lEnd = (remL > 0) ? findEnd(lHead, m, wMin) : lHead;
                    const int iEnd = (remI > 0) ? findEnd(iHead, iTail, wMin) : iHead;
                    kL = lEnd - lHead;
                    kI = iEnd - iHead;
                    const int roundK = kL + kI;

                    if (roundK == 1) {
                        const int u = (kL == 1) ? lHead++ : iHead++;
                        int v = -1;
                        if (iHead >= iTail ||
                            (lHead < m && nodeWeight[static_cast<size_t>(lHead)] <= nodeWeight[static_cast<size_t>(iHead)])) {
                            v = lHead++;
                        } else {
                            v = iHead++;
                        }
                        const int nn = iTail++;
                        nodeWeight[static_cast<size_t>(nn)] =
                            nodeWeight[static_cast<size_t>(u)] + nodeWeight[static_cast<size_t>(v)];
                        parent[static_cast<size_t>(u)] = nn;
                        parent[static_cast<size_t>(v)] = nn;
                    } else {
                        roundPairs = roundK / 2;
                        const int totalTake = 2 * roundPairs;
                        usedL = detail::mergePathRank(nodeWeight.data(), lHead, kL, iHead, kI, totalTake);
                        usedI = totalTake - usedL;
                        baseInternal = iTail;

                        if (totalTake < 512) {
                            int ai = 0;
                            int bi = 0;
                            int outIdx = 0;
                            while (ai < usedL && bi < usedI) {
                                if (nodeWeight[static_cast<size_t>(lHead + ai)] <=
                                    nodeWeight[static_cast<size_t>(iHead + bi)]) {
                                    batch[static_cast<size_t>(outIdx++)] = lHead + ai++;
                                } else {
                                    batch[static_cast<size_t>(outIdx++)] = iHead + bi++;
                                }
                            }
                            while (ai < usedL) {
                                batch[static_cast<size_t>(outIdx++)] = lHead + ai++;
                            }
                            while (bi < usedI) {
                                batch[static_cast<size_t>(outIdx++)] = iHead + bi++;
                            }
                            for (int p = 0; p < roundPairs; ++p) {
                                const int u = batch[static_cast<size_t>(2 * p)];
                                const int v = batch[static_cast<size_t>(2 * p + 1)];
                                const int nn = baseInternal + p;
                                nodeWeight[static_cast<size_t>(nn)] =
                                    nodeWeight[static_cast<size_t>(u)] + nodeWeight[static_cast<size_t>(v)];
                                parent[static_cast<size_t>(u)] = nn;
                                parent[static_cast<size_t>(v)] = nn;
                            }
                            lHead += usedL;
                            iHead += usedI;
                            iTail += roundPairs;
                        } else {
                            parBatch[slot] = true;
                        }
                    }
                }
            } // implicit barrier

            if (phase1Stop[slot]) {
                break;
            }

            if (parBatch[slot]) {
                const int tid = omp_get_thread_num();
                const int nthreads = omp_get_num_threads();
                const int totalTake = 2 * roundPairs;
                const int diag0 = static_cast<int>((static_cast<int64_t>(tid) * totalTake) / nthreads);
                const int diag1 = static_cast<int>((static_cast<int64_t>(tid + 1) * totalTake) / nthreads);

                if (diag0 < diag1) {
                    int a0 = detail::mergePathRank(nodeWeight.data(), lHead, kL, iHead, kI, diag0);
                    int b0 = diag0 - a0;
                    const int a1 = detail::mergePathRank(nodeWeight.data(), lHead, kL, iHead, kI, diag1);
                    const int b1 = diag1 - a1;

                    int outIdx = diag0;
                    while (a0 < a1 && b0 < b1) {
                        if (nodeWeight[static_cast<size_t>(lHead + a0)] <=
                            nodeWeight[static_cast<size_t>(iHead + b0)]) {
                            batch[static_cast<size_t>(outIdx++)] = lHead + a0++;
                        } else {
                            batch[static_cast<size_t>(outIdx++)] = iHead + b0++;
                        }
                    }
                    while (a0 < a1) {
                        batch[static_cast<size_t>(outIdx++)] = lHead + a0++;
                    }
                    while (b0 < b1) {
                        batch[static_cast<size_t>(outIdx++)] = iHead + b0++;
                    }
                }

                #pragma omp barrier

                #pragma omp for schedule(static)
                for (int p = 0; p < roundPairs; ++p) {
                    const int u = batch[static_cast<size_t>(2 * p)];
                    const int v = batch[static_cast<size_t>(2 * p + 1)];
                    const int nn = baseInternal + p;
                    nodeWeight[static_cast<size_t>(nn)] =
                        nodeWeight[static_cast<size_t>(u)] + nodeWeight[static_cast<size_t>(v)];
                    parent[static_cast<size_t>(u)] = nn;
                    parent[static_cast<size_t>(v)] = nn;
                }

                #pragma omp single
                {
                    lHead += usedL;
                    iHead += usedI;
                    iTail += roundPairs;
                } // implicit barrier
            }
            ++p1Iter;
        }

        #pragma omp single
        {
            parent[static_cast<size_t>(rootNode)] = rootNode;
        }

        // Phase 2: CREW PRAM Pointer Jumping to compute internal-node depths
        #pragma omp for schedule(static)
        for (int idx = 0; idx < numInternal; ++idx) {
            jumpParent[static_cast<size_t>(idx)] = parent[static_cast<size_t>(m + idx)] - m;
            jumpDist[static_cast<size_t>(idx)] = (idx == rootIdx) ? 0 : 1;
        }

        int p2Iter = 0;
        while (true) {
            const int slot = p2Iter & 1;
            #pragma omp single
            {
                changedFlag = 0;
            }

            int localChanged = 0;
            #pragma omp for nowait schedule(static)
            for (int idx = 0; idx < numInternal; ++idx) {
                const int p = jumpParent[static_cast<size_t>(idx)];
                if (p != rootIdx) {
                    nextDist[static_cast<size_t>(idx)] =
                        jumpDist[static_cast<size_t>(idx)] + jumpDist[static_cast<size_t>(p)];
                    const int np = jumpParent[static_cast<size_t>(p)];
                    nextParent[static_cast<size_t>(idx)] = np;
                    if (np != rootIdx) {
                        localChanged = 1;
                    }
                } else {
                    nextDist[static_cast<size_t>(idx)] = jumpDist[static_cast<size_t>(idx)];
                    nextParent[static_cast<size_t>(idx)] = rootIdx;
                }
            }

            if (localChanged) {
                #pragma omp atomic write
                changedFlag = 1;
            }

            #pragma omp barrier

            #pragma omp single
            {
                jumpParent.swap(nextParent);
                jumpDist.swap(nextDist);
                keepGoingArr[slot] = (changedFlag != 0);
            }

            if (!keepGoingArr[slot]) {
                break;
            }
            ++p2Iter;
        }

        // Phase 3: Compute leaf codeword lengths in parallel (exclusive writes per active symbol)
        #pragma omp for schedule(static)
        for (int i = 0; i < m; ++i) {
            const int pIdx = parent[static_cast<size_t>(i)] - m;
            outLengths[static_cast<size_t>(active[static_cast<size_t>(i)].sym)] =
                static_cast<uint8_t>(jumpDist[static_cast<size_t>(pIdx)] + 1);
        }
    }
}

// ============================================================================
// Larmore & Hirschberg (1990) Exact Package-Merge Length-Limited Huffman
// Ensures all active symbol lengths satisfy 1 <= len <= maxLen with optimal WPL.
// ============================================================================

inline void limitLengthsPackageMerge(
    const uint64_t freq[256],
    uint8_t inoutLengths[256],
    int maxLen = 20) {
    if (maxLen < 1 || maxLen > 62) {
        throw std::invalid_argument("limitLengthsPackageMerge: maxLen must be in [1, 62]");
    }

    std::vector<detail::SymFreq> active;
    active.reserve(256);
    for (int s = 0; s < 256; ++s) {
        if (freq[s] > 0) {
            active.push_back({freq[s], s});
        }
    }

    std::memset(inoutLengths, 0, 256);
    const int m = static_cast<int>(active.size());
    if (m == 0) {
        return;
    }
    if (m == 1) {
        inoutLengths[active[0].sym] = 1;
        return;
    }
    if (static_cast<uint64_t>(m) > (1ULL << maxLen)) {
        throw std::invalid_argument("limitLengthsPackageMerge: alphabet exceeds 2^maxLen");
    }

    std::sort(active.begin(), active.end(), [](const detail::SymFreq& a, const detail::SymFreq& b) {
        if (a.freq != b.freq) return a.freq < b.freq;
        return a.sym < b.sym;
    });

    struct PMItem {
        uint64_t weight;
        int16_t activeIdx; // >= 0 for coin of active[activeIdx], -1 for package from prev level
    };

    // Level 0 = deepest (2^-maxLen) .. Level maxLen-1 = shallowest (2^-1)
    std::vector<std::vector<PMItem>> levels(static_cast<size_t>(maxLen));
    levels[0].resize(static_cast<size_t>(m));
    for (int i = 0; i < m; ++i) {
        levels[0][static_cast<size_t>(i)] = {active[static_cast<size_t>(i)].freq, static_cast<int16_t>(i)};
    }

    std::vector<uint64_t> pkgs;
    pkgs.reserve(256);

    for (int d = 1; d < maxLen; ++d) {
        const auto& prev = levels[static_cast<size_t>(d - 1)];
        const size_t numPkgs = prev.size() / 2;
        pkgs.resize(numPkgs);
        for (size_t j = 0; j < numPkgs; ++j) {
            pkgs[j] = prev[2 * j].weight + prev[2 * j + 1].weight;
        }

        auto& cur = levels[static_cast<size_t>(d)];
        cur.reserve(static_cast<size_t>(m) + numPkgs);

        int ci = 0;
        size_t pi = 0;
        while (ci < m && pi < numPkgs) {
            if (active[static_cast<size_t>(ci)].freq <= pkgs[pi]) {
                cur.push_back({active[static_cast<size_t>(ci)].freq, static_cast<int16_t>(ci)});
                ++ci;
            } else {
                cur.push_back({pkgs[pi], -1});
                ++pi;
            }
        }
        while (ci < m) {
            cur.push_back({active[static_cast<size_t>(ci)].freq, static_cast<int16_t>(ci)});
            ++ci;
        }
        while (pi < numPkgs) {
            cur.push_back({pkgs[pi], -1});
            ++pi;
        }
    }

    // Traceback from level maxLen - 1 down to 0
    std::array<uint8_t, 256> activeLens{};
    size_t take = static_cast<size_t>(2 * m - 2);
    for (int d = maxLen - 1; d >= 0 && take > 0; --d) {
        const auto& cur = levels[static_cast<size_t>(d)];
        if (take > cur.size()) {
            throw std::runtime_error("limitLengthsPackageMerge: invalid level size during traceback");
        }
        size_t pkgCount = 0;
        for (size_t i = 0; i < take; ++i) {
            if (cur[i].activeIdx >= 0) {
                ++activeLens[static_cast<size_t>(cur[i].activeIdx)];
            } else {
                ++pkgCount;
            }
        }
        take = 2 * pkgCount;
    }

    for (int i = 0; i < m; ++i) {
        inoutLengths[active[static_cast<size_t>(i)].sym] = activeLens[static_cast<size_t>(i)];
    }
}

} // namespace phuff
