// [material][jsonguard] (phase-2 P2-01, plan 3.3): the JSON guard checks size, UTF-8 and nesting
// depth before nlohmann parses, rejects NaN/Infinity/overflow and duplicate keys, and its read
// helpers report errors with JSON pointers instead of throwing. Its parse time is linear in the
// document size, also for many small containers (P2-11, R3-H1).
// [material][embed]: the embedded material data (cmake/NoWaveEmbed.cmake) equals the files under
// core/resources byte for byte.
#include "material/JsonGuard.h"

#include "builtin_materials.h"
#include "material_tables.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace nowave;
namespace guard = nowave::json_guard;

namespace
{
const Diagnostic* findCode(const std::vector<Diagnostic>& diagnostics, std::string_view code)
{
    for (const Diagnostic& diagnostic : diagnostics)
        if (diagnostic.code == code)
            return &diagnostic;
    return nullptr;
}

/** Code of the single error of a failed parse ("" if the parse succeeded or gave other counts). */
std::string failureCode(const Result<nlohmann::json>& result)
{
    if (result.value || result.diagnostics.size() != 1)
        return {};
    return result.diagnostics.front().code;
}

/** {"k":"aaa..."} with exactly `bytes` bytes (bytes >= 8). */
std::string objectOfSize(std::size_t bytes)
{
    return "{\"k\":\"" + std::string(bytes - 8, 'a') + "\"}";
}

/** `depth` nested arrays: [[[...]]]. */
std::string nestedArrays(std::size_t depth)
{
    return std::string(depth, '[') + std::string(depth, ']');
}

guard::Limits limits(std::size_t maxBytes, std::size_t maxDepth = guard::kDefaultMaxDepth)
{
    guard::Limits result;
    result.maxBytes = maxBytes;
    result.maxDepth = maxDepth;
    return result;
}

// Generous upper bound for one parse of a document at the size limit (R3-H1: the callback parser
// took about 17 s for 256 KiB of empty objects and hours for 4 MiB; the linear parse takes
// milliseconds), so a slow or busy machine stays green while a quadratic parse fails.
#ifdef NDEBUG
constexpr double kParseSecondsLimit = 2.0;
#else
constexpr double kParseSecondsLimit = 20.0;
#endif

/** `open` + `item` + ("," + `item`)... + spaces + `close`, exactly `bytes` bytes. */
std::string repeatedToSize(std::size_t bytes, std::string_view open, std::string_view item, std::string_view close)
{
    std::string text(open);
    text += item;
    while (text.size() + 1 + item.size() + close.size() <= bytes)
    {
        text += ',';
        text += item;
    }
    text.append(bytes - text.size() - close.size(), ' ');
    text += close;
    return text;
}

/** "[{},{},...,{"a":1,"a":2}]" of at most `bytes` bytes; `index` receives the index of the last item. */
std::string duplicateAfterManyObjects(std::size_t bytes, std::size_t& index)
{
    constexpr std::string_view kLast = R"({"a":1,"a":2})";
    index = (bytes - 2 - kLast.size()) / 3;
    std::string text = "[";
    for (std::size_t i = 0; i < index; ++i)
        text += "{},";
    text += kLast;
    text += ']';
    return text;
}

/** Seconds of one guarded parse. */
double secondsToParse(std::string_view text, const guard::Limits& limits, Result<nlohmann::json>& result)
{
    const auto start = std::chrono::steady_clock::now();
    result = guard::parseGuarded(text, limits);
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

/** Parses the documents at `limits` and checks code, pointer and time of each. */
void checkLinearParses(const guard::Limits& limits)
{
    struct TimedCase
    {
        const char* label;
        std::string text;
        const char* code; // "" = accepted
        std::string pointer;
    };
    const std::size_t bytes = limits.maxBytes;
    std::size_t duplicateIndex = 0;
    std::string duplicate = duplicateAfterManyObjects(bytes, duplicateIndex);
    std::string unclosed = repeatedToSize(bytes, "[", "{}", " ");
    const std::vector<TimedCase> cases {
        { "empty objects in an array", repeatedToSize(bytes, "[", "{}", "]"), "", "" },
        { "empty arrays in an array", repeatedToSize(bytes, "[", "[]", "]"), "", "" },
        { "empty objects under a key", repeatedToSize(bytes, R"({"zz":[)", "{}", "]}"), "", "" },
        { "small objects in an array", repeatedToSize(bytes, "[", R"({"k":0})", "]"), "", "" },
        { "a duplicate key after many objects", std::move(duplicate), "duplicate_key",
          "/" + std::to_string(duplicateIndex) + "/a" },
        { "a syntax error after many objects", std::move(unclosed), "parse_error", "" },
    };
    for (const TimedCase& timed : cases)
    {
        INFO(timed.label << " (" << timed.text.size() << " bytes)");
        REQUIRE(timed.text.size() <= bytes);
        Result<nlohmann::json> result;
        const double seconds = secondsToParse(timed.text, limits, result);
        INFO("seconds: " << seconds);
        CHECK(seconds < kParseSecondsLimit);
        if (std::string_view(timed.code).empty())
        {
            CHECK(timed.text.size() == bytes);
            REQUIRE(result.ok());
            CHECK(result.diagnostics.empty());
        }
        else
        {
            REQUIRE(failureCode(result) == timed.code);
            CHECK(result.diagnostics.front().path == timed.pointer);
        }
    }
}

nlohmann::json parseOrFail(std::string_view text)
{
    Result<nlohmann::json> result = guard::parseGuarded(text, guard::Limits {});
    REQUIRE(result.ok());
    return std::move(*result.value);
}

// A small enum for readEnum (the material enums are stubs until P2-02).
enum class Color
{
    Red,
    Green
};

std::optional<Color> colorFromKey(std::string_view key) noexcept
{
    if (key == "red")
        return Color::Red;
    if (key == "green")
        return Color::Green;
    return std::nullopt;
}
} // namespace

TEST_CASE("JsonGuard: a document exactly at the size limit passes, one byte more fails",
          "[material][jsonguard]")
{
    CHECK(guard::Limits {}.maxBytes == kMaterialJsonMaxBytes);
    CHECK(guard::Limits {}.maxDepth == 64);

    const std::string atLimit = objectOfSize(100);
    REQUIRE(atLimit.size() == 100);
    CHECK(guard::parseGuarded(atLimit, limits(100)).ok());

    const Result<nlohmann::json> over = guard::parseGuarded(objectOfSize(101), limits(100));
    CHECK_FALSE(over.ok());
    CHECK(failureCode(over) == "too_large");
    CHECK(over.diagnostics.front().path.empty());

    // The material limit itself (256 KiB).
    CHECK(guard::parseGuarded(objectOfSize(kMaterialJsonMaxBytes), guard::Limits {}).ok());
    CHECK(failureCode(guard::parseGuarded(objectOfSize(kMaterialJsonMaxBytes + 1), guard::Limits {})) ==
          "too_large");

    // The raw input counts, a byte order mark included.
    const std::string withBom = "\xEF\xBB\xBF" + objectOfSize(98);
    REQUIRE(withBom.size() == 101);
    CHECK(failureCode(guard::parseGuarded(withBom, limits(100))) == "too_large");
    CHECK(guard::parseGuarded(withBom, limits(101)).ok());
}

TEST_CASE("JsonGuard: nesting depth 64 passes, 65 fails before nlohmann parses",
          "[material][jsonguard]")
{
    CHECK(guard::parseGuarded(nestedArrays(64), guard::Limits {}).ok());

    const Result<nlohmann::json> deep = guard::parseGuarded(nestedArrays(65), guard::Limits {});
    CHECK_FALSE(deep.ok());
    CHECK(failureCode(deep) == "too_deep");

    // Objects count like arrays.
    std::string objects;
    for (int level = 0; level < 65; ++level)
        objects += "{\"a\":";
    objects += "1" + std::string(65, '}');
    CHECK(failureCode(guard::parseGuarded(objects, guard::Limits {})) == "too_deep");

    // Proof that the scan runs first: this text is also a syntax error (nlohmann would report
    // "parse_error"), but the guard stops at the depth.
    CHECK(failureCode(guard::parseGuarded(std::string(65, '[') + "x", guard::Limits {})) == "too_deep");
    CHECK(failureCode(guard::parseGuarded(std::string(200000, '['), guard::Limits {})) == "too_deep");
    CHECK(guard::scanDepth(std::string(200000, '['), 64) == 65); // stops right above the limit

    // Brackets inside strings, also after escaped quotes, do not count.
    CHECK(guard::parseGuarded("[\"" + std::string(100, '[') + "\"]", guard::Limits {}).ok());
    CHECK(guard::parseGuarded("[\"\\\"" + std::string(100, '{') + "\\\\\"]", guard::Limits {}).ok());
    CHECK(guard::scanDepth("[\"]]]\",[[1]]]", 64) == 3);

    // A custom limit.
    CHECK(guard::parseGuarded(nestedArrays(3), limits(1024, 3)).ok());
    CHECK(failureCode(guard::parseGuarded(nestedArrays(4), limits(1024, 3))) == "too_deep");
}

TEST_CASE("JsonGuard: duplicate keys fail with the JSON pointer of the duplicate", "[material][jsonguard]")
{
    const Result<nlohmann::json> level1 = guard::parseGuarded(R"({"a":1,"b":2,"a":3})", guard::Limits {});
    CHECK_FALSE(level1.ok());
    REQUIRE(failureCode(level1) == "duplicate_key");
    CHECK(level1.diagnostics.front().path == "/a");

    const Result<nlohmann::json> level3 =
        guard::parseGuarded(R"({"x":{"z":0,"y":{"k":1,"j":[1,2],"k":2}}})", guard::Limits {});
    REQUIRE(failureCode(level3) == "duplicate_key");
    CHECK(level3.diagnostics.front().path == "/x/y/k");

    const Result<nlohmann::json> inArray =
        guard::parseGuarded(R"({"list":[{"id":1},[3,{"q":0}],{"id":2,"id":3}]})", guard::Limits {});
    REQUIRE(failureCode(inArray) == "duplicate_key");
    CHECK(inArray.diagnostics.front().path == "/list/2/id");

    // RFC 6901 escaping of "/" and "~".
    const Result<nlohmann::json> escaped = guard::parseGuarded(R"({"a/b":{"~":1,"~":2}})", guard::Limits {});
    REQUIRE(failureCode(escaped) == "duplicate_key");
    CHECK(escaped.diagnostics.front().path == "/a~1b/~0");

    // The same key in different objects is fine.
    CHECK(guard::parseGuarded(R"({"a":{"k":1},"b":{"k":2},"c":[{"k":1},{"k":2}]})", guard::Limits {}).ok());

    // A syntax error after a duplicate wins (the parser stops at it), the document is not built.
    CHECK(failureCode(guard::parseGuarded(R"({"a":1,"a":2)", guard::Limits {})) == "parse_error");
    CHECK(failureCode(guard::parseGuarded(R"({"a":1,"a":2} x)", guard::Limits {})) == "parse_error");
    CHECK(failureCode(guard::parseGuarded(R"({"a":[{"b":1,"b":2}],"c":NaN})", guard::Limits {})) == "parse_error");
}

TEST_CASE("JsonGuard: NaN, Infinity and numbers beyond double fail", "[material][jsonguard]")
{
    for (const char* text : { R"({"v":NaN})", R"({"v":Infinity})", R"({"v":-Infinity})", R"({"v":1e999})",
                              R"({"v":-1e999})", R"([1e400])" })
    {
        INFO(text);
        const Result<nlohmann::json> result = guard::parseGuarded(text, guard::Limits {});
        CHECK_FALSE(result.ok());
        CHECK(failureCode(result) == "parse_error");
    }
    CHECK(guard::parseGuarded("[1e308,-1e308,5e-324]", guard::Limits {}).ok());
}

TEST_CASE("JsonGuard: invalid UTF-8 fails, a byte order mark is skipped", "[material][jsonguard]")
{
    const Result<nlohmann::json> bom = guard::parseGuarded("\xEF\xBB\xBF{\"a\":1}", guard::Limits {});
    REQUIRE(bom.ok());
    CHECK(bom.value->at("a").get<int>() == 1);
    CHECK(failureCode(guard::parseGuarded("\xEF\xBB\xBF\xEF\xBB\xBF{}", guard::Limits {})) == "parse_error");

    const Result<nlohmann::json> invalid = guard::parseGuarded("{\"a\":\"\xC3\x28\"}", guard::Limits {});
    REQUIRE(failureCode(invalid) == "invalid_utf8");
    CHECK(invalid.diagnostics.front().message.find("byte 6") != std::string::npos);

    // Offsets of the first invalid sequence.
    CHECK(guard::findInvalidUtf8("ab\xC3") == std::optional<std::size_t> { 2 });       // truncated
    CHECK(guard::findInvalidUtf8("\x80") == std::optional<std::size_t> { 0 });         // lone continuation
    CHECK(guard::findInvalidUtf8("a\xC0\xAF") == std::optional<std::size_t> { 1 });    // overlong "/"
    CHECK(guard::findInvalidUtf8("\xE0\x80\xAF") == std::optional<std::size_t> { 0 }); // overlong, 3 bytes
    CHECK(guard::findInvalidUtf8("\xED\xA0\x80") == std::optional<std::size_t> { 0 }); // surrogate U+D800
    CHECK(guard::findInvalidUtf8("\xF4\x90\x80\x80") == std::optional<std::size_t> { 0 }); // > U+10FFFF
    CHECK(guard::findInvalidUtf8("\xF8\x88\x80\x80\x80") == std::optional<std::size_t> { 0 });
    CHECK(guard::findInvalidUtf8("ok \xE2\x82") == std::optional<std::size_t> { 3 });

    // Valid: 2, 3 and 4 byte sequences up to U+10FFFF.
    CHECK_FALSE(guard::findInvalidUtf8("\xC3\xA4 \xE2\x82\xAC \xF0\x9F\x98\x80 \xF4\x8F\xBF\xBF \xEE\x80\x80"));
    CHECK(guard::parseGuarded("{\"name\":\"K\xC3\xA4se \xE2\x82\xAC\"}", guard::Limits {}).ok());

    // A lone surrogate escape would decode to invalid UTF-8; nlohmann rejects it.
    CHECK(failureCode(guard::parseGuarded(R"(["\ud800"])", guard::Limits {})) == "parse_error");
}

TEST_CASE("JsonGuard: malformed documents fail without throwing", "[material][jsonguard]")
{
    for (const char* text : { "", " ", "{", "[1,]", "{\"a\" 1}", "nul", "\"open", "{} {}", "/* c */ {}",
                              "// c\n{}", "{\"a\":1,}", "[01]", "{'a':1}" })
    {
        INFO(text);
        Result<nlohmann::json> result;
        CHECK_NOTHROW(result = guard::parseGuarded(text, guard::Limits {}));
        CHECK(failureCode(result) == "parse_error");
    }
}

TEST_CASE("JsonGuard: many small containers at the 256 KiB limit parse in linear time", "[material][jsonguard]")
{
    checkLinearParses(guard::Limits {});

    // The documents are complete: every item is there.
    const Result<nlohmann::json> objects =
        guard::parseGuarded(repeatedToSize(kMaterialJsonMaxBytes, "[", "{}", "]"), guard::Limits {});
    REQUIRE(objects.ok());
    CHECK(objects.value->size() == (kMaterialJsonMaxBytes - 1) / 3);
    CHECK(objects.value->back().is_object());
}

TEST_CASE("JsonGuard: many small containers at a 4 MiB limit (scene files) parse in linear time",
          "[material][jsonguard]")
{
    checkLinearParses(limits(std::size_t { 4 } << 20));
}

TEST_CASE("JsonGuard: JSON pointers escape '~' and '/'", "[material][jsonguard]")
{
    CHECK(guard::pointerChild("", "a") == "/a");
    CHECK(guard::pointerChild("/x", "a/b~c") == "/x/a~1b~0c");
    CHECK(guard::pointerChild("", "") == "/");
    CHECK(guard::pointerChild("/list", std::size_t { 3 }) == "/list/3");
}

TEST_CASE("JsonGuard: read helpers report type, range and length errors with the pointer",
          "[material][jsonguard]")
{
    const nlohmann::json doc = parseOrFail(R"({
        "n": 0.5, "neg": -1, "i": 3, "f": 4.0, "u": 18446744073709551615, "b": true, "s": "abc",
        "bands": [0, 0.1, 0.2, 0.3, 0.4, 0.5], "scalar": 0.25, "short": [1, 2],
        "high": [0, 0, 0, 0, 0, 2], "color": "green", "obj": {"a": 1}, "arr": [1, 2, 3]
    })");
    const auto member = [&doc](std::string_view key) -> const nlohmann::json&
    {
        const nlohmann::json* value = guard::findMember(doc, key);
        REQUIRE(value != nullptr);
        return *value;
    };

