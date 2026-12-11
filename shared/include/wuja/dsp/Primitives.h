#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

// The building blocks of KAI's and TAIXU's engines, forked from WUJI's HALO (Wuji/src/dsp/Halo.h, halo::detail): one
// copy for both (shared/README.md), everything either engine uses. No JUCE in here: the engines build on their own for
// the renderers and the tests.
namespace wuja::dsp
{
    inline constexpr float pi = 3.14159265358979f;
    inline constexpr float halfPi = 0.5f * pi;

    // How a Delay's clear() empties it, chosen per engine at compile time (so neither pays for the other's way)
    enum class Clear
    {
        zeroing,   // writes zeros over all of it at once (O(size)); a read costs nothing more (TAIXU's)
        lazy       // writes nothing (O(1)): what was pushed before it reads as silence until it has been overwritten, as
                   // if the line had been filled with zeros; every read checks how far back it reaches (KAI's)
    };

    // A circular buffer read before this sample's push: at (d) is the sample pushed d samples ago (d >= 1).
    //
    // Besides clear(), it can be emptied without a pass over all of it at once (whole-buffer clears at a drop, a locate
    // or an effect switched on took up to a block at 192 kHz): clearRecent() zeroes what a read can reach now and leaves
    // the older samples stale, markStale() leaves all of it stale (a delay nobody reads until it starts again), and
    // wipe() zeroes stale samples a part at a time, the newest first, while pushes overwrite them from the oldest end. As
    // long as wipe() is asked once a block to reach as far as the block's reads can, a read never finds old sound.
    // Either way, and with either clear(), the line reads exactly as one filled with zeros at that moment.
    template <Clear clearing>
    struct Delay
    {
        std::vector<float> data;
        int mask = 0, pos = 0;
        int staleCount = 0, staleAt = 0;            // the stale samples left, the newest of them at index staleAt
        std::uint32_t pushes = 0, pushesSeen = 0;   // pushes ever (wrapping), and as of the last stale bookkeeping
        int fresh = 0;                              // Clear::lazy: pushed since the last clear() (at most the size); older reads silent

        void allocate (int maxDelay)
        {
            int size = 1;
            while (size < maxDelay + 8)
                size <<= 1;
            data.assign ((size_t) size, 0.0f);
            mask = size - 1;
            pos = 0;
            staleCount = 0;
            fresh = size;
        }

        // Everything it holds reads as silence from now on; nothing is left to wipe
        void clear() noexcept
        {
            if constexpr (clearing == Clear::lazy)
                fresh = 0;
            else
                std::fill (data.begin(), data.end(), 0.0f);
            staleCount = 0;
        }
        void push (float x) noexcept
        {
            pos = (pos + 1) & mask;
            data[(size_t) pos] = x;
            ++pushes;
            if constexpr (clearing == Clear::lazy)
            {
                if (fresh <= mask)
                    ++fresh;
            }
        }

        // Everything it holds is old: the newest n samples, less the newest keep (sound that came after, kept), are zeroed
        // now; the rest is stale
        void clearRecent (int n, int keep = 0) noexcept
        {
            const int size = mask + 1;
            n = std::clamp (n, 0, size);
            keep = std::clamp (keep, 0, n);
            zero ((pos - keep) & mask, n - keep);
            pushesSeen = pushes;
            staleCount = size - n;
            staleAt = (pos - n) & mask;
        }
        // Everything it holds is old and nothing reads it: all of it stale
        void markStale() noexcept
        {
            pushesSeen = pushes;
            staleCount = mask + 1;
            staleAt = pos;
        }
        // Zeroes stale samples, the newest first: at least as many as a read reach samples back needs, and most at most
        // beyond that. The pushes since the last call took the oldest stale ones.
        void wipe (int reach, int most) noexcept
        {
            const auto pushed = (std::int64_t) (std::uint32_t) (pushes - pushesSeen);
            pushesSeen = pushes;
            staleCount = (int) std::max<std::int64_t> (0, (std::int64_t) staleCount - pushed);
            const int clean = mask + 1 - staleCount;
            const int n = std::min (staleCount, std::max (reach - clean, most));
            zero (staleAt, n);
            staleAt = (staleAt - n) & mask;
            staleCount -= n;
        }
        bool stale() const noexcept { return staleCount > 0; }

