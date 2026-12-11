#pragma once

// Timing for XIAO's CPU tests and xiao-bench --check (docs/CPU.md, "Robust"). A timing test should measure the code's
// cost, not what else the machine is doing. ctest runs them alone (RUN_SERIAL); here, three more things against the work
// of other programs (another session's build or tests, say), which a test cannot stop:
//  - Raised: the measuring thread above normal work while it measures, so a build's compilers wait for it instead of
//    taking its core away halfway through a pass.
//  - confirmed(): a number over its limit is measured again, up to three times in all, and counts as the lowest measured.
//    A real regression is over every time; a burst of other work, a few seconds long, is not. The limits stay as set.
//  - paced: a number still over its limit is measured again between two readings of the machine's pace (slowness()),
//    and taken at this computer's quiet pace. A busy machine runs everything slower (its cores' clocks fall, another
//    program shares each core's other thread): a fixed piece of work shows by how much. Under the limit nothing changes.
// No JUCE, and no <windows.h> (its macros would reach every test): the three calls are declared here.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

#if defined(_WIN32)
extern "C" __declspec (dllimport) void* __stdcall GetCurrentThread();
extern "C" __declspec (dllimport) int __stdcall GetThreadPriority (void*);
extern "C" __declspec (dllimport) int __stdcall SetThreadPriority (void*, int);
#endif

namespace xiao::timing
{
// The measuring thread above normal work while this lives (Windows' THREAD_PRIORITY_HIGHEST; nothing elsewhere)
class Raised
{
public:
    Raised() noexcept
    {
#if defined(_WIN32)
        before = GetThreadPriority (GetCurrentThread());
        SetThreadPriority (GetCurrentThread(), 2);
#endif
    }
    ~Raised()
    {
#if defined(_WIN32)
        SetThreadPriority (GetCurrentThread(), before);
#endif
    }
    Raised (const Raised&) = delete;
    Raised& operator= (const Raised&) = delete;

private:
    [[maybe_unused]] int before = 0;
};

// The pace's fixed piece of work on this computer with nothing else running (AMD Ryzen 5 7640HS, Release, 7 November
// 2026: 733 to 737 us, the fastest of 15, ten times over; 1.07 to 1.21 ms under another ctest -j 12)
inline constexpr double quietPaceSeconds = 737.0e-6;
// The most a slow machine is forgiven: a pace slower than twice quiet counts as twice
inline constexpr double mostSlowness = 2.0;

// How much slower than quiet this computer runs now: a fixed piece of work like a chain's (a stereo-like cascade of
// filters, a delay line read at a moving tap, an exp and a log now and then), the fastest of `runs`, against
// quietPaceSeconds. 1 when it runs as fast or faster, mostSlowness at the most.
inline double slowness (int runs = 15)
{
    std::vector<float> line ((size_t) 1 << 16, 0.0f);
    double fastest = 1.0e9;
    float sink = 0.0f;
    for (int run = 0; run < runs; ++run)
    {
        float state[8][2] = {};
        std::uint32_t seed = 12345u;
        float sum = 0.0f, gain = 1.0f;
        int pos = 0;
        const auto start = std::chrono::steady_clock::now();
        for (int i = 0; i < 65536; ++i)
        {
            seed = seed * 1664525u + 1013904223u;
            float x = (float) (int) (seed >> 9) * (1.0f / 4194304.0f) - 1.0f;
            for (auto& s : state)
            {
                const float y = x - 0.6f * s[0] - 0.2f * s[1];
                s[1] = s[0];
                s[0] = y;
                x = 0.5f * y + 0.25f * s[1];
            }
            pos = (pos + 1) & 0xffff;
            line[(size_t) pos] = x;
            const float d = 4000.0f + 3000.0f * (float) ((i >> 6) & 63) / 64.0f;
            const int at = (int) d;
            const float f = d - (float) at;
            const float a0 = line[(size_t) ((pos - at) & 0xffff)], a1 = line[(size_t) ((pos - at - 1) & 0xffff)];
            x += a0 + f * (a1 - a0);
            if ((i & 63) == 0)
                gain = std::exp (-0.001f * std::log (1.0f + std::abs (x)));
            sum += gain * x;
        }
        fastest = std::min (fastest, std::chrono::duration<double> (std::chrono::steady_clock::now() - start).count());
        sink += sum;
    }
    if (! std::isfinite (sink))
        return 1.0;
    return std::clamp (fastest / quietPaceSeconds, 1.0, mostSlowness);
}

// A measurement against its limit: while it is over, measured again, up to `tries` in all; still over, measured again up
// to `tries` more times between two readings of the pace and divided by the lesser of the two slownesses (a moment of
// quiet in either counts against it). The lowest. Under its limit it is what was measured.
template <typename Measure>
double confirmed (Measure&& measure, double limit, int tries = 3)
{
    double lowest = measure();
    for (int k = 1; k < tries && lowest > limit; ++k)
        lowest = std::min (lowest, measure());
    if (lowest <= limit)
        return lowest;
    double paced = lowest, slow = 1.0;
    for (int k = 0; k < tries && paced > limit; ++k)
    {
        const double before = slowness();
        const double measured = measure();
        const double s = std::min (before, slowness());
        if (measured / s < paced)
        {
            paced = measured / s;
            slow = s;
        }
    }
    std::printf ("    (over its limit %g: %g measured, %g at this computer's quiet pace, the machine %.2f times slower)\n", limit,
                 lowest, paced, slow);
    return paced;
}
}
