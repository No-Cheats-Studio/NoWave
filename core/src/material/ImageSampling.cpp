// Checking and periodic resampling of PBR maps (phase-2 plan 3.5 steps 1 and 2).
#include "material/ImageSampling.h"

#include <cmath>
#include <cstring>
#include <string>
#include <utility>

namespace nowave::pbr
{
namespace
{
void addError(std::vector<Diagnostic>& diagnostics, std::string_view pointer, const char* code, std::string message)
{
    diagnostics.push_back(Diagnostic::error(code, std::string(pointer), std::move(message)));
}

double sampleAt(const unsigned char* row, uint32_t x, uint32_t channels, uint32_t channel, uint32_t bits)
{
    const std::size_t index = static_cast<std::size_t>(x) * channels + channel;
    if (bits == 8)
        return static_cast<double>(row[index]) / 255.0;
    uint16_t value = 0;
    std::memcpy(&value, row + index * 2, sizeof(value)); // native byte order, alignment not assumed
    return static_cast<double>(value) / 65535.0;
}

// Source pixels covered by one target pixel of an axis, with their area weights (sum 1). Pixel i
// of `target` covers [i*s, (i+1)*s) of the source axis, s = source/target (area average; for
// upsampling every target pixel takes the source pixel it lies in). Indices wrap (periodic).
struct AxisWeights
{
    std::vector<uint32_t> first;   // first source index of target pixel i (already wrapped)
    std::vector<uint32_t> offset;  // start of target pixel i in `weights` (size target + 1)
    std::vector<double> weights;
};

AxisWeights makeAxisWeights(uint32_t source, uint32_t target)
{
    AxisWeights axis;
    axis.first.resize(target);
    axis.offset.resize(static_cast<std::size_t>(target) + 1);
    const double scale = static_cast<double>(source) / static_cast<double>(target);
    for (uint32_t i = 0; i < target; ++i)
    {
        const double begin = i * scale;
        const double end = (i + 1) * scale;
        const uint32_t lo = static_cast<uint32_t>(std::floor(begin));
        uint32_t hi = static_cast<uint32_t>(std::ceil(end));
        if (hi <= lo)
            hi = lo + 1;
        axis.first[i] = lo % source;
        axis.offset[i] = static_cast<uint32_t>(axis.weights.size());
        double sum = 0.0;
        const std::size_t start = axis.weights.size();
        for (uint32_t j = lo; j < hi; ++j)
        {
            const double overlap = std::fmin(end, static_cast<double>(j) + 1.0) - std::fmax(begin, static_cast<double>(j));
            const double weight = overlap > 0.0 ? overlap : 0.0;
            axis.weights.push_back(weight);
            sum += weight;
        }
        for (std::size_t w = start; w < axis.weights.size(); ++w)
            axis.weights[w] /= sum;
    }
    axis.offset[target] = static_cast<uint32_t>(axis.weights.size());
    return axis;
}
} // namespace

bool validateImage(const ImageView& image, std::string_view pointer, std::vector<Diagnostic>& diagnostics)
{
    const std::size_t before = diagnostics.size();
    if (image.data == nullptr)
        addError(diagnostics, pointer, "invalid_image", "The image has no pixel data.");
    if (image.width < kPbrMinImageDimension || image.width > kPbrMaxImageDimension
        || image.height < kPbrMinImageDimension || image.height > kPbrMaxImageDimension)
        addError(diagnostics, pointer, "out_of_range", "The image width and height must be 4 to 8192 pixels.");
    if (image.channels < 1 || image.channels > 4)
        addError(diagnostics, pointer, "out_of_range", "The image must have 1 to 4 channels.");
    if (image.bitsPerChannel != 8 && image.bitsPerChannel != 16)
        addError(diagnostics, pointer, "unknown_value", "The image must have 8 or 16 bits per channel.");
    if (diagnostics.size() != before)
        return false; // the products below are only meaningful for sane dimensions

    const uint64_t bytesPerPixel = static_cast<uint64_t>(image.channels) * (image.bitsPerChannel / 8);
    const uint64_t minStride = static_cast<uint64_t>(image.width) * bytesPerPixel;
    if (static_cast<uint64_t>(image.rowStrideBytes) < minStride)
        addError(diagnostics, pointer, "invalid_image", "The row stride is smaller than one row of pixels.");
    else if (image.bitsPerChannel == 16 && image.rowStrideBytes % 2 != 0)
        // Rows of 16-bit samples would start between two samples (R3-N7).
        addError(diagnostics, pointer, "invalid_image", "A 16-bit image needs an even row stride.");
    else if (static_cast<uint64_t>(image.rowStrideBytes) > kPbrMaxImageBytes
             || static_cast<uint64_t>(image.rowStrideBytes) * image.height > kPbrMaxImageBytes)
        addError(diagnostics, pointer, "out_of_range", "The image is larger than 1 GiB.");
    return diagnostics.size() == before;
}

std::vector<double> resampleChannel(const ImageView& image, uint32_t channel, uint32_t size)
{
    std::vector<Diagnostic> ignored;
    if (size == 0 || !validateImage(image, "", ignored) || channel >= image.channels)
        return {};

    const AxisWeights xs = makeAxisWeights(image.width, size);
    const AxisWeights ys = makeAxisWeights(image.height, size);
    const auto* base = static_cast<const unsigned char*>(image.data);

    // Pass 1: average along x for every source row that is needed (all rows in the worst case).
    std::vector<double> rows(static_cast<std::size_t>(image.height) * size);
    for (uint32_t y = 0; y < image.height; ++y)
    {
        const unsigned char* row = base + static_cast<std::size_t>(y) * image.rowStrideBytes;
        double* out = rows.data() + static_cast<std::size_t>(y) * size;
        for (uint32_t tx = 0; tx < size; ++tx)
        {
            double sum = 0.0;
            for (uint32_t k = xs.offset[tx]; k < xs.offset[tx + 1]; ++k)
            {
                const uint32_t sx = (xs.first[tx] + (k - xs.offset[tx])) % image.width;
                sum += xs.weights[k] * sampleAt(row, sx, image.channels, channel, image.bitsPerChannel);
            }
            out[tx] = sum;
        }
    }

    // Pass 2: average along y.
    std::vector<double> result(static_cast<std::size_t>(size) * size);
    for (uint32_t ty = 0; ty < size; ++ty)
        for (uint32_t tx = 0; tx < size; ++tx)
        {
            double sum = 0.0;
            for (uint32_t k = ys.offset[ty]; k < ys.offset[ty + 1]; ++k)
            {
                const uint32_t sy = (ys.first[ty] + (k - ys.offset[ty])) % image.height;
                sum += ys.weights[k] * rows[static_cast<std::size_t>(sy) * size + tx];
            }
            result[static_cast<std::size_t>(ty) * size + tx] = sum;
        }
    return result;
}
} // namespace nowave::pbr
