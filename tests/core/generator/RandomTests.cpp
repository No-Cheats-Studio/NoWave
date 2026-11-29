// [generator][random] (phase-2 P2-01, plan 3.6): SplitMix64 against the reference implementation
// of S. Vigna (splitmix64.c), uniform01() from the upper 53 bits, unbiased below(n), and the
// sub-streams subSeed(seed, tag) over FNV-1a-64. The expected values were computed independently
// with a Python port of splitmix64.c and the FNV-1a definition.
// [generator][embed]: the embedded generator data equals the files under core/resources.
#include "generator/Random.h"

#include "builtin_scenes.h"
#include "furniture_data.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

using nowave::generator::fnv1a64;
using nowave::generator::SplitMix64;
using nowave::generator::subSeed;

namespace
{
struct ReferenceSequence
{
    uint64_t seed;
    std::array<uint64_t, 3> values;
};

constexpr std::array<ReferenceSequence, 3> kReference { {
    { 0x0000000000000000ull, { 0xe220a8397b1dcdafull, 0x6e789e6aa1b965f4ull, 0x06c45d188009454full } },
    { 0x0000000000000001ull, { 0x910a2dec89025cc1ull, 0xbeeb8da1658eec67ull, 0xf893a2eefb32555eull } },
    { 0x0123456789abcdefull, { 0x157a3807a48faa9dull, 0xd573529b34a1d093ull, 0x2f90b72e996dccbeull } },
} };

/** Chi-square statistic of `counts` against a uniform distribution. */
template <std::size_t N>
double chiSquare(const std::array<int, N>& counts, int total)
{
    const double expected = static_cast<double>(total) / static_cast<double>(N);
    double statistic = 0.0;
    for (const int count : counts)
    {
        const double difference = static_cast<double>(count) - expected;
        statistic += difference * difference / expected;
    }
    return statistic;
}

// 99.9 % quantile of the chi-square distribution with 9 degrees of freedom.
constexpr double kChiSquare9DegreesP999 = 27.877;
} // namespace

TEST_CASE("SplitMix64 reproduces the reference sequence of splitmix64.c", "[generator][random]")
{
    for (const ReferenceSequence& reference : kReference)
    {
        INFO("seed " << reference.seed);
        SplitMix64 random(reference.seed);
        for (const uint64_t expected : reference.values)
            CHECK(random.next() == expected);
    }

    // Usable at compile time (no hidden state, no library calls).
    constexpr uint64_t first = [] {
        SplitMix64 random(0);
        return random.next();
    }();
    CHECK(first == kReference[0].values[0]);

    // The state advances by the golden-ratio increment per draw.
    SplitMix64 random(5);
    random.next();
    random.next();
    CHECK(random.state() == 5u + 2u * nowave::generator::kSplitMix64Increment);
}

TEST_CASE("SplitMix64::uniform01 uses the upper 53 bits and stays in [0, 1)", "[generator][random]")
{
    SplitMix64 random(42);
    // First raw value for seed 42: 0xbdd732262feb6e95.
    CHECK(random.uniform01() == static_cast<double>(0xbdd732262feb6e95ull >> 11) * 0x1.0p-53);

    SplitMix64 sameSeed(42);
    CHECK(sameSeed.uniform01() == 0.7415648787718233);

    SplitMix64 range(1);
    bool inRange = true;
    for (int draw = 0; draw < 100000; ++draw)
    {
        const double value = range.uniform01();
        inRange = inRange && value >= 0.0 && value < 1.0;
    }
    CHECK(inRange);

    // The largest possible value is (2^53 - 1) / 2^53 < 1.
    CHECK(static_cast<double>(std::numeric_limits<uint64_t>::max() >> 11) * 0x1.0p-53 < 1.0);
}

TEST_CASE("SplitMix64::below(n) always lies in [0, n)", "[generator][random]")
{
    SplitMix64 random(7);
    CHECK(random.below(0) == 0u);
    for (int draw = 0; draw < 100; ++draw)
        CHECK(random.below(1) == 0u);

    const uint64_t half = uint64_t { 1 } << 63;
    for (const uint64_t n : { uint64_t { 2 }, uint64_t { 3 }, uint64_t { 7 }, uint64_t { 10 }, uint64_t { 1000 },
                              uint64_t { 0xffffffffu }, half - 1, half, half + 1,
                              std::numeric_limits<uint64_t>::max() })
    {
        INFO("n = " << n);
        bool inRange = true;
        for (int draw = 0; draw < 2000; ++draw)
            inRange = inRange && random.below(n) < n;
        CHECK(inRange);
    }

    // n = 3: every value occurs.
    std::set<uint64_t> seen;
    for (int draw = 0; draw < 100; ++draw)
        seen.insert(random.below(3));
    CHECK(seen == std::set<uint64_t> { 0, 1, 2 });
}

