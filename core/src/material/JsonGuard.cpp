#include "material/JsonGuard.h"

#include <cmath>
#include <cstdio>
#include <functional>
#include <set>
#include <utility>

namespace nowave::json_guard
{
namespace
{
constexpr std::string_view kByteOrderMark = "\xEF\xBB\xBF";

std::string formatNumber(double value)
{
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%.6g", value);
    return buffer;
}

std::string inQuotes(std::string_view text)
{
    std::string result;
    result.reserve(text.size() + 2);
    result += '"';
    result += text;
    result += '"';
    return result;
}

// Reads the document once without building it and remembers the first syntax error and the first
// duplicate key (with its JSON pointer). Linear in the document size: the callback parser of
// nlohmann searches the parent container after every closed object, which made documents with many
// small objects quadratic (R3-H1). The document itself is then built by the plain parser.
class DocumentScanner final : public nlohmann::json::json_sax_t
{
public:
    bool null() override { return elementDone(); }
    bool boolean(bool) override { return elementDone(); }
    bool number_integer(number_integer_t) override { return elementDone(); }
    bool number_unsigned(number_unsigned_t) override { return elementDone(); }
    bool number_float(number_float_t, const string_t&) override { return elementDone(); }
    bool string(string_t&) override { return elementDone(); }
    bool binary(binary_t&) override { return elementDone(); }
    bool start_object(std::size_t) override { return open(true); }
    bool key(string_t& key) override { return onKey(key); }
    bool end_object() override { return close(); }
    bool start_array(std::size_t) override { return open(false); }
    bool end_array() override { return close(); }

    bool parse_error(std::size_t, const std::string&, const nlohmann::json::exception& error) override
    {
        // Syntax errors, NaN/Infinity (not JSON) and numbers beyond the double range (406); the
        // same exception the plain parser would throw.
        parseError_ = error.what();
        return false;
    }

    const std::optional<std::string>& parseError() const noexcept { return parseError_; }
    const std::optional<std::string>& duplicate() const noexcept { return duplicate_; }

private:
    struct Frame
    {
        bool object = false;
        std::set<std::string, std::less<>> keys; // object: keys seen so far
        std::string key;                          // object: current key
        std::size_t index = 0;                    // array: index of the current element
    };

    // Frames are reused, so a document with many small containers does not allocate per container
    // (the depth is limited by scanDepth before this runs).
    bool open(bool object)
    {
        if (depth_ == frames_.size())
            frames_.emplace_back();
        Frame& frame = frames_[depth_++];
        frame.object = object;
        frame.keys.clear();
        frame.key.clear();
        frame.index = 0;
        return true;
    }

    bool close() noexcept
    {
        if (depth_ > 0)
            --depth_;
        return elementDone();
    }

    bool elementDone() noexcept
    {
        if (depth_ > 0 && !frames_[depth_ - 1].object)
            ++frames_[depth_ - 1].index;
        return true;
    }

    bool onKey(const std::string& key)
    {
        if (depth_ == 0)
            return true;
        Frame& top = frames_[depth_ - 1];
        if (!top.keys.insert(key).second && !duplicate_)
        {
            std::string pointer;
            for (std::size_t i = 0; i + 1 < depth_; ++i)
                pointer = frames_[i].object ? pointerChild(pointer, frames_[i].key)
                                            : pointerChild(pointer, frames_[i].index);
            duplicate_ = pointerChild(pointer, key);
        }
        top.key = key;
        return true;
    }

