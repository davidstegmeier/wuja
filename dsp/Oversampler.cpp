#include "dsp/Oversampler.h"

#include <algorithm>
#include <cmath>

namespace hong
{
    namespace
    {
        constexpr double pi = 3.14159265358979323846;

        double besselI0 (double x)
        {
            double sum = 1.0, term = 1.0;
            for (int k = 1; k < 64; ++k)
            {
                term *= (x / (2.0 * k)) * (x / (2.0 * k));
                sum += term;
                if (term < 1.0e-14 * sum)
                    break;
            }
            return sum;
        }
    }

    void Oversampler::prepare (int factor, int channels)
    {
        factor_ = factor == 2 || factor == 4 || factor == 8 ? factor : 1;
        channels_.assign ((size_t) std::max (1, channels), {});
        if (factor_ == 1)
            return;

        length_ = 2 * halfBase * factor_ + 1;
        const double centre = (length_ - 1) / 2.0, cutoff = 0.5 / factor_, beta = 8.6;
        h_.assign ((size_t) length_, 0.0f);
        std::vector<double> h ((size_t) length_);
        double sum = 0.0;
        for (int k = 0; k < length_; ++k)
        {
            const double t = k - centre, x = 2.0 * cutoff * t;
            const double sinc = std::abs (x) < 1.0e-12 ? 1.0 : std::sin (pi * x) / (pi * x);
            const double r = t / centre;
            h[(size_t) k] = sinc * besselI0 (beta * std::sqrt (std::max (0.0, 1.0 - r * r))) / besselI0 (beta);
            sum += h[(size_t) k];
        }
        for (int k = 0; k < length_; ++k)
            h_[(size_t) k] = (float) (h[(size_t) k] / sum);

        perPhase_ = (length_ + factor_ - 1) / factor_;
        phases_.assign ((size_t) factor_, std::vector<float> ((size_t) perPhase_, 0.0f));
        for (int p = 0; p < factor_; ++p)
            for (int j = 0; j < perPhase_; ++j)
                if (const int k = p + j * factor_; k < length_)
                    phases_[(size_t) p][(size_t) j] = h_[(size_t) k] * (float) factor_;
        for (auto& c : channels_)
        {
            c.upHistory.assign ((size_t) (2 * perPhase_), 0.0f);
            c.downHistory.assign ((size_t) (2 * length_), 0.0f);
        }
        reset();
    }

    void Oversampler::reset() noexcept
    {
        for (auto& c : channels_)
        {
            std::fill (c.upHistory.begin(), c.upHistory.end(), 0.0f);
            std::fill (c.downHistory.begin(), c.downHistory.end(), 0.0f);
            c.upAt = 0;
            c.downAt = 0;
        }
    }

    void Oversampler::up (int ch, const float* in, float* out, int n) noexcept
    {
        if (factor_ == 1)
        {
            std::copy (in, in + n, out);
            return;
        }
        auto& c = channels_[(size_t) ch];
        for (int i = 0; i < n; ++i)
        {
            c.upAt = (c.upAt == 0 ? perPhase_ : c.upAt) - 1;   // newest first: the window runs forward from upAt
            c.upHistory[(size_t) c.upAt] = c.upHistory[(size_t) (c.upAt + perPhase_)] = in[i];
            const float* x = c.upHistory.data() + c.upAt;
            for (int p = 0; p < factor_; ++p)
            {
                const float* h = phases_[(size_t) p].data();
                float a0 = 0.0f, a1 = 0.0f;
                int j = 0;
                for (; j + 1 < perPhase_; j += 2)
                {
                    a0 += h[j] * x[j];
                    a1 += h[j + 1] * x[j + 1];
                }
                if (j < perPhase_)
                    a0 += h[j] * x[j];
                out[i * factor_ + p] = a0 + a1;
            }
        }
    }

    void Oversampler::down (int ch, const float* in, float* out, int n) noexcept
    {
        if (factor_ == 1)
        {
            std::copy (in, in + n, out);
            return;
        }
        auto& c = channels_[(size_t) ch];
        const float* h = h_.data();
        auto push = [&c, this] (float v) {
            c.downAt = (c.downAt == 0 ? length_ : c.downAt) - 1;
            c.downHistory[(size_t) c.downAt] = c.downHistory[(size_t) (c.downAt + length_)] = v;
        };
        for (int i = 0; i < n; ++i)
        {
            // Output i is taken right after the group's first sample, so the round trip is a whole number of samples;
            // the group's other samples wait for the next output
            push (in[i * factor_]);
            const float* x = c.downHistory.data() + c.downAt;
            float a0 = 0.0f, a1 = 0.0f, a2 = 0.0f, a3 = 0.0f;
            int k = 0;
            for (; k + 3 < length_; k += 4)
            {
                a0 += h[k] * x[k];
                a1 += h[k + 1] * x[k + 1];
                a2 += h[k + 2] * x[k + 2];
                a3 += h[k + 3] * x[k + 3];
            }
            for (; k < length_; ++k)
                a0 += h[k] * x[k];
            out[i] = (a0 + a1) + (a2 + a3);
            for (int p = 1; p < factor_; ++p)
                push (in[i * factor_ + p]);
        }
    }
}
