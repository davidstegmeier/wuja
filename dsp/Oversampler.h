#pragma once

#include <vector>

// Polyphase FIR oversampling by 2, 4 or 8 around the clipper. One Kaiser-windowed sinc (cutoff at the original Nyquist,
// 48 taps per phase, about 85 dB down) both ways; linear phase and odd length, so the round trip delays by exactly 48
// base-rate samples (1 ms at 48 kHz). Factor 1 passes straight through. Within 0.1 dB up to 20.2 kHz at 44.1 kHz (22.0
// at 48), 6 dB down at Nyquist and 80 dB down from 24.5 kHz (26.7): what the clipper makes just above Nyquist folds back
// above 19.5 kHz (21.3), never lower. A steeper band would cost latency, or the top of the passband.
namespace hong
{
    class Oversampler
    {
    public:
        void prepare (int factor, int channels);   // allocates
        void reset() noexcept;                     // does not

        int factor() const noexcept { return factor_; }
        int latency() const noexcept { return factor_ > 1 ? 2 * halfBase : 0; }   // base-rate samples, up and down
        int upLatency() const noexcept { return factor_ > 1 ? halfBase : 0; }

        // n base-rate samples of channel `ch` into n * factor; then n * factor back into n
        void up (int ch, const float* in, float* out, int n) noexcept;
        void down (int ch, const float* in, float* out, int n) noexcept;

    private:
        static constexpr int halfBase = 24;   // the filter's half length in base-rate samples

        int factor_ = 1, length_ = 1, perPhase_ = 1;
        std::vector<float> h_;                       // the prototype, length_ taps, unity gain at DC
        std::vector<std::vector<float>> phases_;     // factor_ phases of perPhase_ taps, gain factor_

        struct Channel
        {
            std::vector<float> upHistory, downHistory;   // doubled rings, newest first from the write position
            int upAt = 0, downAt = 0;
        };
        std::vector<Channel> channels_;
    };
}
