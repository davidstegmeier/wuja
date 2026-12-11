#pragma once

#include <algorithm>
#include <cmath>

// Small helpers the dynamics modules share: one-pole coefficients, dB conversions, the soft-knee gain computer and a
// glide for gains that move sample by sample. Header only, no JUCE, no allocation.
namespace xiao::dyn
{
    inline constexpr float silenceDb = -120.0f;

    // The one-pole coefficient for a time constant (the step toward the target per sample); 1 below a sample
    inline float coefficient (float ms, double sampleRate) noexcept
    {
        const double samples = (double) ms * 0.001 * sampleRate;
        return samples <= 1.0 ? 1.0f : (float) (1.0 - std::exp (-1.0 / samples));
    }

    inline float toDb (float gain) noexcept { return gain > 1.0e-6f ? 20.0f * std::log10 (gain) : silenceDb; }
    inline float toGain (float db) noexcept { return std::pow (10.0f, db * 0.05f); }

    // The static curve of a downward compressor, as gain change in dB (0 or below): threshold, ratio and a soft knee of
    // kneeDb centred on the threshold (Giannoulis, Massberg and Reiss, 2012)
    inline float gainComputer (float levelDb, float thresholdDb, float ratio, float kneeDb) noexcept
    {
        const float over = levelDb - thresholdDb;
        const float slope = 1.0f / std::max (1.0f, ratio) - 1.0f;   // 0 at ratio 1, towards -1 at a high ratio
        if (kneeDb > 0.0f && 2.0f * std::abs (over) <= kneeDb)
        {
            const float x = over + 0.5f * kneeDb;
            return slope * x * x / (2.0f * kneeDb);
        }
        return over > 0.0f ? slope * over : 0.0f;
    }

    // A value that glides toward its target sample by sample (a one-pole), exactly the target once within 1e-6; after
    // prepare() or restart() the next set() goes straight there, so a fresh start is heard as it is set
    struct Glide
    {
        float now = 0.0f, target = 0.0f, step = 1.0f;
        bool jump = true;

        void prepare (double sampleRate, float ms = 10.0f) noexcept { step = coefficient (ms, sampleRate); jump = true; }
        void restart() noexcept { jump = true; }
        void set (float value) noexcept
        {
            target = value;
            if (jump)
                now = value;
            jump = false;
        }
        float next() noexcept
        {
            if (now != target)
            {
                now += (target - now) * step;
                if (std::abs (target - now) <= 1.0e-6f * std::max (1.0f, std::abs (target)))
                    now = target;
            }
            return now;
        }
    };

    // A module switched on or off fades over this, a straight line
    inline constexpr float fadeMs = 20.0f;

    struct Fade
    {
        float now = 0.0f, step = 1.0f;
        bool on = false, jump = true;

        void prepare (double sampleRate) noexcept
        {
            step = 1.0f / std::max (1.0f, fadeMs * 0.001f * (float) sampleRate);
            now = 0.0f;
            on = false;
            jump = true;
        }
        void restart() noexcept { jump = true; }
        // Once a block. True when it switches on from stopped (the module then starts empty)
        bool set (bool shouldBeOn) noexcept
        {
            const bool starting = shouldBeOn && stopped();
            on = shouldBeOn;
            if (jump)
                now = on ? 1.0f : 0.0f;
            jump = false;
            return starting;
        }
        bool stopped() const noexcept { return ! on && now <= 0.0f; }
        bool full() const noexcept { return on && now >= 1.0f; }
        float next() noexcept
        {
            now = on ? std::min (1.0f, now + step) : std::max (0.0f, now - step);
            return now;
        }
    };
}
