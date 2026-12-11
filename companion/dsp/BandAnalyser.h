#pragma once

#include "companion/dsp/Fft.h"
#include "link/VocalFrame.h"

#include <array>
#include <cstdint>
#include <vector>

// XIAO CUT's ear (the companion, stage E: docs/COMPANION.md, "The band analyser"): one hop of mono audio in, its level,
// its 48 bands and how sure it is the hop is sung out, as a vocal map's frame (src/link/VocalFrame.h). One analyser for
// everything that is compared: XIAO's tap writes the vocal's frames with it, the companion reads its own track and its
// sidechain with it, so the vocal and the track are read on the same scale.
//
// The bands: 48, equally spaced on the ERB-number scale (Glasberg and Moore's equivalent rectangular bandwidth: about
// critical bands), their centres from 50 Hz to 18 kHz. About 25 Hz wide at the bottom, 1/7 octave from 1 kHz up. The
// layout is fixed in Hz, whatever the rate (the map's layoutVersion carries it).
//
// The windows: a band is read off the shortest of three Hann windows (about 21, 43 and 85 ms) in which it spans 2.5 bins
// or more: the 85 ms window below about 430 Hz, the 43 ms one up to about 1.1 kHz, the 21 ms one above. The short window
// is 1024 points at 44.1 and 48 kHz and read every hop. The middle one is read at half the rate (1024 points, every second
// hop) and the long one at an eighth (512 points, every fourth hop): the signal goes through a CIC filter's FIR form
// first (three boxcars as long as the rate's divisor; over 60 dB down where it would fold onto the bands read). So a band's
// reading lags the hop's end by half its window, and up to one or three hops more in the two long ones.
//
// The scale: a band's level is the mean square in it, dBFS, calibrated so a sine of amplitude A at the band's centre
// reads its own RMS level, 20 log10 (A) - 3 dB (to within a few hundredths of a dB). A noise reads its mean square in the
// band to within about a dB (closer in the wide bands).
//
// Voiced (0..255): the harmonicity of the 43 ms window (its normalised autocorrelation's highest peak between 1 and 14 ms,
// over 150 Hz to 4 kHz: about 1 for a sung vowel, under 0.3 for noise), less where the hop is quiet (under -50 dBFS) or
// where its top (4 to 16 kHz) outweighs its body (100 Hz to 3 kHz) as an s's does.
//
// No allocation, lock or wait once prepared; input that is not finite is taken as silence. No JUCE.
namespace xiao::companion
{
class BandAnalyser
{
public:
    static constexpr int numBands = vocalmap::numBands;
    static constexpr double lowestCentreHz = 50.0, highestCentreHz = 18000.0;
    static constexpr double minBins = 2.5;            // a band spans at least this many bins of its window
    static constexpr double shortSeconds = 0.0213;    // the short window, about (a power of two at each rate)
    // Voiced: harmonicity from voicedFrom (none) to voicedFull (sure); the level's gate; the s's gate (top over body, dB)
    static constexpr float voicedFrom = 0.4f, voicedFull = 0.7f;
    static constexpr float quietDb = -60.0f, loudEnoughDb = -50.0f;
    static constexpr float sibilantFromDb = -3.0f, sibilantFullDb = 6.0f;
    static constexpr double harmonicFromHz = 150.0, harmonicToHz = 4000.0;   // the autocorrelation's band
    static constexpr double shortestPeriod = 0.001, longestPeriod = 0.014;   // seconds: 1 kHz down to 71 Hz

    // The layout (fixed): band b's centre, and edge e (e = 0 .. numBands; band b lies between edges b and b + 1), Hz
    static double centreHz (int band) noexcept;
    static double edgeHz (int edge) noexcept;
    static double erbNumber (double hz) noexcept;     // Glasberg and Moore: 21.4 log10 (1 + 0.00437 f)
    static double fromErbNumber (double erb) noexcept;

    void prepare (double sampleRate);                 // allocates
    void reset() noexcept;

    // One hop (vocalmap::hopFor (rate) samples) of mono audio: fills out's levelDb, bandsDb and voiced (nothing else)
    void analyse (const float* mid, vocalmap::VocalFrame& out) noexcept;

    // Off, voiced is not worked out (it stays 0): for a track, whose voicing nobody reads. On by default
    void setVoicing (bool on) noexcept { voicing = on; }

    int hop() const noexcept { return hopSize; }
    // How far the short window's centre lies before the end of the hop it was given, samples (the bands from about
    // 1.1 kHz up; the others lag more, as above)
    int lagSamples() const noexcept { return sizes[0] / 2; }
    int windowSize (int band) const noexcept { return sizes[(size_t) windowOf[(size_t) band]]; }

    // The latest hop, unrounded: a band's mean square, its level (dBFS), the harmonicity (0..1)
    double bandPower (int band) const noexcept { return power[(size_t) band]; }
    float bandDb (int band) const noexcept { return levels[(size_t) band]; }
    float harmonicity() const noexcept { return harmonic; }
    float voicedNow() const noexcept { return voicedScore; }   // 0..1, as out.voiced / 255

private:
    struct Window
    {
        int size = 1024, every = 1, phase = 0;        // points (at its own rate), read every `every` hops from `phase`
        int factor = 1;                               // its rate: the host's / factor (a CIC filter's FIR form first)
        std::vector<float> taps;                      // that filter: three boxcars of `factor`, unity at DC
        std::vector<float> ring;                      // its samples (factor > 1), size long, twice over
        int written = 0;
        RealFft fft;
        std::vector<float> shape;                     // Hann, size long
        double scale = 1.0;                           // one-sided |X|^2 summed over a band's bins -> its mean square
    };
    struct Reach
    {
        int window = 0, from = 1, to = 2;             // bins [from, to) of that window ...
        std::array<float, 64> weight {};              // ... each this much in the band (its overlap with the band)
        double factor = 1.0;                          // the weighted sum of |X|^2 -> the band's mean square, calibrated
    };

    void decimate (Window& w, const float* x, int count) noexcept;   // x: the newest count host samples (history before)
    void transform (int index, const float* frameStart) noexcept;
    void readVoicing() noexcept;
    double readBand (const Reach& r) const noexcept;

    double sr = 48000.0;
    int hopSize = 256, ringSize = 2048, written = 0;
    long long hops = 0;
    bool voicing = true;
    std::array<int, 3> sizes { 1024, 2048, 4096 };    // in host samples
    std::array<Window, 3> windows;
    std::array<int, numBands> windowOf {};
    std::array<bool, numBands> sibilant {}, voiceBody {};   // the bands an s's top (4 to 16 kHz) and a voice's body
                                                             // (100 Hz to 3 kHz) are summed over
    std::array<Reach, numBands> reach {};
    std::vector<float> ring;                          // the last ringSize host samples, twice over (contiguous reads)
    std::vector<float> work;                          // the FFTs' scratch
    std::array<std::vector<float>, 3> spectrum;       // each window's |X|^2, bins 0 .. size / 2
    std::vector<float> specRe, specIm;

    // Voicing: the autocorrelation of the middle window's power over [harmonicFromHz, harmonicToHz), lags on a grid of
    // acStep samples
    RealFft acFft;
    int acSize = 512, acStep = 4, acBinFrom = 1, acBinTo = 2, lagFrom = 2, lagTo = 3;
    std::vector<float> acRe, acIm, acOut, windowCorrelation;
    float harmonic = 0.0f, voicedScore = 0.0f;

    std::array<double, numBands> power {};
    std::array<float, numBands> levels {};
};
}
