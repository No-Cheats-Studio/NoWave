// std430 layouts shared by the CPU and raytracer.comp: the CPU mirrors (static offsets) and a
// cross-check against the compiled shader. The SPIR-V module carries the member offsets and
// array strides that the GLSL compiler assigned; they are read per descriptor binding and
// compared with offsetof/sizeof of the CPU structs, so a change on only one side fails here.

#include "sim/GpuLayout.h"
#include "sim/RaytraceParameters.h"

#include "raytracer_spv.h"

#include <nowave/sim/RaySegment.h>

#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <vector>

using namespace nowave;

namespace
{
// Minimal SPIR-V reader: types, decorations and descriptor bindings (no debug names needed,
// the optimised module has none).
class SpirvLayouts
{
public:
    SpirvLayouts(const std::uint8_t* bytes, std::size_t size)
    {
        std::vector<std::uint32_t> words(size / 4);
        std::memcpy(words.data(), bytes, words.size() * 4);
        valid = words.size() > 5 && words[0] == 0x07230203u;
        for (std::size_t i = 5; valid && i < words.size();)
        {
            const std::uint32_t count = words[i] >> 16;
            const std::uint32_t opcode = words[i] & 0xffffu;
            if (count == 0 || i + count > words.size())
            {
                valid = false;
                break;
            }
            const std::uint32_t* w = &words[i];
            switch (opcode)
            {
                case 71: // OpDecorate target decoration value
                    if (w[2] == 33) // Binding
                        bindingOf[w[1]] = w[3];
                    else if (w[2] == 6) // ArrayStride
                        strideOf[w[1]] = w[3];
                    break;
                case 72: // OpMemberDecorate struct member decoration value
                    if (w[3] == 35) // Offset
                        offsets[w[1]][w[2]] = w[4];
                    break;
                case 28: // OpTypeArray result element length
                case 29: // OpTypeRuntimeArray result element
                    elementOf[w[1]] = w[2];
                    break;
                case 30: // OpTypeStruct result members...
                    members[w[1]].assign(w + 2, w + count);
                    break;
                case 32: // OpTypePointer result storage type
                    pointee[w[1]] = w[3];
                    break;
                case 59: // OpVariable type result storage
                    typeOfVariable[w[2]] = w[1];
                    break;
                default:
                    break;
            }
            i += count;
        }
    }

    bool isValid() const noexcept { return valid; }

    /** Block struct of the storage buffer at `binding` (0 if not found). */
    std::uint32_t block(std::uint32_t binding) const
    {
        for (const auto& [variable, b] : bindingOf)
            if (b == binding && typeOfVariable.count(variable) != 0)
                return lookup(pointee, typeOfVariable.at(variable));
        return 0;
    }

    /** Runtime array (member 0) of the block at `binding`. */
    std::uint32_t runtimeArray(std::uint32_t binding) const
    {
        const auto it = members.find(block(binding));
        return it != members.end() && !it->second.empty() ? it->second[0] : 0;
    }

    std::uint32_t element(std::uint32_t array) const { return lookup(elementOf, array); }
    std::uint32_t stride(std::uint32_t array) const { return lookup(strideOf, array); }

    std::vector<std::uint32_t> memberOffsets(std::uint32_t structId) const
    {
        std::vector<std::uint32_t> result;
        const auto it = offsets.find(structId);
        if (it != offsets.end())
            for (const auto& [member, offset] : it->second)
                result.push_back(offset);
        return result;
    }

    std::uint32_t memberType(std::uint32_t structId, std::size_t member) const
    {
        const auto it = members.find(structId);
        return it != members.end() && member < it->second.size() ? it->second[member] : 0;
    }

private:
    static std::uint32_t lookup(const std::map<std::uint32_t, std::uint32_t>& map,
                                std::uint32_t key)
    {
        const auto it = map.find(key);
        return it != map.end() ? it->second : 0;
    }

