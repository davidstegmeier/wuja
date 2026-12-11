#pragma once

// OSC 1.0 packets as REMOTE sends them (messages, bundles; int32, float32, string and blob arguments), parsed with
// every size checked: WUJI's, the same in WUJI, SHIV and FELONY (wuja's remote/), each in its own namespace
// (RemotePlace.h, beside this file and each plugin's own).
#include "RemotePlace.h"

#include <juce_osc/juce_osc.h>
#include <cstring>
#include <vector>

namespace WUJA_REMOTE_NAMESPACE::osc
{
struct Reader
{
    const char* data;
    int size, pos = 0;

    bool string (juce::String& out)
    {
        const int start = pos;
        while (pos < size && data[pos] != 0)
            ++pos;
        if (pos >= size)
            return false;
        out = juce::String::fromUTF8 (data + start, pos - start);
        const int padding = 4 - ((pos - start) & 3);
        if (padding > size - pos)
            return false;
        pos += padding;
        return true;
    }

    bool int32 (juce::int32& out)
    {
        if (size - pos < 4)
            return false;
        out = (juce::int32) juce::ByteOrder::bigEndianInt (data + pos);
        pos += 4;
        return true;
    }

    bool float32 (float& out)
    {
        juce::int32 bits = 0;
        if (! int32 (bits))
            return false;
        std::memcpy (&out, &bits, sizeof (out));
        return true;
    }

    bool blob (juce::MemoryBlock& out)
    {
        juce::int32 n = 0;
        if (! int32 (n) || n < 0 || n > size - pos)
            return false;
        out = juce::MemoryBlock (data + pos, (size_t) n);
        pos += n;
        const int padding = (4 - (n & 3)) & 3;
        if (padding > size - pos)
            return false;
        pos += padding;
        return true;
    }
};

inline void parsePacket (const char* data, int size, std::vector<juce::OSCMessage>& out, int depth = 0)
{
    if (size <= 0 || size > 65536 || out.size() >= 512) return;
    if (size >= 16 && std::memcmp (data, "#bundle", 8) == 0)
    {
        for (int pos = 16; depth < 4 && size - pos >= 4;)
        {
            const int n = (int) juce::ByteOrder::bigEndianInt (data + pos);
            pos += 4;
            if (n <= 0 || n > size - pos)
                return;
            parsePacket (data + pos, n, out, depth + 1);
            pos += n;
        }
        return;
    }

    Reader r { data, size };
    juce::String address, tags;
    if (! r.string (address) || ! address.startsWithChar ('/') || ! r.string (tags) || ! tags.startsWithChar (','))
        return;

    try
    {
        juce::OSCMessage m { juce::OSCAddressPattern (address) };
        for (int i = 1; i < tags.length(); ++i)
        {
            switch (tags[i])
            {
                case 'i': { juce::int32 v = 0;   if (! r.int32 (v))   return; m.addInt32 (v);   break; }
                case 'f': { float v = 0.0f;      if (! r.float32 (v)) return; m.addFloat32 (v); break; }
                case 's': { juce::String v;      if (! r.string (v))  return; m.addString (v);  break; }
                case 'b': { juce::MemoryBlock v; if (! r.blob (v))    return; m.addBlob (std::move (v)); break; }
                default:  return;
            }
        }
        out.push_back (std::move (m));
    }
    catch (const juce::OSCFormatError&) {}
}

}
