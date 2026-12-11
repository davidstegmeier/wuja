#include "dsp/VocalTap.h"

#include <cstdlib>

namespace xiao
{
void VocalTap::prepare (double sampleRate)
{
    analyser.prepare (sampleRate);
    hopSize = vocalmap::hopFor (sampleRate);   // a power of two (VocalFrame.h): the hop's grid is a mask
    hop.assign ((size_t) hopSize, 0.0f);
    analyser.reset();
    filled = 0;
    hopSong = -1;
    inputs = expected = 0;
    inputSong = false;
    passes = 0;
    pendingHead = pendingCount = 0;
    taps = 0;
    latencyNow = 0;
    tapSong = false;
    tapBase = 0;
    tapPass = 0;
}

void VocalTap::queue (const Change& c) noexcept
{
    if (pendingCount == maxPending)
    {
        // Full (a host jumping every few samples): the newest change in flight gives way to this one
        pending[(size_t) ((pendingHead + pendingCount - 1) % maxPending)] = c;
        return;
    }
    pending[(size_t) ((pendingHead + pendingCount) % maxPending)] = c;
    ++pendingCount;
}

void VocalTap::adopt() noexcept
{
    const auto& c = pending[(size_t) pendingHead];
    tapSong = c.song;
    tapBase = c.base;
    tapPass = c.pass;
    filled = 0;   // the hop being gathered belongs to what came before: left out
    pendingHead = (pendingHead + 1) % maxPending;
    --pendingCount;
}

void VocalTap::block (bool positioned, std::int64_t songSample, bool playing, int numSamples, int latency) noexcept
{
    latencyNow = std::max (0, latency);
    const bool song = positioned && playing;
    if (song)
    {
        if (inputSong && std::abs (songSample - expected) <= tolerance)
            expected += numSamples;   // goes on: counted on (a host's rounding of its position is not a jump)
        else
        {
            queue ({ inputs, songSample - inputs, true, ++passes });   // a start or a jump: a new pass
            expected = songSample + numSamples;
        }
    }
    else if (inputSong)
        queue ({ inputs, 0, false, passes });   // stopped (or the position gone): live frames from here
    inputSong = song;
    inputs += numSamples;
}

void VocalTap::finish (float pitchHz) noexcept
{
    filled = 0;
    if (sink == nullptr)
        return;
    vocalmap::VocalFrame f;
    f.songSample = hopSong;
    f.pass = tapPass;
    analyser.analyse (hop.data(), f);
    f.pitchHz = pitchHz > 0.0f && pitchHz < 20000.0f ? pitchHz : 0.0f;
    sink->vocalFrame (f);
}
} // namespace xiao
