// Frankot-Chellappa integration with a periodic 2D FFT built from PFFFT complex transforms.
#include "material/NormalIntegration.h"

#include <pffft/pffft.h>

#include <cmath>
#include <cstddef>
#include <new>
#include <numbers>
#include <string>
#include <utility>

namespace nowave::pbr
{
namespace
{
struct AlignedBuffer
{
    explicit AlignedBuffer(std::size_t floats)
        : data(static_cast<float*>(pffft_aligned_malloc(floats * sizeof(float))))
    {
        if (data == nullptr)
            throw std::bad_alloc();
    }
    ~AlignedBuffer() { pffft_aligned_free(data); }
    AlignedBuffer(const AlignedBuffer&) = delete;
    AlignedBuffer& operator=(const AlignedBuffer&) = delete;
    float* data;
};

struct Fft2D
{
    Fft2D(PFFFT_Setup* setupIn, uint32_t sizeIn)
        : setup(setupIn), size(sizeIn), work(2 * static_cast<std::size_t>(sizeIn)),
          column(2 * static_cast<std::size_t>(sizeIn))
    {
    }
    ~Fft2D() { pffft_destroy_setup(setup); }
    Fft2D(const Fft2D&) = delete;
    Fft2D& operator=(const Fft2D&) = delete;

    // In place on `data` (size x size complex values, interleaved, row-major): rows, then columns.
    void transform(float* data, pffft_direction_t direction)
    {
        for (uint32_t r = 0; r < size; ++r)
        {
            float* row = data + 2 * static_cast<std::size_t>(r) * size;
            pffft_transform_ordered(setup, row, row, work.data, direction);
        }
        for (uint32_t c = 0; c < size; ++c)
        {
            for (uint32_t r = 0; r < size; ++r)
            {
                const std::size_t i = 2 * (static_cast<std::size_t>(r) * size + c);
                column.data[2 * r] = data[i];
                column.data[2 * r + 1] = data[i + 1];
            }
            pffft_transform_ordered(setup, column.data, column.data, work.data, direction);
            for (uint32_t r = 0; r < size; ++r)
            {
                const std::size_t i = 2 * (static_cast<std::size_t>(r) * size + c);
                data[i] = column.data[2 * r];
                data[i + 1] = column.data[2 * r + 1];
            }
        }
    }

    PFFFT_Setup* setup;
    uint32_t size;
    AlignedBuffer work;
    AlignedBuffer column;
};

bool isPowerOfTwo(uint32_t value) { return value != 0 && (value & (value - 1)) == 0; }
} // namespace

Result<HeightField> integrateSlopes(std::span<const double> p, std::span<const double> q, uint32_t size,
                                    double spacingM)
{
    const std::size_t count = static_cast<std::size_t>(size) * size;
    if (size < 16 || size > 4096 || !isPowerOfTwo(size) || p.size() != count || q.size() != count
        || !(spacingM > 0.0) || !std::isfinite(spacingM))
        return Result<HeightField>::failure(
            Diagnostic::error("invalid_value", "", "The slope fields have an invalid size or pixel spacing."));
    PFFFT_Setup* setup = pffft_new_setup(static_cast<int>(size), PFFFT_COMPLEX);
    if (setup == nullptr)
        return Result<HeightField>::failure(
            Diagnostic::error("invalid_value", "", "The slope field size is not supported by the FFT."));
    Fft2D fft(setup, size);

    AlignedBuffer pSpec(2 * count);
    AlignedBuffer qSpec(2 * count);
    AlignedBuffer hSpec(2 * count);
    for (std::size_t i = 0; i < count; ++i)
    {
        pSpec.data[2 * i] = static_cast<float>(p[i]);
        pSpec.data[2 * i + 1] = 0.0f;
        qSpec.data[2 * i] = static_cast<float>(q[i]);
        qSpec.data[2 * i + 1] = 0.0f;
    }
    fft.transform(pSpec.data, PFFFT_FORWARD);
    fft.transform(qSpec.data, PFFFT_FORWARD);

    // Angular wave number of index m (rad/m): 2 pi / (size * spacing) * (m, or m - size above N/2).
    const double dk = 2.0 * std::numbers::pi / (static_cast<double>(size) * spacingM);
    auto wave = [&](uint32_t m) {
        return dk * (m <= size / 2 ? static_cast<double>(m) : static_cast<double>(m) - static_cast<double>(size));
    };

    double energyH = 0.0;      // sum |H|^2 (H(0) = 0)
    double energySlopes = 0.0; // sum |P|^2 + |Q|^2
    double energyError = 0.0;  // sum |i kx H - P|^2 + |i ky H - Q|^2
    for (uint32_t ky = 0; ky < size; ++ky)
        for (uint32_t kx = 0; kx < size; ++kx)
        {
            const std::size_t i = static_cast<std::size_t>(ky) * size + kx;
            const double pr = pSpec.data[2 * i], pim = pSpec.data[2 * i + 1];
            const double qr = qSpec.data[2 * i], qim = qSpec.data[2 * i + 1];
            const double wx = wave(kx), wy = wave(ky);
            const double k2 = wx * wx + wy * wy;
            double hr = 0.0, him = 0.0;
            if (k2 > 0.0)
            {
                // H = -i (kx P + ky Q) / k^2
                const double ar = wx * pr + wy * qr, ai = wx * pim + wy * qim;
                hr = ai / k2;
                him = -ar / k2;
            }
            hSpec.data[2 * i] = static_cast<float>(hr);
            hSpec.data[2 * i + 1] = static_cast<float>(him);
            energyH += hr * hr + him * him;
            energySlopes += pr * pr + pim * pim + qr * qr + qim * qim;
            // i kx H = kx * (-him, hr)
            const double exr = -wx * him - pr, exi = wx * hr - pim;
            const double eyr = -wy * him - qr, eyi = wy * hr - qim;
            energyError += exr * exr + exi * exi + eyr * eyr + eyi * eyi;
        }

    HeightField field;
    // Parseval with unscaled forward transforms: sum |h|^2 = sum |H|^2 / N, N = size^2 values;
    // RMS = sqrt(sum |h|^2 / N) = sqrt(sum |H|^2) / N.
    field.sigmaM = std::sqrt(energyH) / static_cast<double>(count);
    field.integrabilityResidual = energySlopes > 0.0 ? std::sqrt(energyError / energySlopes) : 0.0;

    fft.transform(hSpec.data, PFFFT_BACKWARD);
    field.heights.resize(count);
    const double scale = 1.0 / static_cast<double>(count);
    for (std::size_t i = 0; i < count; ++i)
        field.heights[i] = static_cast<double>(hSpec.data[2 * i]) * scale;

    Result<HeightField> result;
    result.value = std::move(field);
    return result;
}
} // namespace nowave::pbr