    bool valid = false;
    std::map<std::uint32_t, std::uint32_t> bindingOf, strideOf, elementOf, pointee, typeOfVariable;
    std::map<std::uint32_t, std::map<std::uint32_t, std::uint32_t>> offsets;
    std::map<std::uint32_t, std::vector<std::uint32_t>> members;
};

const SpirvLayouts& shaderLayouts()
{
    static const SpirvLayouts layouts(shaders::kRaytracerSPV, shaders::kRaytracerSPVSizeBytes);
    return layouts;
}

using Offsets = std::vector<std::uint32_t>;

// Element struct and stride of the runtime array in the storage buffer at `binding`.
struct ArrayLayout
{
    Offsets members;
    std::uint32_t stride = 0;
};

ArrayLayout arrayAt(std::uint32_t binding)
{
    const auto& spirv = shaderLayouts();
    const std::uint32_t array = spirv.runtimeArray(binding);
    return { spirv.memberOffsets(spirv.element(array)), spirv.stride(array) };
}
} // namespace

TEST_CASE("CPU mirrors have the std430 sizes and offsets", "[sim][layout]")
{
    STATIC_REQUIRE(sizeof(GPUBVHNode) == 48);
    STATIC_REQUIRE(alignof(GPUBVHNode) == 16);
    STATIC_REQUIRE(offsetof(GPUBVHNode, aabbMinX) == 0);
    STATIC_REQUIRE(offsetof(GPUBVHNode, leftChildBits) == 12);
    STATIC_REQUIRE(offsetof(GPUBVHNode, aabbMaxX) == 16);
    STATIC_REQUIRE(offsetof(GPUBVHNode, rightChildBits) == 28);
    STATIC_REQUIRE(offsetof(GPUBVHNode, triIndex) == 32);

    STATIC_REQUIRE(sizeof(GPUTriangle) == 80);
    STATIC_REQUIRE(alignof(GPUTriangle) == 16);
    STATIC_REQUIRE(offsetof(GPUTriangle, v0x) == 0);
    STATIC_REQUIRE(offsetof(GPUTriangle, v1x) == 16);
    STATIC_REQUIRE(offsetof(GPUTriangle, v2x) == 32);
    STATIC_REQUIRE(offsetof(GPUTriangle, nx) == 48);
    STATIC_REQUIRE(offsetof(GPUTriangle, materialIndex) == 64);

    STATIC_REQUIRE(sizeof(GPUMaterial) == 32);
    STATIC_REQUIRE(alignof(GPUMaterial) == 16);
    STATIC_REQUIRE(offsetof(GPUMaterial, absorption) == 0);
    STATIC_REQUIRE(offsetof(GPUMaterial, scattering) == 24);

    STATIC_REQUIRE(sizeof(RayTap) == 48);
    STATIC_REQUIRE(alignof(RayTap) == 16);
    STATIC_REQUIRE(offsetof(RayTap, bin) == 0);
    STATIC_REQUIRE(offsetof(RayTap, kind) == 12);
    STATIC_REQUIRE(offsetof(RayTap, energy) == 16);
    STATIC_REQUIRE(offsetof(RayTap, timeSeconds) == 40);

    STATIC_REQUIRE(sizeof(RaySegment) == 64);
    STATIC_REQUIRE(alignof(RaySegment) == 16);
    STATIC_REQUIRE(offsetof(RaySegment, energy) == 32);
    STATIC_REQUIRE(offsetof(RaySegment, reflectionIndex) == 56);

    STATIC_REQUIRE(sizeof(RaytraceParameters) == 624);
    STATIC_REQUIRE(alignof(RaytraceParameters) == 16);
}

