#include "FelonyBoard.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace wujiaudio::felonyboard
{
    namespace
    {
        const double halfBand = std::pow (2.0, 1.0 / 12.0);

        std::string get (const linkboard::Fields& f, const char* key)
        {
            const auto it = f.find (key);
            return it == f.end() ? std::string() : it->second;
        }

        bool number (const std::string& text, double& out)
        {
            if (text.empty())
                return false;
            char* end = nullptr;
            const double v = std::strtod (text.c_str(), &end);
            if (end == text.c_str() || ! std::isfinite (v))
                return false;
            out = v;
            return true;
        }
    }

    double centre (int band) noexcept { return 20.0 * std::pow (2.0, band / 12.0); }
    double low (int band) noexcept { return centre (band) / halfBand; }
    double high (int band) noexcept { return centre (band) * halfBand; }

    std::string Info::verdictFile() const
    {
        const std::string prefix = "verdict:";
        return shape.rfind (prefix, 0) == 0 ? shape.substr (prefix.size()) : std::string();
    }

    linkboard::Fields describe (const Info& i)
    {
        linkboard::Fields f;
        f["kind"] = "FELONY";
        f["board"] = "1";
        f["pid"] = std::to_string (linkboard::processId());
        f["host"] = i.host.substr (0, 128);
        f["name"] = i.name.substr (0, 128);
        f["genre"] = i.genre;
        f["shape"] = i.shape;
        f["shape.name"] = i.shapeName.substr (0, 128);
        f["loud.target"] = i.loudTarget;
        char buffer[32];
        std::snprintf (buffer, sizeof (buffer), "%.2f", i.loudLufs);
        f["loud.lufs"] = buffer;
        std::string input;
        if (i.hasInput)
        {
            for (int b = 0; b < std::clamp (i.inputBands, 0, bands); ++b)
            {
                std::snprintf (buffer, sizeof (buffer), "%s%.1f", b == 0 ? "" : ",", std::max (-99.9f, i.input[(size_t) b]));
                input += buffer;
            }
            std::snprintf (buffer, sizeof (buffer), "%.1f", i.inputSeconds);
            f["input.seconds"] = buffer;
        }
        f["input"] = input;
        return f;
    }

    std::optional<Info> parse (const linkboard::Fields& f)
    {
        if (get (f, "kind") != "FELONY" || get (f, "board") != "1")
            return std::nullopt;
        Info i;
        i.name = get (f, "name");
        if (i.name.empty())
            i.name = "FELONY";
        i.host = get (f, "host");
        i.genre = get (f, "genre");
        i.shape = get (f, "shape");
        if (i.shape.empty())
            i.shape = "genre";
        i.shapeName = get (f, "shape.name");
        i.loudTarget = get (f, "loud.target");
        number (get (f, "loud.lufs"), i.loudLufs);

        // The input: up to 120 numbers; anything else and there is none
        const auto text = get (f, "input");
        int n = 0;
        size_t at = 0;
        bool good = ! text.empty();
        while (good && at <= text.size() && n < bands)
        {
            const size_t comma = text.find (',', at);
            double v = 0.0;
            good = number (text.substr (at, comma == std::string::npos ? std::string::npos : comma - at), v);
            if (good)
                i.input[(size_t) n++] = (float) v;
            if (comma == std::string::npos)
                break;
            at = comma + 1;
        }
        i.hasInput = good && n >= 24;   // at least the two lowest octaves' worth
        i.inputBands = i.hasInput ? n : 0;
        number (get (f, "input.seconds"), i.inputSeconds);
        return i;
    }

    std::vector<Info> read()
    {
        std::vector<Info> out;
        for (const auto& e : linkboard::read())
        {
            if (auto i = parse (linkboard::parse (e.text)))
            {
                i->slot = e.slot;
                i->owner = e.owner;
                out.push_back (std::move (*i));
            }
        }
        return out;
    }

    bool bandsFromBins (const double* binPower, int bins, double binHz, double sampleRate, std::array<float, bands>& out, int& validBands)
    {
        std::array<double, bands> power {};
        validBands = 0;
        double total = 0.0;
        for (int b = 0; b < bands; ++b)
        {
            const double lo = low (b), hi = high (b);
            if (hi >= 0.48 * sampleRate)
                break;
            validBands = b + 1;
            const int first = std::max (1, (int) std::floor (lo / binHz - 0.5));
            const int last = std::min (bins - 1, (int) std::ceil (hi / binHz + 0.5));
            double p = 0.0;
            for (int k = first; k <= last; ++k)
            {
                const double overlap = std::min (hi, (k + 0.5) * binHz) - std::max (lo, (k - 0.5) * binHz);
                if (overlap > 0.0)
                    p += overlap / binHz * binPower[k];
            }
            power[(size_t) b] = p;
            total += p;
        }
        if (! (total > 1.0e-30))
            return false;
        const double ref = 10.0 * std::log10 (total);
        for (int b = 0; b < bands; ++b)
            out[(size_t) b] = b < validBands ? (float) (power[(size_t) b] > 1.0e-30 ? 10.0 * std::log10 (power[(size_t) b]) - ref : -300.0) : -300.0f;
        return true;
    }
}
