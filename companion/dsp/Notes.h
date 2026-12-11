#pragma once

#include "companion/dsp/BandAnalyser.h"

#include <algorithm>
#include <array>
#include <cmath>

// XIAO CUT's NOTES (the companion, stage E · E6: docs/COMPANION.md, "NOTES"): narrow cuts in the track on the vocal's
// pitch and its first overtones, from the vocal frame's pitchHz (XIAO fills it while TUNE is on and hears a note: the
// note TUNE sings it to). ADVANCED, off by default.
//
// Each hop, for f0 and its first three overtones (h f0, h = 1 .. 4, from lowestHz up to highestShare of the rate): a
// narrow cut as deep again as the curve cuts there (the curve read between its bands' centres on the ERB scale), never
// past RANGE in all. So NOTES cuts only where the curve does: where the vocal sings, voiced, the track covers it, within
// FOCUS and under ROOM; it only deepens the cut right on the vocal's notes. A pitch of 0 (TUNE off, or not hearing a note):
// no notes at all. Each cut is half its depth widthCents either side of its note.
//  - LINEAR: on each STFT frame's bins, a Gaussian on the frequency axis (no narrower than the bins allow: sigma at least
//    minSigmaBins of a bin), taken off with the curve's gains.
//  - ZERO LATENCY: one bell a note (BellCarve's note slots) at q(), its depth and centre gliding over glideMs.
// No allocation, no JUCE.
namespace xiao::companion
{
struct Notes
{
    static constexpr int count = 4;                  // f0 and its first three overtones
    static constexpr float widthCents = 60.0f;       // each cut half its depth this far either side of its note
    static constexpr float lowestHz = 40.0f, highestShare = 0.45f;   // the notes cut: from 40 Hz to 45 % of the rate
    static constexpr float minSigmaBins = 0.75f;     // LINEAR: a cut's Gaussian at least this wide (sigma, bins)
    static constexpr float glideMs = 5.0f;           // ZERO LATENCY: depth and centre glide
    static constexpr float idleDb = 0.01f;

    std::array<float, count> hz {}, db {};           // each note's frequency and its cut (dB, 0 or above; 0: none)

    bool any() const noexcept
    {
        for (const float d : db)
            if (d > idleDb)
                return true;
        return false;
    }

    // A Gaussian on the frequency axis with half its height at widthCents from f: its sigma in Hz (sigmaFloorHz at least)
    static float sigmaHz (float f, float sigmaFloorHz) noexcept
    {
        constexpr float halfToSigma = 0.84932180f;   // 1 / sqrt (2 ln 2)
        const float halfHz = f * (std::exp2 (widthCents / 1200.0f) - 1.0f);
        return std::max (halfHz * halfToSigma, sigmaFloorHz);
    }

    // The bell's Q for a cut half its depth widthCents either side (|f/f0 - f0/f| = 1/Q there, whatever the depth)
    static float q() noexcept { return 1.0f / (2.0f * std::sinh (0.69314718f * widthCents / 1200.0f)); }

    // The cuts at hz, dB (0 or above): the Gaussians summed, with sigma at least sigmaFloorHz
    float cutDb (double f, float sigmaFloorHz) const noexcept
    {
        float sum = 0.0f;
        for (int h = 0; h < count; ++h)
        {
            if (db[(size_t) h] <= idleDb)
                continue;
            const float s = sigmaHz (hz[(size_t) h], sigmaFloorHz), x = ((float) f - hz[(size_t) h]) / s;
            if (std::abs (x) < 4.0f)
                sum += db[(size_t) h] * std::exp (-0.5f * x * x);
        }
        return sum;
    }

    // NOTES' cuts for a pitch (0: none) against the curve's cuts per band (dB), never past rangeDb in all
    void set (float pitchHz, const std::array<float, BandAnalyser::numBands>& curveDb, float rangeDb, double sampleRate) noexcept
    {
        hz.fill (0.0f);
        db.fill (0.0f);
        if (! (pitchHz > 0.0f) || ! std::isfinite (pitchHz))
            return;
        const double e0 = BandAnalyser::erbNumber (BandAnalyser::lowestCentreHz);
        const double step = (BandAnalyser::erbNumber (BandAnalyser::highestCentreHz) - e0) / (BandAnalyser::numBands - 1);
        for (int h = 0; h < count; ++h)
        {
            const double f = (double) pitchHz * (h + 1);
            if (f < lowestHz || f > highestShare * sampleRate)
                continue;
            const double pos = std::clamp ((BandAnalyser::erbNumber (f) - e0) / step, 0.0, (double) BandAnalyser::numBands - 1.0);
            const int b = std::min ((int) pos, BandAnalyser::numBands - 2);
            const float t = (float) (pos - b);
            const float c = curveDb[(size_t) b] + t * (curveDb[(size_t) b + 1] - curveDb[(size_t) b]);
            hz[(size_t) h] = (float) f;
            db[(size_t) h] = std::max (0.0f, std::min (c, rangeDb - c));
        }
    }
};
}