TEST_CASE("Compiled shader layouts match the CPU mirrors", "[sim][layout]")
{
    const auto& spirv = shaderLayouts();
    REQUIRE(spirv.isValid());

    SECTION("binding 0: BVH nodes")
    {
        const ArrayLayout nodes = arrayAt(0);
        CHECK(nodes.stride == sizeof(GPUBVHNode));
        REQUIRE(nodes.members.size() == 6);
        CHECK(nodes.members[0] == offsetof(GPUBVHNode, aabbMinX));
        CHECK(nodes.members[1] == offsetof(GPUBVHNode, aabbMaxX));
        CHECK(nodes.members[2] == offsetof(GPUBVHNode, triIndex));
    }

    SECTION("binding 1: triangles")
    {
        const ArrayLayout triangles = arrayAt(1);
        CHECK(triangles.stride == sizeof(GPUTriangle));
        REQUIRE(triangles.members.size() == 8);
        CHECK(triangles.members[0] == offsetof(GPUTriangle, v0x));
        CHECK(triangles.members[1] == offsetof(GPUTriangle, v1x));
        CHECK(triangles.members[2] == offsetof(GPUTriangle, v2x));
        CHECK(triangles.members[3] == offsetof(GPUTriangle, nx));
        CHECK(triangles.members[4] == offsetof(GPUTriangle, materialIndex));
    }

    SECTION("binding 2: materials (absorptionA, absorptionB = 2k, 4k, scattering)")
    {
        const ArrayLayout materials = arrayAt(2);
        CHECK(materials.stride == sizeof(GPUMaterial));
        REQUIRE(materials.members.size() == 2);
        CHECK(materials.members[0] == offsetof(GPUMaterial, absorption));
        CHECK(materials.members[1] == offsetof(GPUMaterial, absorption) + 4 * sizeof(float));
        CHECK(materials.members[1] + 2 * sizeof(float) == offsetof(GPUMaterial, scattering));
    }

    SECTION("binding 3: taps (info, energyA, energyB = 2k, 4k, time)")
    {
        const ArrayLayout taps = arrayAt(3);
        CHECK(taps.stride == sizeof(RayTap));
        REQUIRE(taps.members.size() == 3);
        CHECK(taps.members[0] == offsetof(RayTap, bin));
        CHECK(taps.members[1] == offsetof(RayTap, energy));
        CHECK(taps.members[2] == offsetof(RayTap, energy) + 4 * sizeof(float));
        CHECK(taps.members[2] + 2 * sizeof(float) == offsetof(RayTap, timeSeconds));
    }

    SECTION("binding 6: ray segments")
    {
        const ArrayLayout segments = arrayAt(6);
        CHECK(segments.stride == sizeof(RaySegment));
        REQUIRE(segments.members.size() == 6);
        CHECK(segments.members[0] == offsetof(RaySegment, start));
        CHECK(segments.members[1] == offsetof(RaySegment, end));
        CHECK(segments.members[2] == offsetof(RaySegment, energy));
        CHECK(segments.members[3] == offsetof(RaySegment, energy) + 4 * sizeof(float));
        CHECK(segments.members[4] == offsetof(RaySegment, reflectionIndex));
        CHECK(segments.members[5] == offsetof(RaySegment, pad));
    }

    SECTION("binding 5: parameters")
    {
        const std::uint32_t block = spirv.block(5);
        const Offsets members = spirv.memberOffsets(block);
        const Offsets expected {
            offsetof(RaytraceParameters, sourcePositions),
            offsetof(RaytraceParameters, sourceDirections),
            offsetof(RaytraceParameters, receiverPositions),
            offsetof(RaytraceParameters, receiverDirections),
            offsetof(RaytraceParameters, sourcePatterns),
            offsetof(RaytraceParameters, receiverPatterns),
            offsetof(RaytraceParameters, configuration),
            offsetof(RaytraceParameters, work),
            offsetof(RaytraceParameters, physics),
        };
        CHECK(members == expected);
        // Arrays of vec4 / ivec4: 16-byte stride, 8 emitters resp. 8 patterns per array.
        for (std::size_t member = 0; member < 6; ++member)
            CHECK(spirv.stride(spirv.memberType(block, member)) == 16);
        CHECK(members.back() + 4 * sizeof(float) == sizeof(RaytraceParameters));
    }
}
