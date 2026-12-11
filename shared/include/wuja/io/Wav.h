#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

// Just enough WAV for the renderers (kai-render, taixu-render) and their tests: reads 16/24/32-bit PCM and 32-bit float
// (plain or extensible), writes 24-bit PCM. Malformed input is an error, never read past: a chunk is parsed only when the
// file holds all of it, and a sample rate of 0 or a channel count of 0 is refused. Writing refuses what a WAV cannot hold
// or would hide: a non-finite sample (it would come out as full scale), channels of different lengths, a sample rate of
// 0, more than 4 GB of data.
namespace wuja::io::wav
{
    struct Audio
    {
        double sampleRate = 48000.0;
        std::vector<std::vector<float>> channels;
        size_t frames() const noexcept { return channels.empty() ? 0 : channels[0].size(); }
    };

    inline bool read (const std::string& path, Audio& out, std::string& error)
    {
        std::ifstream f (path, std::ios::binary);
        if (! f)
        {
            error = "cannot open " + path;
            return false;
        }
        const std::vector<char> bytes ((std::istreambuf_iterator<char> (f)), std::istreambuf_iterator<char>());
        // Every read below is within bytes: the callers check the chunk's extent first
        auto u16 = [&bytes] (size_t at) { std::uint16_t v; std::memcpy (&v, bytes.data() + at, 2); return v; };
        auto u32 = [&bytes] (size_t at) { std::uint32_t v; std::memcpy (&v, bytes.data() + at, 4); return v; };
        if (bytes.size() < 12 || std::memcmp (bytes.data(), "RIFF", 4) != 0 || std::memcmp (bytes.data() + 8, "WAVE", 4) != 0)
        {
            error = path + " is not a WAV file";
            return false;
        }

        int format = 0, channels = 0, bits = 0;
        std::uint32_t rate = 0;
        bool haveFormat = false;
        size_t dataAt = 0, dataSize = 0;
        for (size_t at = 12; at + 8 <= bytes.size();)
        {
            const size_t size = u32 (at + 4);
            const size_t body = at + 8;
            const bool whole = size <= bytes.size() - body;   // the chunk ends inside the file
            if (std::memcmp (bytes.data() + at, "fmt ", 4) == 0)
            {
                if (! whole || size < 16)
                {
                    error = path + ": its format chunk is cut short";
                    return false;
                }
                format = u16 (body);
                channels = u16 (body + 2);
                rate = u32 (body + 4);
                bits = u16 (body + 14);
                if (format == 0xFFFE)   // extensible: the subformat GUID's first two bytes
                {
                    if (size < 40)
                    {
                        error = path + ": its extensible format chunk is cut short";
                        return false;
                    }
                    format = u16 (body + 24);
                }
                haveFormat = true;
            }
            else if (std::memcmp (bytes.data() + at, "data", 4) == 0)
            {
                dataAt = body;
                dataSize = std::min (size, bytes.size() - body);   // a data chunk cut short: what is there
            }
            if (! whole)
                break;
            at = body + size + (size & 1);
        }
        if (! haveFormat || dataAt == 0)
        {
            error = path + ": no " + (haveFormat ? "data" : "format") + " chunk";
            return false;
        }
        if (channels <= 0 || rate == 0)
        {
            error = path + ": " + (channels <= 0 ? "no channels" : "a sample rate of 0");
            return false;
        }
        const bool pcm = format == 1 && (bits == 16 || bits == 24 || bits == 32);
        const bool floats = format == 3 && bits == 32;
        if (! pcm && ! floats)
        {
            error = path + ": unsupported WAV (16/24/32-bit PCM or 32-bit float)";
            return false;
        }

        out.sampleRate = rate;
        const size_t frameBytes = (size_t) channels * (size_t) (bits / 8);
        const size_t frames = dataSize / frameBytes;
        out.channels.assign ((size_t) channels, std::vector<float> (frames));
        const auto* d = reinterpret_cast<const unsigned char*> (bytes.data() + dataAt);
        for (size_t n = 0; n < frames; ++n)
            for (size_t c = 0; c < (size_t) channels; ++c)
            {
                const unsigned char* s = d + n * frameBytes + c * (size_t) (bits / 8);
                float v = 0.0f;
                if (format == 3)
                    std::memcpy (&v, s, 4);
                else if (bits == 16)
                    v = (float) (std::int16_t) (s[0] | (s[1] << 8)) / 32768.0f;
                else if (bits == 24)
                    v = (float) ((std::int32_t) ((std::uint32_t) s[0] << 8 | (std::uint32_t) s[1] << 16 | (std::uint32_t) s[2] << 24) >> 8) / 8388608.0f;
                else
                    v = (float) ((double) (std::int32_t) (s[0] | (s[1] << 8) | (s[2] << 16) | ((std::uint32_t) s[3] << 24)) / 2147483648.0);
                out.channels[c][n] = v;
            }
        return true;
    }

