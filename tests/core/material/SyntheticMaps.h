// Synthetic height and normal maps for the PBR estimate tests ([material][pbr], P2-04).
// The surface is h(x, y) = amplitude * sin(2 pi fx x / N) [* sin(2 pi fy y / N)] over a tile of
// edge length tileM; x runs along a row, y downwards along the rows (like ImageView).
#pragma once

#include <nowave/material/PbrEstimator.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <numbers>
#include <vector>

namespace nowave::test
{
struct SyntheticImage
{
    std::vector<unsigned char> bytes;
    ImageView view;
};

// Writes value v in [0, 1] as an 8- or 16-bit sample (native byte order).
inline void putSample(std::vector<unsigned char>& bytes, std::size_t index, uint32_t bits, double v)
{
    v = std::clamp(v, 0.0, 1.0);
    if (bits == 8)
        bytes[index] = static_cast<unsigned char>(std::lround(v * 255.0));
    else
    {
        const uint16_t value = static_cast<uint16_t>(std::lround(v * 65535.0));
        std::memcpy(bytes.data() + index * 2, &value, sizeof(value));
    }
}

inline SyntheticImage makeImage(uint32_t size, uint32_t channels, uint32_t bits)
{
    SyntheticImage image;
    image.bytes.assign(static_cast<std::size_t>(size) * size * channels * (bits / 8), 0);
    image.view.data = image.bytes.data();
    image.view.width = size;
    image.view.height = size;
    image.view.channels = channels;
    image.view.bitsPerChannel = bits;
    image.view.rowStrideBytes = static_cast<std::size_t>(size) * channels * (bits / 8);
    return image;
}

/** Height map v = 0.5 + vAmplitude * sin(2 pi fx x / N); a flat map for vAmplitude 0. */
inline SyntheticImage heightSine(uint32_t size, uint32_t bits, double vAmplitude, uint32_t fx = 4,
                                 uint32_t channels = 1)
{
    SyntheticImage image = makeImage(size, channels, bits);
    for (uint32_t y = 0; y < size; ++y)
        for (uint32_t x = 0; x < size; ++x)
        {
            const double v = 0.5 + vAmplitude * std::sin(2.0 * std::numbers::pi * fx * x / size);
            for (uint32_t c = 0; c < channels; ++c)
                putSample(image.bytes, (static_cast<std::size_t>(y) * size + x) * channels + c, bits, v);
        }
    return image;
}

/**
 * Normal map of h = amplitudeM * sin(2 pi 4 x / N) * sin(2 pi 3 y / N) on a tile of tileM metres
 * (RMS height amplitudeM / 2). OpenGL: n ~ (-dh/dx, dh/drow, 1) with the green channel up in the
 * image; DirectX writes the negated green channel.
 */
inline SyntheticImage normalSine(uint32_t size, uint32_t bits, double amplitudeM, double tileM, bool directX)
{
    SyntheticImage image = makeImage(size, 3, bits);
    const double twoPi = 2.0 * std::numbers::pi;
    for (uint32_t y = 0; y < size; ++y)
        for (uint32_t x = 0; x < size; ++x)
        {
            const double px = twoPi * 4.0 * x / size, py = twoPi * 3.0 * y / size;
            const double hx = amplitudeM * (twoPi * 4.0 / tileM) * std::cos(px) * std::sin(py);
            const double hRow = amplitudeM * (twoPi * 3.0 / tileM) * std::sin(px) * std::cos(py);
            const double length = std::sqrt(hx * hx + hRow * hRow + 1.0);
            const double nx = -hx / length, ny = hRow / length, nz = 1.0 / length;
            const std::size_t base = (static_cast<std::size_t>(y) * size + x) * 3;
            putSample(image.bytes, base, bits, 0.5 * (nx + 1.0));
            putSample(image.bytes, base + 1, bits, 0.5 * ((directX ? -ny : ny) + 1.0));
            putSample(image.bytes, base + 2, bits, 0.5 * (nz + 1.0));
        }
    return image;
}
} // namespace nowave::test
