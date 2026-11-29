#include "convolution/FirHead.h"

#include <algorithm>
#include <cstring>

#if defined(_MSC_VER)
#define NOWAVE_RESTRICT __restrict
#else
#define NOWAVE_RESTRICT __restrict__
#endif

namespace nowave::convolution
{
void FirHead::prepare(int numSources)
{
    numSources_ = numSources;
    buffers_.assign(static_cast<std::size_t>(numSources) * kStride, 0.0f);
}

void FirHead::reset() noexcept { std::fill(buffers_.begin(), buffers_.end(), 0.0f); }

void FirHead::write(int source, const float* input, int numSamples) noexcept
{
    std::memcpy(buffers_.data() + static_cast<std::size_t>(source) * kStride + kHistory, input,
                sizeof(float) * static_cast<std::size_t>(numSamples));
}

const float* FirHead::segment(int source) const noexcept
{
    return buffers_.data() + static_cast<std::size_t>(source) * kStride + kHistory;
}

void FirHead::advance(int numSamples) noexcept
{
    for (int s = 0; s < numSources_; ++s)
    {
        float* b = buffers_.data() + static_cast<std::size_t>(s) * kStride;
        std::memmove(b, b + numSamples, sizeof(float) * kHistory);
    }
}

void FirHead::accumulate(const float* taps, int numTaps, const float* x, float* y,
                         int numSamples) noexcept
{
    if (numSamples >= 8)
    {
        // One tap at a time over the whole segment: the inner loop is a plain axpy that the
        // compiler vectorises (no reduction, so no reassociation needed).
        float* NOWAVE_RESTRICT out = y;
        for (int n = 0; n < numTaps; ++n)
        {
            const float c = taps[n];
            const float* NOWAVE_RESTRICT in = x - n;
            for (int i = 0; i < numSamples; ++i)
                out[i] += c * in[i];
        }
        return;
    }
    // Short segments: one dot product per output sample with four partial sums.
    for (int i = 0; i < numSamples; ++i)
    {
        const float* xi = x + i;
        float s0 = 0.0f, s1 = 0.0f, s2 = 0.0f, s3 = 0.0f;
        int n = 0;
        for (; n + 4 <= numTaps; n += 4)
        {
            s0 += taps[n] * xi[-n];
            s1 += taps[n + 1] * xi[-n - 1];
            s2 += taps[n + 2] * xi[-n - 2];
            s3 += taps[n + 3] * xi[-n - 3];
        }
        for (; n < numTaps; ++n)
            s0 += taps[n] * xi[-n];
        y[i] += (s0 + s1) + (s2 + s3);
    }
}
} // namespace nowave::convolution
