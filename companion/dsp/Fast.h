#pragma once

#include <array>
#include <bit>
#include <cmath>
#include <cstdint>

// Small helpers XIAO CUT's DSP runs per sample or per band (the companion, stage E: docs/COMPANION.md). No JUCE.
namespace xiao::companion::fast
{
// Input made safe: not finite -> 0, held within +-1000, and anything under 1e-15 (-300 dB) flushed to 0 so nothing
// denormal reaches the FFTs or the filters
inline float sane (float x) noexcept
{
    const float a = std::abs (x);
    if (a <= 1000.0f)
        return a < 1.0e-15f ? 0.0f : x;
    if (a <= 3.4e38f)   // finite and large
        return x > 0.0f ? 1000.0f : -1000.0f;
    return 0.0f;        // inf and NaN (a NaN fails both tests)
}

namespace detail
{
    // log2 (1 + i / 1024), i = 0 .. 1024
    inline const std::array<float, 1026> log2Table = []
    {
        std::array<float, 1026> t {};
        for (int i = 0; i < 1026; ++i)
            t[(size_t) i] = (float) std::log2 (1.0 + i / 1024.0);
        return t;
    }();
}

// A power (mean square) in dB, 10 log10 (p), to within 1e-6 dB; -300 for 1e-30 or less (and for NaN)
inline float powerDb (float p) noexcept
{
    if (! (p > 1.0e-30f))
        return -300.0f;
    if (p > 3.4e38f)
        p = 3.4e38f;
    const auto bits = std::bit_cast<std::uint32_t> (p);
    const int exponent = (int) (bits >> 23) - 127;
    const float x = (float) (bits & 0x7FFFFFu) * (1024.0f / 8388608.0f);
    const int i = (int) x;
    const float t = x - (float) i;
    const float l = detail::log2Table[(size_t) i] + t * (detail::log2Table[(size_t) i + 1] - detail::log2Table[(size_t) i]);
    return 3.0102999566398f * ((float) exponent + l);
}
}