        float at (int d) const noexcept
        {
            if constexpr (clearing == Clear::lazy)
                return d <= fresh ? data[(size_t) ((pos - d + 1) & mask)] : 0.0f;
            else
                return data[(size_t) ((pos - d + 1) & mask)];
        }

        float linear (float d) const noexcept
        {
            const int i = (int) d;
            const float f = d - (float) i;
            const float a = at (i);
            return a + f * (at (i + 1) - a);
        }

        float cubic (float d) const noexcept   // d >= 2
        {
            const int i = (int) d;
            const float f = d - (float) i;
            const float x0 = at (i - 1), x1 = at (i), x2 = at (i + 1), x3 = at (i + 2);
            const float c1 = 0.5f * (x2 - x0);
            const float c2 = x0 - 2.5f * x1 + 2.0f * x2 - 0.5f * x3;
            const float c3 = 0.5f * (x3 - x0) + 1.5f * (x1 - x2);
            return ((c3 * f + c2) * f + c1) * f + x1;
        }

    private:
        void zero (int newest, int n) noexcept   // n samples from index newest down, wrapping
        {
            if (n <= 0)
                return;
            const int first = std::min (n, newest + 1);
            std::fill_n (data.begin() + (newest + 1 - first), first, 0.0f);
            if (n > first)
                std::fill_n (data.end() - (n - first), n - first, 0.0f);
        }
    };

    // Schroeder allpass: w = x + g w[n - D], y = w[n - D] - g w
    template <Clear clearing>
    struct Allpass
    {
        Delay<clearing> line;

        float fixed (float x, float g, int d) noexcept
        {
            const float v = line.at (d);
            const float w = x + g * v;
            line.push (w);
            return v - g * w;
        }

        float moving (float x, float g, float d) noexcept
        {
            const float v = line.cubic (d);
            const float w = x + g * v;
            line.push (w);
            return v - g * w;
        }
    };

    // Topology-preserving one-pole low-pass (zero at Nyquist, so x - lowpass is an exact high-pass)
    struct OnePole
    {
        float s = 0.0f;

        static float coefficient (float freq, double sampleRate) noexcept
        {
            const float f = std::clamp (freq, 1.0f, 0.45f * (float) sampleRate);
            const float g = std::tan (pi * f / (float) sampleRate);
            return g / (1.0f + g);
        }

        float lowpass (float x, float g) noexcept { const float v = (x - s) * g; const float y = v + s; s = y + v; return y; }
    };

    // The decay of one pass through a line, per band: a low shelf at BASS FREQ and a high shelf at DAMP FREQ around the
    // middle's gain. First order, so while at most one shelf rises above the middle (lowRatio or highRatio above 1) the
    // response stays between the band gains. With both above 1 the two shelves' tails multiply between their frequencies:
    // the response there rises above both band gains once the smaller ratio exceeds DAMP FREQ / BASS FREQ (a band rings
    // longer than any band's decay; the loop stays stable, every gain below 1). TAIXU's engine holds the smaller ratio to
    // that spread (Engine::bandGains()).
    struct BandGains { float mid = 1.0f, lowRatio = 1.0f, highRatio = 1.0f; };

    struct BandDecay
    {
        OnePole low, high;

        float process (float x, const BandGains& b, float lowG, float highG) noexcept
        {
            float y = x + (b.lowRatio - 1.0f) * low.lowpass (x, lowG);
            const float lp = high.lowpass (y, highG);
            return (lp + b.highRatio * (y - lp)) * b.mid;
        }
    };

    // Two-pole state-variable filter (Simper): its coefficients, and a state with the low and high outputs (TAIXU's wet
    // cuts). SvfBand below is a state with all three outputs.
    struct Svf
    {
        float ic1 = 0.0f, ic2 = 0.0f;

        struct Coefficients
        {
            float a1 = 0.0f, a2 = 0.0f, a3 = 0.0f, k = 1.414f;

            void set (float freq, double sampleRate, float damping) noexcept { setG (gOf (freq, sampleRate), damping); }

            // The same from the prewarped frequency g, so a cutoff can move sample by sample without a tan() each
            static float gOf (float freq, double sampleRate) noexcept
            {
                return std::tan (pi * std::clamp (freq, 10.0f, 0.45f * (float) sampleRate) / (float) sampleRate);
            }
            void setG (float g, float damping) noexcept
            {
                k = damping;
                a1 = 1.0f / (1.0f + g * (g + k));
                a2 = g * a1;
                a3 = g * a2;
            }
        };

