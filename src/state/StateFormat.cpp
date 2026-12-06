#include "state/StateFormat.h"

#include <nowave/generator/GeneratorLimits.h>
#include <nowave/version.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <set>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace nowave::state
{
namespace
{
constexpr std::uint32_t kXmlMagic = 0x21324356; // juce::AudioProcessor::copyXmlToBinary
constexpr std::size_t kHeaderBytes = 8;         // magic, text length
constexpr int kMaxWarnings = 32;
constexpr std::size_t kMaxNumberChars = 64;
constexpr std::size_t kMaxVersionBytes = 64;

const char* const kRootTag = "NOWAVE_STATE";
const char* const kParamTag = "PARAM";
const char* const kRoomSettingsTag = "RoomAudioSettings";
const char* const kRoomEntryTag = "Room";
const char* const kRoomTag = "ROOM";

const juce::Identifier kStateFormatAttribute { "stateFormat" };
const juce::Identifier kVersionAttribute { "nowaveVersion" };
const juce::Identifier kDeviceAttribute { "gpuDevice" };
const juce::Identifier kLegacyRoomTypeAttribute { "roomSourceType" };
const juce::Identifier kLegacyRoomIdAttribute { "roomIdentifier" };
const juce::Identifier kIdAttribute { "id" };
const juce::Identifier kValueAttribute { "value" };
const juce::Identifier kRoomKeyAttribute { "roomKey" };
const juce::Identifier kTypeAttribute { "type" };
const juce::Identifier kEditorWidthAttribute { "editorWidth" };
const juce::Identifier kEditorHeightAttribute { "editorHeight" };

/** Collects warnings; stops after kMaxWarnings so a hostile blob cannot flood the log. */
class Warnings
{
public:
    explicit Warnings(juce::StringArray& target) : out(target) {}

    void add(const juce::String& text)
    {
        if (out.size() < kMaxWarnings)
            out.add(text);
        else if (out.size() == kMaxWarnings)
            out.add("Further warnings omitted.");
    }

private:
    juce::StringArray& out;
};

std::uint32_t readLittleEndian32(const unsigned char* p) noexcept
{
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8)
           | (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

void writeLittleEndian32(void* destination, std::uint32_t value) noexcept
{
    auto* p = static_cast<unsigned char*>(destination);
    for (int i = 0; i < 4; ++i)
        p[i] = static_cast<unsigned char>((value >> (8 * i)) & 0xFFu);
}

/** Strict UTF-8 (no overlong forms, no surrogates, at most U+10FFFF) without NUL. */
bool isValidUtf8(std::string_view text) noexcept
{
    const auto* p = reinterpret_cast<const unsigned char*>(text.data());
    const auto* const end = p + text.size();
    while (p < end)
    {
        const unsigned lead = *p;
        if (lead < 0x80)
        {
            if (lead == 0)
                return false;
            ++p;
            continue;
        }
        int extra = 0;
        std::uint32_t codePoint = 0;
        if (lead >= 0xC2 && lead <= 0xDF)
        {
            extra = 1;
            codePoint = lead & 0x1Fu;
        }
        else if (lead >= 0xE0 && lead <= 0xEF)
        {
            extra = 2;
            codePoint = lead & 0x0Fu;
        }
        else if (lead >= 0xF0 && lead <= 0xF4)
        {
            extra = 3;
            codePoint = lead & 0x07u;
        }
        else
            return false;
        if (end - p <= extra)
            return false;
        for (int k = 1; k <= extra; ++k)
        {
            const unsigned next = p[k];
            if ((next & 0xC0u) != 0x80u)
                return false;
            codePoint = (codePoint << 6) | (next & 0x3Fu);
        }
        if ((extra == 2 && (codePoint < 0x800 || (codePoint >= 0xD800 && codePoint <= 0xDFFF)))
            || (extra == 3 && (codePoint < 0x10000 || codePoint > 0x10FFFF)))
            return false;
        p += extra + 1;
    }
    return true;
}

bool isNameChar(char c) noexcept
{
    // The ASCII identifier characters of juce::XmlDocument; other bytes never form a name here.
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-'
           || c == ':' || c == '.';
}

bool isValidName(const juce::String& name)
{
    const auto bytes = name.getNumBytesAsUTF8();
    if (bytes == 0 || bytes > kStateMaxNameBytes)
        return false;
    for (const char* p = name.toRawUTF8(); *p != 0; ++p)
        if (!isNameChar(*p))
            return false;
    return true;
}

/**
 * Linear scan of the XML text before juce::XmlDocument parses it. It accepts a strict subset of
 * what JUCE's parser reads the same way (prolog with comments and processing instructions, one
 * root element, ASCII names, quoted attributes, the five predefined entities and character
 * references, comments, CDATA) and rejects everything else, in particular DTDs (entity expansion)
 * and nesting beyond kStateMaxDepth (JUCE parses recursively, so depth would overflow the stack).
 */
class XmlScanner
{
public:
    explicit XmlScanner(std::string_view xmlText) : text(xmlText) { open.reserve(kStateMaxDepth); }

    /** Empty if the text is acceptable, otherwise the reason. */
    juce::String scan()
    {
        if (startsWith(0, "\xEF\xBB\xBF"))
            return "byte order mark";
        while (pos < text.size())
        {
            const char c = text[pos];
            if (c != '<')
            {
                if (open.empty())
                {
                    if (!isSpace(c))
                        return "text outside the root element";
                    ++pos;
                }
                else if (c == '&')
                {
                    if (auto why = entity(); why.isNotEmpty())
                        return why;
                }
                else
                    ++pos;
                continue;
            }
            if (startsWith(pos, "<!--"))
            {
                if (rootDone)
                    return "content after the root element";
                if (!skipPast("-->", pos + 4))
                    return "unterminated comment";
                continue;
            }
            if (startsWith(pos, "<?"))
            {
                if (rootDone)
                    return "content after the root element";
                if (!skipPast("?>", pos + 2))
                    return "unterminated processing instruction";
                continue;
            }
            if (startsWith(pos, "<![CDATA["))
            {
                if (open.empty())
                    return "CDATA outside the root element";
                if (!skipPast("]]>", pos + 9))
                    return "unterminated CDATA section";
                continue;
            }
            if (startsWith(pos, "<!"))
                return "document type declaration (not allowed)";
            if (startsWith(pos, "</"))
            {
                if (auto why = endTag(); why.isNotEmpty())
                    return why;
                continue;
            }
            if (rootDone)
                return "a second root element";
            if (auto why = startTag(); why.isNotEmpty())
                return why;
        }
        if (!open.empty())
            return "unterminated element";
        if (!rootDone)
            return "no root element";
        return {};
    }

private:
    static bool isSpace(char c) noexcept { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

    bool startsWith(std::size_t at, std::string_view prefix) const noexcept
    {
        return at <= text.size() && text.size() - at >= prefix.size() && text.compare(at, prefix.size(), prefix) == 0;
    }

    void skipSpace() noexcept
    {
        while (pos < text.size() && isSpace(text[pos]))
            ++pos;
    }

    bool skipPast(std::string_view terminator, std::size_t from) noexcept
    {
        const auto found = text.find(terminator, from);
        if (found == std::string_view::npos)
            return false;
        pos = found + terminator.size();
        return true;
    }

    std::string_view name() noexcept
    {
        const auto start = pos;
        while (pos < text.size() && isNameChar(text[pos]))
            ++pos;
        if (pos - start > kStateMaxNameBytes)
            return {};
        return text.substr(start, pos - start);
    }

    /** At '&': one of the five predefined entities or a character reference U+1..U+10FFFF. */
    juce::String entity()
    {
        const auto start = pos + 1;
        const auto limit = std::min(text.size(), start + 10);
        auto end = start;
        while (end < limit && text[end] != ';')
            ++end;
        if (end >= limit)
            return "unknown entity";
        const auto body = text.substr(start, end - start);
        if (body != "amp" && body != "lt" && body != "gt" && body != "quot" && body != "apos")
        {
            if (body.size() < 2 || body[0] != '#')
                return "unknown entity";
            const bool hex = body[1] == 'x' || body[1] == 'X';
            const auto digits = body.substr(hex ? 2 : 1);
            if (digits.empty() || digits.size() > (hex ? 6u : 7u))
                return "invalid character reference";
            std::uint32_t value = 0;
            for (const char d : digits)
            {
                std::uint32_t digit = 0;
                if (d >= '0' && d <= '9')
                    digit = static_cast<std::uint32_t>(d - '0');
                else if (hex && d >= 'a' && d <= 'f')
                    digit = static_cast<std::uint32_t>(d - 'a' + 10);
                else if (hex && d >= 'A' && d <= 'F')
                    digit = static_cast<std::uint32_t>(d - 'A' + 10);
                else
                    return "invalid character reference";
                value = value * (hex ? 16u : 10u) + digit;
            }
            if (value == 0 || value > 0x10FFFF || (value >= 0xD800 && value <= 0xDFFF))
                return "invalid character reference";
        }
        pos = end + 1;
        return {};
    }

    juce::String startTag()
    {
        ++pos; // '<'
        const auto tag = name();
        if (tag.empty())
            return "invalid element name";
        if (++elements > kStateMaxElements)
            return "too many elements";
        if (open.size() + 1 > static_cast<std::size_t>(kStateMaxDepth))
            return "elements nested too deeply";
        std::size_t attributes = 0;
        for (;;)
        {
            skipSpace();
            if (pos >= text.size())
                return "unterminated start tag";
            if (text[pos] == '/')
            {
                if (!startsWith(pos, "/>"))
                    return "malformed start tag";
                pos += 2;
                rootDone = rootDone || open.empty();
                return {};
            }
            if (text[pos] == '>')
            {
                ++pos;
                open.push_back(tag);
                return {};
            }
            const auto attribute = name();
            if (attribute.empty())
                return "malformed start tag";
            if (++attributes > kStateMaxAttributesPerElement)
                return "too many attributes on one element";
            const auto [entry, inserted] = attributeNames.try_emplace(attribute, elements);
            if (inserted)
            {
                if (attributeNames.size() > kStateMaxAttributeNames)
                    return "too many distinct attribute names";
            }
            else
            {
                if (entry->second == elements)
                    return "duplicate attribute";
                entry->second = elements;
            }
            skipSpace();
            if (pos >= text.size() || text[pos] != '=')
                return "malformed attribute";
            ++pos;
            skipSpace();
            if (pos >= text.size() || (text[pos] != '"' && text[pos] != '\''))
                return "malformed attribute";
            const char quote = text[pos++];
            for (;;)
            {
                if (pos >= text.size())
                    return "unterminated attribute value";
                const char c = text[pos];
                if (c == quote)
                {
                    ++pos;
                    break;
                }
                if (c == '&')
                {
                    if (auto why = entity(); why.isNotEmpty())
                        return why;
                    continue;
                }
                ++pos;
            }
        }
    }

    juce::String endTag()
    {
        pos += 2; // "</"
        if (open.empty())
            return "end tag without start tag";
        const auto tag = name();
        if (tag.empty() || tag != open.back())
            return "mismatched end tag";
        skipSpace();
        if (pos >= text.size() || text[pos] != '>')
            return "malformed end tag";
        ++pos;
        open.pop_back();
        rootDone = open.empty();
        return {};
    }

    std::string_view text;
    std::size_t pos = 0;
    std::vector<std::string_view> open;
    std::size_t elements = 0;
    // Attribute name -> number of the element that used it last (duplicates within one element).
    std::unordered_map<std::string_view, std::size_t> attributeNames;
    bool rootDone = false;
};

/** A finite decimal number as JUCE writes them ("-6.5", "1e-05"); nothing else (no nan/inf). */
std::optional<double> finiteNumber(const juce::String& value)
{
    const auto bytes = value.getNumBytesAsUTF8();
    if (bytes == 0 || bytes > kMaxNumberChars)
        return std::nullopt;
    const std::string_view s(value.toRawUTF8(), bytes);
    auto isDigit = [](char c) { return c >= '0' && c <= '9'; };
    std::size_t i = 0;
    if (s[i] == '+' || s[i] == '-')
        ++i;
    const auto integerStart = i;
    while (i < s.size() && isDigit(s[i]))
        ++i;
    if (i == integerStart)
        return std::nullopt;
    if (i < s.size() && s[i] == '.')
    {
        ++i;
        while (i < s.size() && isDigit(s[i]))
            ++i;
    }
    if (i < s.size() && (s[i] == 'e' || s[i] == 'E'))
    {
        ++i;
        if (i < s.size() && (s[i] == '+' || s[i] == '-'))
            ++i;
        const auto exponentStart = i;
        while (i < s.size() && isDigit(s[i]))
            ++i;
        if (i == exponentStart || i - exponentStart > 4)
            return std::nullopt;
    }
    if (i != s.size())
        return std::nullopt;
    const double number = value.getDoubleValue();
    if (!std::isfinite(number))
        return std::nullopt;
    return number;
}

/** A finite number held by a var (double, int, bool or a number text). */
std::optional<double> finiteNumber(const juce::var& value)
{
    if (value.isDouble() || value.isInt() || value.isInt64() || value.isBool())
    {
        const double number = static_cast<double>(value);
        return std::isfinite(number) ? std::optional<double>(number) : std::nullopt;
    }
    if (value.isString())
        return finiteNumber(value.toString());
    return std::nullopt;
}

/** A decimal integer of 1 to 9 digits and nothing else (no sign, space, point or exponent). */
std::optional<int> decimalInteger(const juce::String& value)
{
    const auto bytes = value.getNumBytesAsUTF8();
    if (bytes == 0 || bytes > 9)
        return std::nullopt;
    int number = 0;
    for (const char* p = value.toRawUTF8(); *p != 0; ++p)
    {
        if (*p < '0' || *p > '9')
            return std::nullopt;
        number = number * 10 + (*p - '0');
    }
    return number;
}

std::optional<int> positiveVersion(const juce::String& value)
{
    const auto version = decimalInteger(value);
    return version && *version >= 1 ? version : std::nullopt;
}

juce::String shortName(const juce::String& name)
{
    return name.length() > 32 ? name.substring(0, 32) + "..." : name;
}

/** Interprets a parsed (and pre-scanned) document; reject() aborts the whole state. */
class StateInterpreter
{
public:
    StateInterpreter(StateReadResult& target, Warnings& warningSink) : result(target), warnings(warningSink) {}

    /** Empty on success, otherwise why the state is rejected. */
    juce::String read(const juce::XmlElement& root)
    {
        if (root.hasTagName(kRootTag))
        {
            if (!root.hasAttribute(kStateFormatAttribute.toString()))
                return "stateFormat is missing";
            const auto version = positiveVersion(root.getStringAttribute(kStateFormatAttribute));
            if (!version)
                return "stateFormat is not a positive integer";
            result.formatVersion = *version;
            if (*version > kStateFormatVersion)
                warnings.add("State format " + juce::String(*version) + " is newer than "
                             + juce::String(kStateFormatVersion) + "; only the known parts are loaded.");
            const auto nowaveVersion = root.getStringAttribute(kVersionAttribute);
            if (nowaveVersion.getNumBytesAsUTF8() <= kMaxVersionBytes)
                result.nowaveVersion = nowaveVersion;
            readEditorSize(root);
            warnUnknownAttributes(root, { kStateFormatAttribute, kVersionAttribute, kDeviceAttribute,
                                          kEditorWidthAttribute, kEditorHeightAttribute });
        }
        else if (root.hasTagName(kParametersType))
        {
            // Format 0 (0.9.2): the APVTS tree itself, best effort (A-10).
            result.formatVersion = 0;
            readLegacyRoom(root);
            warnUnknownAttributes(root, { kLegacyRoomTypeAttribute, kLegacyRoomIdAttribute, kDeviceAttribute });
        }
        else
            return "unknown root element";

        readDevice(root);
        juce::ValueTree parameters(kParametersType);
        bool haveRoomSettings = false;
        bool haveRoom = false;
        for (const auto* child : root.getChildIterator())
        {
            if (child->isTextElement())
                continue; // text between the elements carries nothing
            if (child->hasTagName(kParamTag))
                readParameter(*child, parameters);
            else if (child->hasTagName(kRoomSettingsTag) && !haveRoomSettings)
            {
                parameters.appendChild(readRoomSettings(*child), nullptr);
                haveRoomSettings = true;
            }
            else if (result.formatVersion >= 1 && child->hasTagName(kRoomTag) && !haveRoom)
            {
                if (auto why = readRoom(*child); why.isNotEmpty())
                    return why;
                haveRoom = true;
            }
            else
                noteUnknown(child->getTagName());
        }
        result.content.parameters = parameters;
        reportCounts();
        return {};
    }

private:
    void warnUnknownAttributes(const juce::XmlElement& element, std::initializer_list<juce::Identifier> known)
    {
        // Only the root: few attributes, so the index access (linear each) stays cheap.
        int unknown = 0;
        for (int i = 0; i < element.getNumAttributes(); ++i)
            if (std::find(known.begin(), known.end(), juce::Identifier(element.getAttributeName(i))) == known.end())
                ++unknown;
        if (unknown > 0)
            warnings.add("Ignored " + juce::String(unknown) + " unknown attribute(s) of the root element.");
    }

    void readDevice(const juce::XmlElement& root)
    {
        if (!root.hasAttribute(kDeviceAttribute.toString()))
            return;
        const auto device = root.getStringAttribute(kDeviceAttribute);
        if (device.getNumBytesAsUTF8() > kStateMaxDeviceBytes)
            warnings.add("Ignored an over-long device id.");
        else
            result.content.gpuDevice = device;
    }

    /** Both attributes decimal integers, clamped; one of them missing or anything else: ignored. */
    void readEditorSize(const juce::XmlElement& root)
    {
        const bool hasWidth = root.hasAttribute(kEditorWidthAttribute.toString());
        const bool hasHeight = root.hasAttribute(kEditorHeightAttribute.toString());
        if (!hasWidth && !hasHeight)
            return;
        const auto width = hasWidth ? decimalInteger(root.getStringAttribute(kEditorWidthAttribute)) : std::nullopt;
        const auto height = hasHeight ? decimalInteger(root.getStringAttribute(kEditorHeightAttribute)) : std::nullopt;
        if (!width || !height)
        {
            warnings.add("Ignored an invalid editor size.");
            return;
        }
        result.content.editorSize = clampEditorSize(*width, *height);
    }

    bool takeIdentifier(const juce::String& identifier)
    {
        if (identifier.getNumBytesAsUTF8() > kStateMaxRoomIdentifierBytes)
        {
            warnings.add("Ignored a room with an over-long identifier.");
            return false;
        }
        result.content.room.identifier = identifier;
        return true;
    }

    void readLegacyRoom(const juce::XmlElement& root)
    {
        const auto typeText = root.getStringAttribute(kLegacyRoomTypeAttribute);
        const auto type = roomTypeFromKey(typeText);
        if (!type || *type == RoomRef::Type::Scene)
        {
            if (typeText.isNotEmpty())
                warnings.add("Ignored an unknown room type.");
            return;
        }
        if (*type != RoomRef::Type::None && takeIdentifier(root.getStringAttribute(kLegacyRoomIdAttribute)))
            result.content.room.type = *type;
    }

    juce::String readRoom(const juce::XmlElement& element)
    {
        const auto typeText = element.getStringAttribute(kTypeAttribute);
        const auto type = roomTypeFromKey(typeText);
        if (!type)
        {
            warnings.add("Ignored a room of unknown type '" + shortName(typeText) + "'.");
            return {};
        }
        if (*type == RoomRef::Type::None)
            return {};
        std::string json;
        if (*type == RoomRef::Type::Scene)
        {
            // CDATA sections (the writer splits one at "]]>") and text are joined; the size is
            // checked before anything is copied.
            std::size_t bytes = 0;
            for (const auto* child : element.getChildIterator())
                if (child->isTextElement())
                    bytes += child->getText().getNumBytesAsUTF8();
            if (bytes > nowave::kSceneJsonMaxBytes)
                return "the embedded scene is larger than " + juce::String(nowave::kSceneJsonMaxBytes / (1024 * 1024))
                       + " MiB";
            json.reserve(bytes);
            for (const auto* child : element.getChildIterator())
                if (child->isTextElement())
                {
                    const auto& part = child->getText();
                    json.append(part.toRawUTF8(), part.getNumBytesAsUTF8());
                }
            if (json.empty())
            {
                warnings.add("Ignored a scene room without a scene.");
                return {};
            }
        }
        if (!takeIdentifier(element.getStringAttribute(kIdAttribute)))
            return {};
        result.content.room.type = *type;
        result.content.room.sceneJson = std::move(json);
        return {};
    }

    void readParameter(const juce::XmlElement& element, juce::ValueTree& parameters)
    {
        const auto id = element.getStringAttribute(kIdAttribute);
        const auto value = finiteNumber(element.getStringAttribute(kValueAttribute));
        if (id.isEmpty() || id.getNumBytesAsUTF8() > kStateMaxNameBytes || !value)
        {
            ++droppedParameters;
            return;
        }
        if (!parameterIds.insert(id).second)
        {
            ++duplicateParameters;
            return;
        }
        juce::ValueTree parameter(kParamTag);
        parameter.setProperty(kIdAttribute, id, nullptr);
        parameter.setProperty(kValueAttribute, *value, nullptr);
        parameters.appendChild(parameter, nullptr);
    }

    juce::ValueTree readRoomSettings(const juce::XmlElement& element)
    {
        juce::ValueTree settings(kRoomSettingsTag);
        std::set<juce::String> keys;
        for (const auto* entry : element.getChildIterator())
        {
            if (entry->isTextElement())
                continue;
            if (!entry->hasTagName(kRoomEntryTag))
            {
                noteUnknown(entry->getTagName());
                continue;
            }
            if (static_cast<std::size_t>(settings.getNumChildren()) >= kStateMaxRoomSettings)
            {
                ++droppedRoomEntries;
                continue;
            }
            const auto key = entry->getStringAttribute(kRoomKeyAttribute);
            if (key.isEmpty() || key.getNumBytesAsUTF8() > kStateMaxRoomIdentifierBytes + 16 || !keys.insert(key).second)
            {
                ++droppedRoomEntries;
                continue;
            }
            juce::ValueTree room(kRoomEntryTag);
            room.setProperty(kRoomKeyAttribute, key, nullptr);
            // One linear pass over the attributes (index access on XmlElement is linear each).
            juce::NamedValueSet attributes;
            attributes.setFromXmlAttributes(*entry);
            for (int i = 0; i < attributes.size(); ++i)
            {
                const auto name = attributes.getName(i);
                if (name == kRoomKeyAttribute)
                    continue;
                const auto& value = attributes.getValueAt(i);
                const auto number = value.isString() ? finiteNumber(value.toString()) : std::nullopt;
                if (number)
                    room.setProperty(name, *number, nullptr);
                else
                    ++droppedValues;
            }
            settings.appendChild(room, nullptr);
        }
        return settings;
    }

    void noteUnknown(const juce::String& tag)
    {
        if (unknownElements++ < 3)
            unknownNames.add(shortName(tag.isEmpty() ? juce::String("(text)") : tag));
    }

    void reportCounts()
    {
        if (unknownElements > 0)
            warnings.add("Ignored " + juce::String(unknownElements) + " unknown or repeated element(s): "
                         + unknownNames.joinIntoString(", ") + (unknownElements > 3 ? ", ..." : ""));
        if (droppedParameters > 0)
            warnings.add("Ignored " + juce::String(droppedParameters) + " parameter(s) without id or finite value.");
        if (duplicateParameters > 0)
            warnings.add("Ignored " + juce::String(duplicateParameters) + " repeated parameter(s).");
        if (droppedRoomEntries > 0)
            warnings.add("Ignored " + juce::String(droppedRoomEntries) + " room setting entr(ies).");
        if (droppedValues > 0)
            warnings.add("Ignored " + juce::String(droppedValues) + " room setting value(s) that are not finite numbers.");
    }

    StateReadResult& result;
    Warnings& warnings;
    std::set<juce::String> parameterIds;
    int unknownElements = 0;
    juce::StringArray unknownNames;
    int droppedParameters = 0;
    int duplicateParameters = 0;
    int droppedRoomEntries = 0;
    int droppedValues = 0;
};

StateReadResult readStateUnguarded(const void* data, std::size_t size)
{
    StateReadResult result;
    Warnings warnings(result.warnings);
    auto reject = [&result](const juce::String& why)
    {
        StateReadResult rejected;
        rejected.warnings = result.warnings;
        rejected.warnings.add("State rejected: " + why + ".");
        return rejected;
    };

    if (data == nullptr || size <= kHeaderBytes)
        return reject("empty or truncated");
    if (size > kStateMaxBytes)
        return reject("larger than " + juce::String(kStateMaxBytes / (1024 * 1024)) + " MiB");
    const auto* bytes = static_cast<const unsigned char*>(data);
    if (readLittleEndian32(bytes) != kXmlMagic)
        return reject("not an XML state");
    // As juce::AudioProcessor::getXmlFromBinary: the stored length, at most what is there; the
    // text ends at the first NUL.
    const auto declared = static_cast<std::size_t>(readLittleEndian32(bytes + 4));
    std::string_view text(reinterpret_cast<const char*>(bytes + kHeaderBytes), std::min(size - kHeaderBytes, declared));
    if (const auto nul = text.find('\0'); nul != std::string_view::npos)
        text = text.substr(0, nul);
    if (text.empty())
        return reject("empty");
    if (!isValidUtf8(text))
        return reject("not valid UTF-8");
    if (auto why = XmlScanner(text).scan(); why.isNotEmpty())
        return reject(why);

    juce::XmlDocument document(juce::String::fromUTF8(text.data(), static_cast<int>(text.size())));
    const auto root = document.getDocumentElement();
    if (root == nullptr)
        return reject("malformed XML");

    StateInterpreter interpreter(result, warnings);
    if (auto why = interpreter.read(*root); why.isNotEmpty())
        return reject(why);
    result.ok = true;
    return result;
}

bool sceneJsonWritable(const std::string& json) noexcept
{
    return !json.empty() && json.size() <= nowave::kSceneJsonMaxBytes && isValidUtf8(json);
}

/** The PARAM and RoomAudioSettings children of `parameters` as format-1 elements. */
void addParameterElements(juce::XmlElement& root, const juce::ValueTree& parameters, bool withRoomSettings)
{
    if (!parameters.isValid())
        return;
    bool roomSettingsDone = !withRoomSettings;
    for (const auto& child : parameters)
    {
        if (child.hasType(kParamTag))
        {
            const auto id = child.getProperty(kIdAttribute).toString();
            const auto value = finiteNumber(child.getProperty(kValueAttribute));
            if (id.isEmpty() || !value)
                continue;
            auto* element = root.createNewChildElement(kParamTag);
            element->setAttribute(kIdAttribute, id);
            element->setAttribute(kValueAttribute, juce::var(*value).toString());
        }
        else if (!roomSettingsDone && child.hasType(kRoomSettingsTag))
        {
            roomSettingsDone = true;
            auto* settings = root.createNewChildElement(kRoomSettingsTag);
            const int count = child.getNumChildren();
            const int first = std::max(0, count - static_cast<int>(kStateMaxRoomSettings));
            for (int i = first; i < count; ++i)
            {
                const auto room = child.getChild(i);
                const auto key = room.getProperty(kRoomKeyAttribute).toString();
                if (!room.hasType(kRoomEntryTag) || key.isEmpty())
                    continue;
                auto* entry = settings->createNewChildElement(kRoomEntryTag);
                entry->setAttribute(kRoomKeyAttribute, key);
                std::size_t attributes = 1;
                for (int p = 0; p < room.getNumProperties() && attributes < kStateMaxAttributesPerElement; ++p)
                {
                    const auto name = room.getPropertyName(p);
                    const auto number = finiteNumber(room.getProperty(name));
                    if (name == kRoomKeyAttribute || !number || !isValidName(name.toString()))
                        continue;
                    entry->setAttribute(name, juce::var(*number).toString());
                    ++attributes;
                }
            }
        }
    }
}

juce::MemoryBlock serialise(const StateContent& content, bool withRoomSettings, bool withScene)
{
    juce::XmlElement root(kRootTag);
    root.setAttribute(kStateFormatAttribute, kStateFormatVersion);
    root.setAttribute(kVersionAttribute, juce::String(NOWAVE_VERSION_STRING));
    if (content.gpuDevice.isNotEmpty() && content.gpuDevice.getNumBytesAsUTF8() <= kStateMaxDeviceBytes)
        root.setAttribute(kDeviceAttribute, content.gpuDevice);
    if (content.editorSize)
    {
        const auto [width, height] = clampEditorSize(content.editorSize->first, content.editorSize->second);
        root.setAttribute(kEditorWidthAttribute, width);
        root.setAttribute(kEditorHeightAttribute, height);
    }
    addParameterElements(root, content.parameters, withRoomSettings);

    auto type = content.room.type;
    if ((type == RoomRef::Type::Scene && !withScene)
        || content.room.identifier.getNumBytesAsUTF8() > kStateMaxRoomIdentifierBytes)
        type = RoomRef::Type::None;
    // Always the last child: an embedded scene is spliced in as CDATA below.
    auto* room = root.createNewChildElement(kRoomTag);
    room->setAttribute(kTypeAttribute, roomTypeKey(type));
    if (type != RoomRef::Type::None)
        room->setAttribute(kIdAttribute, content.room.identifier);

    const auto xml = root.toString(juce::XmlElement::TextFormat().singleLine()).trimEnd();
    juce::MemoryOutputStream out;
    out.writeInt(static_cast<int>(kXmlMagic));
    out.writeInt(0); // text length, set below
    if (type == RoomRef::Type::Scene)
    {
        // "...<ROOM type="scene" id="..."/></NOWAVE_STATE>" -> "...><![CDATA[json]]></ROOM></NOWAVE_STATE>"
        const juce::String emptyRoomEnd = juce::String("/></") + kRootTag + ">";
        if (!xml.endsWith(emptyRoomEnd))
            return serialise(content, withRoomSettings, false);
        out << xml.dropLastCharacters(emptyRoomEnd.length());
        out << "><![CDATA[";
        const std::string_view json(content.room.sceneJson);
        std::size_t from = 0;
        for (auto at = json.find("]]>"); at != std::string_view::npos; at = json.find("]]>", from))
        {
            out.write(json.data() + from, at + 2 - from); // up to and with "]]"
            out << "]]><![CDATA[";                         // the ">" opens the next section
            from = at + 2;
        }
        out.write(json.data() + from, json.size() - from);
        out << "]]></" << kRoomTag << "></" << kRootTag << ">";
    }
    else
        out << xml;
    const auto textBytes = out.getDataSize() - kHeaderBytes;
    out.writeByte(0);
    auto block = out.getMemoryBlock();
    writeLittleEndian32(static_cast<char*>(block.getData()) + 4, static_cast<std::uint32_t>(textBytes));
    return block;
}
} // namespace

std::pair<int, int> clampEditorSize(int width, int height) noexcept
{
    return { std::clamp(width, kEditorMinWidth, kEditorMaxWidth), std::clamp(height, kEditorMinHeight, kEditorMaxHeight) };
}

const char* roomTypeKey(RoomRef::Type type) noexcept
{
    switch (type)
    {
    case RoomRef::Type::Preset:
        return "preset";
    case RoomRef::Type::File:
        return "file";
    case RoomRef::Type::Scene:
        return "scene";
    case RoomRef::Type::None:
        break;
    }
    return "none";
}

std::optional<RoomRef::Type> roomTypeFromKey(const juce::String& key)
{
    for (const auto type : { RoomRef::Type::None, RoomRef::Type::Preset, RoomRef::Type::File, RoomRef::Type::Scene })
        if (key == roomTypeKey(type))
            return type;
    return std::nullopt;
}

juce::MemoryBlock writeState(const StateContent& content, juce::StringArray* warnings)
{
    juce::StringArray ignored;
    auto& sink = warnings != nullptr ? *warnings : ignored;
    const bool scene = content.room.type == RoomRef::Type::Scene;
    const bool sceneWritable = !scene || sceneJsonWritable(content.room.sceneJson);
    if (!sceneWritable)
        sink.add("The scene was not stored: it is empty, larger than 4 MiB or not valid UTF-8.");
    if (content.room.identifier.getNumBytesAsUTF8() > kStateMaxRoomIdentifierBytes)
        sink.add("The room was not stored: its identifier is too long.");

    auto block = serialise(content, true, sceneWritable);
    if (block.getSize() <= kStateMaxBytes)
        return block;
    sink.add("The per-room settings were not stored: the state would exceed 8 MiB.");
    block = serialise(content, false, sceneWritable);
    if (block.getSize() <= kStateMaxBytes)
        return block;
    sink.add("The scene was not stored: the state would exceed 8 MiB.");
    return serialise(content, false, false);
}

StateReadResult readState(const void* data, std::size_t size) noexcept
{
    try
    {
        return readStateUnguarded(data, size);
    }
    catch (...)
    {
        // std::bad_alloc (or anything else) must not reach the host: the state is rejected.
        StateReadResult rejected;
        try
        {
            rejected.warnings.add("State rejected: out of memory or internal error.");
        }
        catch (...)
        {
        }
        return rejected;
    }
}
} // namespace nowave::state
