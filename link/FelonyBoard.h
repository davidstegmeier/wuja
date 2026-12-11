#pragma once

#include "LinkBoard.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

// What FELONY shows on the family's link board, and how VERDICT reads it (docs/FELONY_LINK.md, section 2). This file and
// FelonyBoard.cpp are the same in VERDICT (Documents\Tonal Balance\src\link) and FELONY (Documents\Master\src\plugin):
// change them in both. FELONY writes (describe), VERDICT reads (parse, read); nothing is written back.
//
// No JUCE, no allocation-free promise: message threads only, never the audio thread.
namespace wujiaudio::felonyboard
{
    // VERDICT's FINE grid, which `input` is on: one band every 1/12 octave from 20 Hz, each 1/6 octave wide
    inline constexpr int bands = 120;
    double centre (int band) noexcept;   // 20 Hz * 2^(band / 12)
    double low (int band) noexcept;      // centre / 2^(1/12)
    double high (int band) noexcept;     // centre * 2^(1/12)

    struct Info
    {
        int slot = 0;                // where on the board (read only)
        std::uint64_t owner = 0;     // tells two FELONYs apart (read only)
        std::string name = "FELONY", host;
        std::string genre;           // "DUBSTEP"
        std::string shape = "genre"; // "genre" or "verdict:<file name>"
        std::string shapeName;       // what FELONY calls the shape on screen
        std::string loudTarget;      // "CLUB" or "STREAM"
        double loudLufs = 0.0;
        bool hasInput = false;       // what comes into FELONY, on VERDICT's grid
        int inputBands = bands;      // bands [0, inputBands) below Nyquist
        std::array<float, bands> input {};   // dB against the sum of the valid bands' powers
        double inputSeconds = 0.0;   // how much audio the input's average holds

        // The VERDICT target file the shape names ("My refs.json"), empty for the genre's own shape
        std::string verdictFile() const;
    };

    linkboard::Fields describe (const Info&);                  // FELONY's text: kind=FELONY, board=1, ...
    std::optional<Info> parse (const linkboard::Fields&);      // nothing unless kind=FELONY and board=1
    std::vector<Info> read();                                  // every FELONY on the board, in slot order

    // The input curve from an FFT's bin powers (bin k at k * binHz, k from 0 to `bins` - 1), as VERDICT's analyser sums
    // them: each band takes each bin by the share of the bin's width inside it. Bands reaching above 0.48 of the
    // sample rate are left out. False when there is no power to speak of.
    bool bandsFromBins (const double* binPower, int bins, double binHz, double sampleRate, std::array<float, bands>& out, int& validBands);
}