        void tick (const Coefficients& c, float x, float& low, float& high) noexcept
        {
            const float v3 = x - ic2;
            const float v1 = c.a1 * ic1 + c.a2 * v3;
            const float v2 = ic2 + c.a2 * ic1 + c.a3 * v3;
            ic1 = 2.0f * v1 - ic1;
            ic2 = 2.0f * v2 - ic2;
            low = v2;
            high = x - c.k * v1 - v2;
        }
    };

    // The gain of one pass of lengthSamples for a tail falling 60 dB in seconds
    inline float decayGain (float lengthSamples, double sampleRate, float seconds) noexcept
    {
        return std::exp (-6.9077553f * lengthSamples / ((float) sampleRate * std::max (0.01f, seconds)));
    }

    // A fixed pseudo-random sequence (the taps must not change between instances or runs)
    struct Lcg
    {
        unsigned state;
        float next() noexcept { state = state * 1664525u + 1013904223u; return (float) (state >> 8) / 16777216.0f; }   // 0..1
    };

    // A setting that moves to a new value in a straight line over a fixed time, so a level, a width or a send changed
    // between blocks (MUTE, SOLO, automation) neither clicks nor zippers. Holds its value exactly once there.
    struct Ramp
    {
        float value = 0.0f, target = 0.0f, step = 0.0f;
        int left = 0;

        void snap (float v) noexcept { value = target = v; left = 0; }
        void to (float v, int samples) noexcept
        {
            if (v == target)
                return;
            target = v;
            left = std::max (1, samples);
            step = (target - value) / (float) left;
        }
        float next() noexcept
        {
            if (left > 0)
            {
                --left;
                value = left == 0 ? target : value + step;
            }
            return value;
        }
    };

    // The state-variable filter with all three outputs (WUJI's SvfState), for sweeps that move every slice
    struct SvfBand
    {
        float ic1 = 0.0f, ic2 = 0.0f;
        void reset() noexcept { ic1 = ic2 = 0.0f; }

        void tick (const Svf::Coefficients& c, float x, float& low, float& band, float& high) noexcept
        {
            const float v3 = x - ic2;
            const float v1 = c.a1 * ic1 + c.a2 * v3;
            const float v2 = ic2 + c.a2 * ic1 + c.a3 * v3;
            ic1 = 2.0f * v1 - ic1;
            ic2 = 2.0f * v2 - ic2;
            low = v2;
            band = v1;
            high = x - c.k * v1 - v2;
        }
    };

    // White, pink and brown noise (xorshift; Paul Kellet's economy pink filter and a leaky walk, as WUJI's
    // NoiseGenerator), the same level per hertz at every sample rate (setRate): white is scaled by sqrt (rate / 48 kHz),
    // pink's three poles stay on their frequencies (Kellet's coefficients are their values at 48 kHz) and brown's leak
    // and push come from its 15 Hz corner. Above 48 kHz white is also low-passed at 20 kHz (fourth-order Butterworth):
    // it holds what 48 kHz holds, so nothing after it (a band's top, a drive) sees ultrasonic noise. At 48 kHz, or
    // without setRate, the noise is WUJI's to the bit.
    struct Noise
    {
        unsigned state = 0x9e3779b9u;
        float b0 = 0.0f, b1 = 0.0f, b2 = 0.0f, walk = 0.0f;
        float level = 1.0f;
        std::array<float, 3> pole { 0.99765f, 0.96300f, 0.57000f }, push { 0.0990460f, 0.2965164f, 1.0526913f };
        float leak = 0.998f, step = 0.06f;
        bool bandLimit = false;
        SvfBand low1, low2;
        Svf::Coefficients lowC1, lowC2;

        void seed (unsigned s) noexcept
        {
            state = s != 0 ? s : 0x9e3779b9u;
            b0 = b1 = b2 = walk = 0.0f;
            low1.reset();
            low2.reset();
        }

