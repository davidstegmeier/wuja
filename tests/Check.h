#pragma once

// The test programs' shared parts: check() prints PASS or FAIL with what it saw (skip() SKIP, for a check that could not
// be made), and the signals whose answers are known

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <random>
#include <string>
#include <utility>
#include <vector>

namespace test
{
    inline int failures = 0, passes = 0, skips = 0;
    inline std::string only;   // a group's name from the command line runs that group alone

    inline bool wanted (const char* group) { return only.empty() || only == group; }
    inline constexpr double pi = 3.14159265358979323846;

    inline void check (bool ok, const std::string& what, const std::string& seen = {})
    {
        std::printf ("%s  %s%s%s\n", ok ? "PASS" : "FAIL", what.c_str(), seen.empty() ? "" : "  | ", seen.c_str());
        (ok ? passes : failures)++;
    }

    // A claim this run cannot check (say why: its input was missing, or there is nothing to compare): SKIP, counted
    // apart, neither a pass nor a failure
    inline void skip (const std::string& what, const std::string& why)
    {
        std::printf ("SKIP  %s  | %s\n", what.c_str(), why.c_str());
        skips++;
    }

    inline std::string fmt (const char* f, double a, double b = 0.0, double c = 0.0)
    {
        char buffer[256];
        std::snprintf (buffer, sizeof (buffer), f, a, b, c);
        return buffer;
    }

    inline double db (double linear) { return 20.0 * std::log10 (linear); }

    struct Stereo
    {
        double rate = 48000.0;
        std::vector<float> l, r;

        void add (const std::vector<float>& left, const std::vector<float>& right)
        {
            l.insert (l.end(), left.begin(), left.end());
            r.insert (r.end(), right.begin(), right.end());
        }
    };

    inline std::vector<float> sine (double hz, double dbfs, double seconds, double rate, double phase = 0.0)
    {
        std::vector<float> out ((size_t) std::llround (seconds * rate));
        const double a = std::pow (10.0, dbfs / 20.0);
        for (size_t n = 0; n < out.size(); ++n)
            out[n] = (float) (a * std::sin (2.0 * pi * hz * (double) n / rate + phase));
        return out;
    }

    // EBU's sequences: the same 1 kHz tone in both channels, a level for each stretch
    inline Stereo tones (double rate, const std::vector<std::pair<double, double>>& stretches)
    {
        Stereo s;
        s.rate = rate;
        for (const auto& [dbfs, seconds] : stretches)
        {
            const auto t = sine (1000.0, dbfs, seconds, rate);
            s.add (t, t);
        }
        return s;
    }

    // A hard-dance kick on every beat: a pitch dive from 200 Hz to `tail` Hz over 30 ms, a 250 ms decay; a hat between
    inline std::vector<float> kicks (double bpm, double tail, double seconds, double rate, unsigned seed = 7)
    {
        std::vector<float> out ((size_t) std::llround (seconds * rate), 0.0f);
        std::mt19937 random (seed);
        std::uniform_real_distribution<float> noise (-1.0f, 1.0f);
        const auto beat = (size_t) std::llround (60.0 / bpm * rate);
        for (size_t start = 0; start < out.size(); start += beat)
        {
            double phase = 0.0;
            for (size_t n = 0; n < (size_t) (0.4 * rate) && start + n < out.size(); ++n)
            {
                const double t = (double) n / rate;
                const double hz = tail + (200.0 - tail) * std::exp (-t / 0.010);
                phase += 2.0 * pi * hz / rate;
                out[start + n] += (float) (0.8 * std::exp (-t / 0.25) * std::sin (phase));
            }
            for (size_t n = 0; n < (size_t) (0.03 * rate); ++n)
                if (const size_t at = start + beat / 2 + n; at < out.size())
                    out[at] += 0.08f * noise (random) * (float) std::exp (-(double) n / (0.008 * rate));
        }
        return out;
    }

    inline std::vector<float> noise (double seconds, double rate, double level, unsigned seed)
    {
        std::mt19937 random (seed);
        std::normal_distribution<float> g (0.0f, (float) level);
        std::vector<float> out ((size_t) std::llround (seconds * rate));
        for (auto& x : out)
            x = g (random);
        return out;
    }

    // A setting thrown one way at 1 s and back at 1.5 s (`change (true)`, `change (false)`) while a 100 Hz tone plays in
    // the mid and the side, 2 s at 48 kHz in blocks of 256: the largest sample step in the 40 ms after each throw, over
    // the largest anywhere else (either setting held). Above 1, the setting arrived in a jump the music does not make
    template <typename Process, typename Change>
    double throwJump (Process&& process, Change&& change)
    {
        const double rate = 48000.0;
        const auto mid = sine (100.0, -10.0, 2.0, rate), side = sine (100.0, -10.0, 2.0, rate, 1.0);
        std::vector<float> l (mid.size()), r (mid.size());
        for (size_t i = 0; i < mid.size(); ++i)
        {
            l[i] = mid[i] + side[i];
            r[i] = mid[i] - side[i];
        }
        const size_t block = 256, at[2] { 188 * block, 282 * block }, window = (size_t) (0.040 * rate);
        for (size_t i = 0; i < l.size(); i += block)
        {
            if (i == at[0] || i == at[1])
                change (i == at[0]);
            process (l.data() + i, r.data() + i, (int) std::min (block, l.size() - i));
        }
        double near = 0.0, own = 0.0;
        for (size_t i = (size_t) (0.3 * rate); i < l.size(); ++i)
        {
            const double step = std::max (std::abs (l[i] - l[i - 1]), std::abs (r[i] - r[i - 1]));
            if ((i >= at[0] && i < at[0] + window) || (i >= at[1] && i < at[1] + window))
                near = std::max (near, step);
            else
                own = std::max (own, step);
        }
        return near / (own + 1.0e-30);
    }
}