    inline bool write24 (const std::string& path, const Audio& a, std::string& error)
    {
        const size_t frames = a.frames(), channelCount = a.channels.size();
        if (channelCount == 0 || channelCount > 64)
        {
            error = "cannot write " + path + ": " + std::to_string (channelCount) + " channels";
            return false;
        }
        if (! (a.sampleRate >= 1.0 && a.sampleRate * (double) channelCount * 3.0 <= 4294967295.0))   // the byte rate fits too
        {
            error = "cannot write " + path + ": a sample rate of " + std::to_string (a.sampleRate);
            return false;
        }
        for (const auto& c : a.channels)
            if (c.size() != frames)
            {
                error = "cannot write " + path + ": its channels differ in length";
                return false;
            }
        const std::uint64_t dataBytes = (std::uint64_t) frames * channelCount * 3;
        if (dataBytes > 0xFFFFFFFFull - 36)
        {
            error = "cannot write " + path + ": more audio than a WAV holds (4 GB)";
            return false;
        }

        const auto channels = (std::uint16_t) channelCount;
        const auto rate = (std::uint32_t) std::lround (a.sampleRate);
        const auto dataSize = (std::uint32_t) dataBytes;
        std::vector<unsigned char> out;
        out.reserve (44 + (size_t) dataSize);
        auto put = [&out] (const void* p, size_t n) { out.insert (out.end(), (const unsigned char*) p, (const unsigned char*) p + n); };
        auto u16 = [&put] (std::uint16_t v) { put (&v, 2); };
        auto u32 = [&put] (std::uint32_t v) { put (&v, 4); };
        put ("RIFF", 4); u32 (36 + dataSize); put ("WAVE", 4);
        put ("fmt ", 4); u32 (16); u16 (1); u16 (channels); u32 (rate); u32 (rate * channels * 3u); u16 ((std::uint16_t) (channels * 3)); u16 (24);
        put ("data", 4); u32 (dataSize);
        for (size_t n = 0; n < frames; ++n)
            for (size_t c = 0; c < channelCount; ++c)
            {
                const float x = a.channels[c][n];
                if (! std::isfinite (x))
                {
                    error = "cannot write " + path + ": a non-finite sample (channel " + std::to_string (c + 1) + ", frame " + std::to_string (n) + ")";
                    return false;
                }
                const double v = std::clamp ((double) x, -1.0, 1.0);
                const auto s = (std::int32_t) std::clamp (std::round (v * 8388608.0), -8388608.0, 8388607.0);
                const unsigned char b[3] = { (unsigned char) (s & 0xFF), (unsigned char) ((s >> 8) & 0xFF), (unsigned char) ((s >> 16) & 0xFF) };
                put (b, 3);
            }
        std::ofstream f (path, std::ios::binary);
        if (! f.write ((const char*) out.data(), (std::streamsize) out.size()))
        {
            error = "cannot write " + path;
            return false;
        }
        return true;
    }
}