        void setRate (double sampleRate) noexcept
        {
            const double ratio = 48000.0 / std::max (1.0, sampleRate);   // 1 at 48 kHz: every value below exact
            constexpr std::array<float, 3> pole48 { 0.99765f, 0.96300f, 0.57000f }, push48 { 0.0990460f, 0.2965164f, 1.0526913f };
            level = (float) std::sqrt (1.0 / ratio);
            for (size_t i = 0; i < pole.size(); ++i)
            {
                // The same corner in Hz, and the same gain below it
                const double p = std::pow ((double) pole48[i], ratio);
                pole[i] = (float) p;
                push[i] = (float) ((double) push48[i] * ((1.0 - p) / (1.0 - (double) pole48[i])));
            }
            leak = (float) std::pow ((double) 0.998f, ratio);
            step = (float) ((double) 0.06f * std::sqrt (ratio));
            bandLimit = sampleRate > 48000.0;
            lowC1.set (20000.0f, sampleRate, 1.8478f);   // the two stages of a fourth-order Butterworth
            lowC2.set (20000.0f, sampleRate, 0.7654f);
        }

        // -1..1 per sample, whatever the rate
        float uniform() noexcept
        {
            state ^= state << 13;
            state ^= state >> 17;
            state ^= state << 5;
            return (float) (state >> 8) * (2.0f / 16777216.0f) - 1.0f;
        }

        float white() noexcept
        {
            const float w = uniform() * level;
            if (! bandLimit)
                return w;
            float lo, band, high, out;
            low1.tick (lowC1, w, lo, band, high);
            low2.tick (lowC2, lo, out, band, high);
            return out;
        }

        float pink() noexcept
        {
            const float w = white();
            b0 = pole[0] * b0 + w * push[0];
            b1 = pole[1] * b1 + w * push[1];
            b2 = pole[2] * b2 + w * push[2];
            return 0.25f * (b0 + b1 + b2 + w * 0.1848f);
        }

        // A leaky random walk (WUJI's brown)
        float brown() noexcept
        {
            walk = std::clamp (leak * walk + step * uniform(), -1.0f, 1.0f);
            return 2.5f * walk;
        }
    };

    // A band-limited sawtooth (polyBLEP), phase 0..1
    struct Saw
    {
        float phase = 0.0f;

        static float blep (float t, float dt) noexcept
        {
            if (t < dt) { t /= dt; return t + t - t * t - 1.0f; }
            if (t > 1.0f - dt) { t = (t - 1.0f) / dt; return t * t + t + t + 1.0f; }
            return 0.0f;
        }

        float next (float increment) noexcept
        {
            const float dt = std::clamp (increment, 1.0e-6f, 0.5f);
            const float y = 2.0f * phase - 1.0f - blep (phase, dt);
            phase += dt;
            if (phase >= 1.0f)
                phase -= 1.0f;
            return y;
        }
    };

    // A band-limited square (polyBLEP at both edges), phase 0..1
    struct Square
    {
        float phase = 0.0f;

        float next (float increment) noexcept
        {
            const float dt = std::clamp (increment, 1.0e-6f, 0.5f);
            float y = phase < 0.5f ? 1.0f : -1.0f;
            y += Saw::blep (phase, dt);
            float half = phase + 0.5f;
            if (half >= 1.0f)
                half -= 1.0f;
            y -= Saw::blep (half, dt);
            phase += dt;
            if (phase >= 1.0f)
                phase -= 1.0f;
            return y;
        }
    };

    // A hash of two integers to 0..1, the same on every run: every "random" choice in KAI (humanize, VARIATION) is one
    inline float hash01 (unsigned a, unsigned b) noexcept
    {
        unsigned n = a * 374761393u + b * 668265263u + 0x5bd1e995u;
        n = (n ^ (n >> 13)) * 1274126177u;
        return (float) ((n ^ (n >> 16)) & 0xffffu) / 65535.0f;
    }

    // Transparent below 0.7, then rounding off towards 1 (the output's safety)
    inline float softClip (float x) noexcept
    {
        const float a = std::abs (x);
        if (a <= 0.7f)
            return x;
        return std::copysign (0.7f + 0.3f * std::tanh ((a - 0.7f) / 0.3f), x);
    }

    inline float dbToGain (float db) noexcept { return std::pow (10.0f, db / 20.0f); }
    inline float gainToDb (float g) noexcept { return g > 1.0e-6f ? 20.0f * std::log10 (g) : -120.0f; }
    inline float ratioOf (float semitones) noexcept { return std::exp2 (semitones / 12.0f); }
}