    SECTION("numbers")
    {
        std::vector<Diagnostic> d;
        CHECK(guard::readNumber(member("n"), "/n", 0.0, 1.0, d) == 0.5);
        CHECK(guard::readNumber(member("i"), "/i", 0.0, 10.0, d) == 3.0);
        CHECK(d.empty());
        CHECK_FALSE(guard::readNumber(member("neg"), "/neg", 0.0, 1.0, d));
        CHECK_FALSE(guard::readNumber(member("s"), "/s", 0.0, 1.0, d));
        CHECK_FALSE(guard::readNumber(member("b"), "/b", 0.0, 1.0, d));
        REQUIRE(d.size() == 3);
        CHECK(d[0].code == "out_of_range");
        CHECK(d[0].path == "/neg");
        CHECK(d[1].code == "wrong_type");
        CHECK(d[1].path == "/s");
        CHECK(d[2].code == "wrong_type");
        CHECK(hasErrors(d));
    }

    SECTION("integers")
    {
        std::vector<Diagnostic> d;
        CHECK(guard::readInteger(member("i"), "/i", 0, 10, d) == 3);
        CHECK(guard::readInteger(member("f"), "/f", 0, 10, d) == 4); // integral float
        CHECK(guard::readInteger(member("neg"), "/neg", -5, 5, d) == -1);
        CHECK(d.empty());
        CHECK_FALSE(guard::readInteger(member("n"), "/n", 0, 10, d));
        CHECK_FALSE(guard::readInteger(member("i"), "/i", 4, 10, d));
        CHECK_FALSE(guard::readInteger(member("u"), "/u", 0, INT64_MAX, d));
        CHECK_FALSE(guard::readInteger(member("neg"), "/neg", 0, 10, d));
        REQUIRE(d.size() == 4);
        CHECK(d[0].code == "wrong_type");
        CHECK(d[1].code == "out_of_range");
        CHECK(d[2].code == "out_of_range");
        CHECK(d[2].path == "/u");
        CHECK(d[3].code == "out_of_range");
    }