    std::vector<Frame> frames_;
    std::size_t depth_ = 0;
    std::optional<std::string> parseError_;
    std::optional<std::string> duplicate_;
};
} // namespace

std::optional<std::size_t> findInvalidUtf8(std::string_view text) noexcept
{
    const std::size_t size = text.size();
    std::size_t i = 0;
    while (i < size)
    {
        const auto lead = static_cast<unsigned char>(text[i]);
        if (lead < 0x80)
        {
            ++i;
            continue;
        }
        std::size_t length = 0;
        uint32_t codePoint = 0;
        uint32_t minimum = 0;
        if ((lead & 0xE0u) == 0xC0u)
        {
            length = 2;
            codePoint = lead & 0x1Fu;
            minimum = 0x80;
        }
        else if ((lead & 0xF0u) == 0xE0u)
        {
            length = 3;
            codePoint = lead & 0x0Fu;
            minimum = 0x800;
        }
        else if ((lead & 0xF8u) == 0xF0u)
        {
            length = 4;
            codePoint = lead & 0x07u;
            minimum = 0x10000;
        }
        else
        {
            return i; // continuation byte without lead, or 0xF8..0xFF
        }
        if (length > size - i)
            return i; // truncated sequence
        for (std::size_t k = 1; k < length; ++k)
        {
            const auto next = static_cast<unsigned char>(text[i + k]);
            if ((next & 0xC0u) != 0x80u)
                return i;
            codePoint = (codePoint << 6) | (next & 0x3Fu);
        }
        if (codePoint < minimum || codePoint > 0x10FFFFu || (codePoint >= 0xD800u && codePoint <= 0xDFFFu))
            return i; // overlong form, beyond Unicode or a surrogate
        i += length;
    }
    return std::nullopt;
}

std::size_t scanDepth(std::string_view text, std::size_t stopAbove) noexcept
{
    std::size_t depth = 0;
    std::size_t maximum = 0;
    bool inString = false;
    bool escaped = false;
    for (const char c : text)
    {
        if (inString)
        {
            if (escaped)
                escaped = false;
            else if (c == '\\')
                escaped = true;
            else if (c == '"')
                inString = false;
            continue;
        }
        switch (c)
        {
            case '"': inString = true; break;
            case '[':
            case '{':
                if (++depth > maximum)
                {
                    maximum = depth;
                    if (maximum > stopAbove)
                        return maximum;
                }
                break;
            case ']':
            case '}':
                if (depth > 0)
                    --depth;
                break;
            default: break;
        }
    }
    return maximum;
}

Result<nlohmann::json> parseGuarded(std::string_view text, const Limits& limits)
{
    using GuardResult = Result<nlohmann::json>;
    if (text.size() > limits.maxBytes)
        return GuardResult::failure(Diagnostic::error(
            "too_large", "",
            "the document has " + std::to_string(text.size()) + " bytes, the limit is " +
                std::to_string(limits.maxBytes)));

    if (const std::optional<std::size_t> offset = findInvalidUtf8(text))
        return GuardResult::failure(Diagnostic::error(
            "invalid_utf8", "", "invalid UTF-8 at byte " + std::to_string(*offset)));

    std::string_view body = text;
    if (body.starts_with(kByteOrderMark))
        body.remove_prefix(kByteOrderMark.size());
    if (body.starts_with(kByteOrderMark))
        return GuardResult::failure(Diagnostic::error("parse_error", "", "more than one byte order mark"));

    if (scanDepth(body, limits.maxDepth) > limits.maxDepth)
        return GuardResult::failure(Diagnostic::error(
            "too_deep", "",
            "arrays and objects are nested deeper than " + std::to_string(limits.maxDepth) + " levels"));

    // First pass: syntax and duplicate keys, linear and without building the document. A syntax
    // error is reported before a duplicate, as the parser stops at the first syntax error.
    DocumentScanner scanner;
    try
    {
        nlohmann::json::sax_parse(body.data(), body.data() + body.size(), &scanner,
                                  nlohmann::json::input_format_t::json, /*strict=*/true,
                                  /*ignore_comments=*/false);
    }
    catch (const nlohmann::json::exception& error)
    {
        return GuardResult::failure(Diagnostic::error("parse_error", "", error.what()));
    }
    if (scanner.parseError())
        return GuardResult::failure(Diagnostic::error("parse_error", "", *scanner.parseError()));
    if (scanner.duplicate())
        return GuardResult::failure(Diagnostic::error(
            "duplicate_key", *scanner.duplicate(), "duplicate key in an object"));

    // Second pass: build the document with the plain parser (no callback, linear).
    nlohmann::json document;
    try
    {
        document = nlohmann::json::parse(body.data(), body.data() + body.size(), /*cb=*/nullptr,
                                         /*allow_exceptions=*/true, /*ignore_comments=*/false);
    }
    catch (const nlohmann::json::exception& error)
    {
        return GuardResult::failure(Diagnostic::error("parse_error", "", error.what()));
    }

    GuardResult result;
    result.value = std::move(document);
    return result;
}

std::string pointerChild(std::string_view pointer, std::string_view key)
{
    std::string result(pointer);
    result.reserve(pointer.size() + key.size() + 1);
    result += '/';
    for (const char c : key)
    {
        if (c == '~')
            result += "~0";
        else if (c == '/')
            result += "~1";
        else
            result += c;
    }
    return result;
}

std::string pointerChild(std::string_view pointer, std::size_t index)
{
    std::string result(pointer);
    result += '/';
    result += std::to_string(index);
    return result;
}

const nlohmann::json* findMember(const nlohmann::json& object, std::string_view key) noexcept
{
    if (!object.is_object())
        return nullptr;
    const auto it = object.find(key);
    return it == object.end() ? nullptr : &*it;
}

const nlohmann::json* requireMember(const nlohmann::json& object, std::string_view pointer,
                                    std::string_view key, std::vector<Diagnostic>& diagnostics)
{
    const nlohmann::json* member = findMember(object, key);
    if (member == nullptr)
        diagnostics.push_back(Diagnostic::error("missing_field", pointerChild(pointer, key),
                                                "missing required field " + inQuotes(key)));
    return member;
}

bool requireObject(const nlohmann::json& value, std::string_view pointer,
                   std::vector<Diagnostic>& diagnostics)
{
    if (value.is_object())
        return true;
    diagnostics.push_back(Diagnostic::error("wrong_type", std::string(pointer), "expected an object"));
    return false;
}

bool requireArray(const nlohmann::json& value, std::string_view pointer, std::size_t maxItems,
                  std::vector<Diagnostic>& diagnostics)
{
    if (!value.is_array())
    {
        diagnostics.push_back(Diagnostic::error("wrong_type", std::string(pointer), "expected an array"));
        return false;
    }
    if (value.size() > maxItems)
    {
        diagnostics.push_back(Diagnostic::error(
            "too_many", std::string(pointer),
            std::to_string(value.size()) + " items, at most " + std::to_string(maxItems) + " allowed"));
        return false;
    }
    return true;
}

void warnUnknownKeys(const nlohmann::json& object, std::string_view pointer,
                     std::initializer_list<std::string_view> known,
                     std::vector<Diagnostic>& diagnostics)
{
    if (!object.is_object())
        return;
    for (auto it = object.begin(); it != object.end(); ++it)
    {
        const std::string& key = it.key();
        bool isKnown = false;
        for (const std::string_view name : known)
            isKnown = isKnown || name == key;
        if (!isKnown)
            diagnostics.push_back(Diagnostic::warning("unknown_key", pointerChild(pointer, key),
                                                      "unknown key " + inQuotes(key) + " (ignored)"));
    }
}

std::optional<double> readNumber(const nlohmann::json& value, std::string_view pointer,
                                 double min, double max, std::vector<Diagnostic>& diagnostics)
{
    if (!value.is_number())
    {
        diagnostics.push_back(Diagnostic::error("wrong_type", std::string(pointer), "expected a number"));
        return std::nullopt;
    }
    const double number = value.get<double>();
    if (!std::isfinite(number) || number < min || number > max)
    {
        diagnostics.push_back(Diagnostic::error(
            "out_of_range", std::string(pointer),
            formatNumber(number) + " is outside [" + formatNumber(min) + ", " + formatNumber(max) + "]"));
        return std::nullopt;
    }
    return number;
}

std::optional<int64_t> readInteger(const nlohmann::json& value, std::string_view pointer,
                                   int64_t min, int64_t max, std::vector<Diagnostic>& diagnostics)
{
    const auto outOfRange = [&](const std::string& shown)
    {
        diagnostics.push_back(Diagnostic::error(
            "out_of_range", std::string(pointer),
            shown + " is outside [" + std::to_string(min) + ", " + std::to_string(max) + "]"));
        return std::nullopt;
    };

    if (value.is_number_unsigned())
    {
        const uint64_t number = value.get<uint64_t>();
        if (max < 0 || number > static_cast<uint64_t>(max) ||
            (min > 0 && number < static_cast<uint64_t>(min)))
            return outOfRange(std::to_string(number));
        return static_cast<int64_t>(number);
    }
    if (value.is_number_integer())
    {
        const int64_t number = value.get<int64_t>();
        if (number < min || number > max)
            return outOfRange(std::to_string(number));
        return number;
    }
    if (value.is_number_float())
    {
        // Accept integral floats such as 4.0 (some writers emit them), nothing else.
        const double number = value.get<double>();
        if (std::isfinite(number) && std::floor(number) == number)
        {
            // Beyond 2^53 a double is no longer an exact integer (and the cast could overflow).
            constexpr double kExactLimit = 9007199254740992.0;
            if (std::fabs(number) > kExactLimit || number < static_cast<double>(min) ||
                number > static_cast<double>(max))
                return outOfRange(formatNumber(number));
            return static_cast<int64_t>(number);
        }
    }
    diagnostics.push_back(Diagnostic::error("wrong_type", std::string(pointer), "expected an integer"));
    return std::nullopt;
}

std::optional<bool> readBool(const nlohmann::json& value, std::string_view pointer,
                             std::vector<Diagnostic>& diagnostics)
{
    if (!value.is_boolean())
    {
        diagnostics.push_back(Diagnostic::error("wrong_type", std::string(pointer), "expected true or false"));
        return std::nullopt;
    }
    return value.get<bool>();
}

std::optional<std::string> readString(const nlohmann::json& value, std::string_view pointer,
                                      std::size_t minBytes, std::size_t maxBytes,
                                      std::vector<Diagnostic>& diagnostics)
{
    if (!value.is_string())
    {
        diagnostics.push_back(Diagnostic::error("wrong_type", std::string(pointer), "expected a string"));
        return std::nullopt;
    }
    const std::string& text = value.get_ref<const std::string&>();
    if (text.size() < minBytes)
    {
        diagnostics.push_back(Diagnostic::error(
            "too_short", std::string(pointer),
            "the string has " + std::to_string(text.size()) + " bytes, at least " +
                std::to_string(minBytes) + " required"));
        return std::nullopt;
    }
    if (text.size() > maxBytes)
    {
        diagnostics.push_back(Diagnostic::error(
            "too_long", std::string(pointer),
            "the string has " + std::to_string(text.size()) + " bytes, at most " +
                std::to_string(maxBytes) + " allowed"));
        return std::nullopt;
    }
    return text;
}

std::optional<BandValues> readBands(const nlohmann::json& value, std::string_view pointer,
                                    double min, double max, bool allowScalar,
                                    std::vector<Diagnostic>& diagnostics)
{
    if (allowScalar && value.is_number())
    {
        const std::optional<double> number = readNumber(value, pointer, min, max, diagnostics);
        if (!number)
            return std::nullopt;
        BandValues bands {};
        bands.fill(static_cast<float>(*number));
        return bands;
    }
    if (!value.is_array())
    {
        diagnostics.push_back(Diagnostic::error(
            "wrong_type", std::string(pointer),
            allowScalar ? "expected a number or an array of 6 numbers" : "expected an array of 6 numbers"));
        return std::nullopt;
    }
    if (value.size() != static_cast<std::size_t>(kBandCount))
    {
        diagnostics.push_back(Diagnostic::error(
            "wrong_count", std::string(pointer),
            "expected 6 values (125 Hz to 4 kHz), got " + std::to_string(value.size())));
        return std::nullopt;
    }
    BandValues bands {};
    bool valid = true;
    for (std::size_t band = 0; band < bands.size(); ++band)
    {
        const std::optional<double> number =
            readNumber(value[band], pointerChild(pointer, band), min, max, diagnostics);
        valid = valid && number.has_value();
        if (number)
            bands[band] = static_cast<float>(*number);
    }
    if (!valid)
        return std::nullopt;
    return bands;
}
} // namespace nowave::json_guard
