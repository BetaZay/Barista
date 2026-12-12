#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <time.h>

namespace barista::drh::x264::profile
{
enum Stage { Other, Intra16, Intra4, Transform, Pack, Header, Residual, Deblock, Count };

inline int64_t CpuNs()
{
    timespec time{};
    if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &time)) return -1;
    return int64_t(time.tv_sec) * 1000000000 + time.tv_nsec;
}

struct Frame
{
    std::array<int64_t, Count> ns{};
    int64_t begin{}, previous{}, end{}, clockCost{};
    unsigned seed{}, blocks{};
    Stage current{Other};
    bool enabled{}, sampling{}, valid{};

    void start(unsigned index)
    {
        *this = {};
        static thread_local const int64_t cost = [] {
            std::array<int64_t, 33> costs{};
            for (auto& sample : costs) {
                const auto a = CpuNs();
                sample = CpuNs() - a;
            }
            std::sort(costs.begin(), costs.end());
            return costs[costs.size()/2];
        }();
        clockCost = cost;
        seed = index;
        begin = CpuNs();
        enabled = valid = begin >= 0;
    }

    void block(unsigned number)
    {
        if (!enabled) return;
        // One location per group of 20, stratified across the whole picture.
        uint32_t h = seed * 0x9e3779b9u + (number / 20) * 0x85ebca6bu;
        h ^= h >> 16; h *= 0x7feb352du; h ^= h >> 15;
        sampling = number % 20 == h % 20;
        if (sampling) {
            ++blocks;
            current = Other;
            previous = CpuNs();
            if (previous < 0) valid = false;
        }
    }

    void mark(Stage next)
    {
        if (!sampling) return;
        const auto now = CpuNs();
        if (now < previous || previous < 0) valid = false;
        ns[current] += now - previous - clockCost;
        current = next;
        previous = now;
    }

    void finish()
    {
        end = CpuNs();
        valid = valid && end >= begin && blocks == 81;
        enabled = sampling = false;
    }
};

inline thread_local Frame frame;
inline bool Enabled()
{
    static const bool enabled = [] {
        const char* option = std::getenv("DRCD_PROFILE_IDR_STAGES");
        return option && !std::strcmp(option, "1");
    }();
    return enabled;
}
}