    SECTION("booleans and strings")
    {
        std::vector<Diagnostic> d;
        CHECK(guard::readBool(member("b"), "/b", d) == true);
        CHECK(guard::readString(member("s"), "/s", 1, 3, d) == "abc");
        CHECK(d.empty());
        CHECK_FALSE(guard::readBool(member("s"), "/s", d));
        CHECK_FALSE(guard::readString(member("s"), "/s", 1, 2, d));
        CHECK_FALSE(guard::readString(member("s"), "/s", 4, 10, d));
        CHECK_FALSE(guard::readString(member("n"), "/n", 0, 10, d));
        REQUIRE(d.size() == 4);
        CHECK(d[0].code == "wrong_type");
        CHECK(d[1].code == "too_long");
        CHECK(d[2].code == "too_short");
        CHECK(d[3].code == "wrong_type");
        CHECK(d[3].path == "/n");
    }

    SECTION("bands")
    {
        std::vector<Diagnostic> d;
        const std::optional<BandValues> bands = guard::readBands(member("bands"), "/bands", 0.0, 1.0, false, d);
        REQUIRE(bands);
        CHECK((*bands)[5] == 0.5f);
        const std::optional<BandValues> scalar = guard::readBands(member("scalar"), "/scalar", 0.0, 1.0, true, d);
        REQUIRE(scalar);
        CHECK(std::all_of(scalar->begin(), scalar->end(), [](float v) { return v == 0.25f; }));
        CHECK(d.empty());

        CHECK_FALSE(guard::readBands(member("scalar"), "/scalar", 0.0, 1.0, false, d));
        CHECK_FALSE(guard::readBands(member("short"), "/short", 0.0, 1.0, true, d));
        CHECK_FALSE(guard::readBands(member("high"), "/high", 0.0, 1.0, false, d));
        REQUIRE(d.size() == 3);
        CHECK(d[0].code == "wrong_type");
        CHECK(d[1].code == "wrong_count");
        CHECK(d[2].code == "out_of_range");
        CHECK(d[2].path == "/high/5");
    }