TEST_CASE("SplitMix64: chi-square over 10 classes with 1e5 draws", "[generator][random]")
{
    constexpr int kDraws = 100000;

    SplitMix64 integers(20261129);
    std::array<int, 10> belowCounts {};
    for (int draw = 0; draw < kDraws; ++draw)
        ++belowCounts[static_cast<std::size_t>(integers.below(10))];
    const double belowStatistic = chiSquare(belowCounts, kDraws);
    INFO("chi-square below(10) = " << belowStatistic);
    CHECK(belowStatistic < kChiSquare9DegreesP999);

    SplitMix64 doubles(20261129);
    std::array<int, 10> uniformCounts {};
    for (int draw = 0; draw < kDraws; ++draw)
        ++uniformCounts[static_cast<std::size_t>(doubles.uniform01() * 10.0)];
    const double uniformStatistic = chiSquare(uniformCounts, kDraws);
    INFO("chi-square uniform01 = " << uniformStatistic);
    CHECK(uniformStatistic < kChiSquare9DegreesP999);
}

TEST_CASE("subSeed gives distinct, pinned streams per tag", "[generator][random]")
{
    // FNV-1a-64 reference values.
    CHECK(fnv1a64("") == 0xcbf29ce484222325ull);
    CHECK(fnv1a64("a") == 0xaf63dc4c8601ec8cull);
    CHECK(fnv1a64("foobar") == 0x85944171f73967e8ull);

    // Pinned values: FNV-1a over the 8 little-endian seed bytes and the tag, then the finaliser.
    CHECK(subSeed(0, "") == 0x813f0174a2367c13ull);
    CHECK(subSeed(1, "furnishing") == 0xf1d3bc0a842a4899ull);
    CHECK(subSeed(1, "room") == 0x3722b4e99daf0450ull);
    CHECK(subSeed(7, "furnishing") == 0x05ee5c7d37de4df9ull);
    CHECK(subSeed(0xffffffffu, "walls") == 0x7538b6af59f91607ull);

    // Different tags and seeds give different streams.
    const std::array<std::string_view, 7> tags { "", "room", "walls", "floor", "ceiling", "furnishing",
                                                 "furnishing2" };
    std::set<uint64_t> seeds;
    for (uint64_t seed = 0; seed < 100; ++seed)
        for (const std::string_view tag : tags)
            seeds.insert(subSeed(seed, tag));
    CHECK(seeds.size() == 100u * tags.size());

    // Sub-streams do not reproduce the parent stream.
    SplitMix64 parent(1);
    SplitMix64 child(subSeed(1, "room"));
    CHECK(parent.next() != child.next());
}

// ------------------------------------------------------------------------------------ embedding
namespace
{
std::string readFile(const std::filesystem::path& path)
{
    std::ifstream stream(path, std::ios::binary);
    REQUIRE(stream.good());
    return { std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>() };
}

void checkEmbeddedSet(std::span<const nowave::embedded::EmbeddedFile> files, const std::filesystem::path& directory)
{
    for (std::size_t i = 0; i < files.size(); ++i)
    {
        INFO(files[i].name);
        if (i > 0)
            CHECK(files[i - 1].name < files[i].name);
        CHECK(nowave::embedded::asText(files[i]) == readFile(directory / std::string(files[i].name)));
        CHECK(files[i].bytes.data()[files[i].bytes.size()] == 0);
    }
}
} // namespace

TEST_CASE("Embedded generator data equals the files under core/resources", "[generator][embed]")
{
    const std::filesystem::path resources = NOWAVE_RESOURCE_DIR;

    const auto furniture = nowave::embedded::furniture_data::files();
    REQUIRE(furniture.size() == 2);
    CHECK(furniture[0].name == "catalog.json");
    CHECK(furniture[1].name == "styles.json");
    checkEmbeddedSet(furniture, resources / "furniture");
    CHECK(nowave::embedded::furniture_data::find("styles.json") == &furniture[1]);
    CHECK(nowave::embedded::furniture_data::find("missing.json") == nullptr);

    std::vector<std::string> onDisk;
    for (const auto& entry : std::filesystem::directory_iterator(resources / "scenes"))
        if (entry.is_regular_file() && entry.path().extension() == ".json")
            onDisk.push_back(entry.path().filename().string());
    std::sort(onDisk.begin(), onDisk.end());

    const auto scenes = nowave::embedded::builtin_scenes::files();
    REQUIRE(scenes.size() == onDisk.size());
    for (std::size_t i = 0; i < scenes.size(); ++i)
        CHECK(scenes[i].name == onDisk[i]);
    checkEmbeddedSet(scenes, resources / "scenes");
}
