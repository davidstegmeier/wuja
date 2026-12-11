#pragma once

#include "companion/dsp/BandAnalyser.h"
#include "companion/dsp/Fft.h"
#include "companion/dsp/Notes.h"

#include <array>
#include <vector>

// XIAO CUT's LINEAR mode (the companion, stage E: docs/COMPANION.md, "The two modes"): an STFT of about 43 ms (2048
// points at 44.1 and 48 kHz, 4096 at 88.2 and 96), every quarter of it, Hann in and Hann out (weighted overlap-add). The
// band curve becomes per-bin gains, read between the bands' centres on the ERB scale, so they are as smooth as the curve.
//
// It works out only what is taken out: each frame's spectrum times (1 - gain), back, overlapped and added. The output is
// the input delayed by latency() less that. With nothing cut a frame is skipped and adds nothing, so the output is the
// input delayed to the bit; a cut fades in and out over the frames' overlap.
//
// MID ONLY: the mid is carved and the side passes (both sides lose the same); otherwise both sides are carved with the
// same gains (a complex FFT carries them at once). Linear phase. latency() is the STFT's length: the output is the input
// latency() samples before, exactly. No allocation, lock or wait once prepared. No JUCE.
namespace xiao::companion
{
class LinearCarve
{
public:
    static constexpr double windowSeconds = 0.0427;   // 2048 at 44.1 and 48 kHz

    void prepare (double sampleRate);
    void reset() noexcept;
    int latency() const noexcept { return n; }
    int size() const noexcept { return n; }
    int hop() const noexcept { return n / 4; }
    static int sizeFor (double sampleRate) noexcept;

    // One input sample in; true when it ends a frame (then frame() may be called before pull())
    bool push (float l, float r) noexcept;
    // The frame that just ended, carved by the band gains (linear, 1 = nothing): the mid only, or both sides. With NOTES'
    // cuts (Notes.h), each also taken off its bins, a Gaussian no narrower than Notes::minSigmaBins of a bin
    void frame (const std::array<float, BandAnalyser::numBands>& bandGain, bool midOnly, const Notes* notes = nullptr) noexcept;
    // The input latency() samples ago and what was taken out of it
    void pull (float& delayedL, float& delayedR, float& takenL, float& takenR) noexcept;

    // The per-bin gain a band curve makes (for the tests), bin 0 .. size() / 2
    float binGain (const std::array<float, BandAnalyser::numBands>& bandGain, int bin) const noexcept;

private:
    double sr = 48000.0;
    int n = 2048, mask = 4095;
    long long count = 0;                                  // samples pushed since reset
    std::vector<float> inL, inR, accL, accR;             // 2n each, by input time
    std::vector<float> window;                            // Hann, n
    RealFft real;
    ComplexFft complex;
    std::vector<float> bufRe, bufIm, specRe, specIm, work;
    std::vector<int> binBand;                             // each bin's band below it on the ERB axis ...
    std::vector<float> binFrac;                           // ... and how far towards the next
    std::vector<float> keep;                              // this frame's 1 - gain, per bin
    float outScale = 1.0f;                                // 1 / (n x the windows' overlap, 1.5)
};
}