    SECTION("enums")
    {
        std::vector<Diagnostic> d;
        CHECK(guard::readEnum(member("color"), "/color", &colorFromKey, d) == Color::Green);
        CHECK(d.empty());
        CHECK_FALSE(guard::readEnum(member("s"), "/s", &colorFromKey, d));
        CHECK_FALSE(guard::readEnum(member("n"), "/n", &colorFromKey, d));
        REQUIRE(d.size() == 2);
        CHECK(d[0].code == "unknown_value");
        CHECK(d[0].path == "/s");
        CHECK(d[1].code == "wrong_type");
    }

    SECTION("objects, arrays and unknown keys")
    {
        std::vector<Diagnostic> d;
        CHECK(guard::requireObject(member("obj"), "/obj", d));
        CHECK(guard::requireArray(member("arr"), "/arr", 3, d));
        CHECK(guard::requireMember(member("obj"), "/obj", "a", d) != nullptr);
        CHECK(d.empty());

        CHECK_FALSE(guard::requireObject(member("arr"), "/arr", d));
        CHECK_FALSE(guard::requireArray(member("obj"), "/obj", 3, d));
        CHECK_FALSE(guard::requireArray(member("arr"), "/arr", 2, d));
        CHECK(guard::requireMember(member("obj"), "/obj", "x", d) == nullptr);
        CHECK(guard::findMember(member("arr"), "a") == nullptr);
        REQUIRE(d.size() == 4);
        CHECK(d[0].code == "wrong_type");
        CHECK(d[1].code == "wrong_type");
        CHECK(d[2].code == "too_many");
        CHECK(d[3].code == "missing_field");
        CHECK(d[3].path == "/obj/x");

        std::vector<Diagnostic> warnings;
        const nlohmann::json object = parseOrFail(R"({"a":1,"b":2,"c/d":3})");
        guard::warnUnknownKeys(object, "/root", { "a" }, warnings);
        REQUIRE(warnings.size() == 2);
        CHECK_FALSE(hasErrors(warnings));
        CHECK(warnings[0].severity == Diagnostic::Severity::Warning);
        CHECK(warnings[0].code == "unknown_key");
        CHECK(warnings[0].path == "/root/b");
        CHECK(warnings[1].path == "/root/c~1d");
        REQUIRE(findCode(warnings, "unknown_key") != nullptr);
    }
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

void checkEmbeddedSet(std::span<const embedded::EmbeddedFile> files, const std::filesystem::path& directory)
{
    for (std::size_t i = 0; i < files.size(); ++i)
    {
        INFO(files[i].name);
        if (i > 0)
            CHECK(files[i - 1].name < files[i].name); // sorted, unique
        CHECK(embedded::asText(files[i]) == readFile(directory / std::string(files[i].name)));
        CHECK(files[i].bytes.data()[files[i].bytes.size()] == 0); // NUL after the data
    }
}
} // namespace

TEST_CASE("Embedded material data equals the files under core/resources", "[material][embed]")
{
    const std::filesystem::path resources = NOWAVE_RESOURCE_DIR;

    const std::span<const embedded::EmbeddedFile> tables = embedded::material_tables::files();
    REQUIRE(tables.size() == 2);
    CHECK(tables[0].name == "material-classes.json");
    CHECK(tables[1].name == "material-references.json");
    checkEmbeddedSet(tables, resources);
    CHECK(embedded::material_tables::find("material-references.json") == &tables[1]);
    CHECK(embedded::material_tables::find("material-references") == nullptr);
    CHECK(embedded::material_tables::find("") == nullptr);

    // Every *.json under materials/ is embedded (the glob is re-evaluated at build time).
    std::vector<std::string> onDisk;
    for (const auto& entry : std::filesystem::directory_iterator(resources / "materials"))
        if (entry.is_regular_file() && entry.path().extension() == ".json")
            onDisk.push_back(entry.path().filename().string());
    std::sort(onDisk.begin(), onDisk.end());

    const std::span<const embedded::EmbeddedFile> materials = embedded::builtin_materials::files();
    REQUIRE(materials.size() == onDisk.size());
    for (std::size_t i = 0; i < materials.size(); ++i)
        CHECK(materials[i].name == onDisk[i]);
    checkEmbeddedSet(materials, resources / "materials");
}
