// StateFormat: versioned plugin state (stateFormat=1), StateContent <-> blob, migration and
// limits (Q30, phase-3 plan 3.2 "State-Format", P3-11).
//
// Blob: the JUCE XML envelope of AudioProcessor::copyXmlToBinary (magic 0x21324356, little-endian
// text length, UTF-8 XML, NUL), so hosts and the 0.9.2 reader see the same container.
//
// Format 1:
//   <NOWAVE_STATE stateFormat="1" nowaveVersion="0.9.4" gpuDevice="auto">
//                 optional on the root (P5-04, additive): editorWidth="1280" editorHeight="800"
//     <PARAM id="gain" value="-6.0"/> ...            the parameter children of the APVTS state
//     <RoomAudioSettings><Room roomKey="preset|studio" src_x="1.5" .../></RoomAudioSettings>
//     <ROOM type="none|preset|file|scene" id="..."><![CDATA[scene JSON]]></ROOM>
//   </NOWAVE_STATE>
// Format 0 (0.9.2 and older, no stateFormat): the APVTS tree <Parameters roomSourceType=...
// roomIdentifier=... gpuDevice=...> with the same children; read best effort (A-10).
//
// Reading treats the blob as hostile: before JUCE's recursive XML parser sees it, a linear scan
// checks size, UTF-8, nesting depth, element and attribute counts, entities (no DTD) and
// well-formedness. Values are taken over only if they are finite numbers; unknown elements and
// attributes are ignored with a warning. Neither function throws or crashes for any input.
//
// The writer does not canonicalise: the processor hands over each parameter value as the JUCE
// fixed point of its parameter (PluginProcessor, P5-04), and numbers are written so that reading
// them gives the same double back, so a state is byte-stable from its first save on.
#pragma once

#include <juce_core/juce_core.h>
#include <juce_data_structures/juce_data_structures.h>

#include <cstddef>
#include <optional>
#include <string>
#include <utility>

namespace nowave::state
{
/** The format this version writes. */
inline constexpr int kStateFormatVersion = 1;

/** Whole blob (header, XML, NUL); larger blobs are rejected unread. */
inline constexpr std::size_t kStateMaxBytes = 8 * 1024 * 1024;
/** Element nesting (format 1 needs 3); bounds the recursion of JUCE's parser. */
inline constexpr int kStateMaxDepth = 32;
/** Elements in the document (a state of this version has about 130 plus its room entries). */
inline constexpr std::size_t kStateMaxElements = 65536;
/** Attributes of one element (a room entry has 42); bounds the quadratic property search. */
inline constexpr std::size_t kStateMaxAttributesPerElement = 256;
/** Distinct attribute names in the document (JUCE interns every one for the process lifetime). */
inline constexpr std::size_t kStateMaxAttributeNames = 1024;
/** Bytes of an element or attribute name. */
inline constexpr std::size_t kStateMaxNameBytes = 256;
/** Room entries in RoomAudioSettings: reading keeps the first, writing the last this many. */
inline constexpr std::size_t kStateMaxRoomSettings = 1024;
/** Bytes of a room identifier (preset key, file path or scene name). */
inline constexpr std::size_t kStateMaxRoomIdentifierBytes = 64 * 1024;
/** Bytes of the stored device id ("auto", "cpu", "gpu:<uuid>" or a legacy device name). */
inline constexpr std::size_t kStateMaxDeviceBytes = 256;
/** The type of the parameter tree in StateContent (the APVTS state type of the plugin). */
inline constexpr const char* kParametersType = "Parameters";
/** Editor size in logical pixels (P5-Q3): what the state holds is clamped into these limits. */
inline constexpr int kEditorMinWidth = 880;
inline constexpr int kEditorMaxWidth = 3840;
inline constexpr int kEditorMinHeight = 560;
inline constexpr int kEditorMaxHeight = 2160;

/** {width, height} clamped into kEditorMin/Max*. */
std::pair<int, int> clampEditorSize(int width, int height) noexcept;

/** The room a state refers to. */
struct RoomRef
{
    enum class Type
    {
        None,
        Preset, // identifier = preset key (RoomPresets::fromKey)
        File,   // identifier = path, loaded by the existing OBJ/FBX loader (A-3)
        Scene   // identifier = scene name; sceneJson = the scene document (nowave-scene JSON)
    };

    Type type = Type::None;
    juce::String identifier;
    std::string sceneJson; // UTF-8, at most kSceneJsonMaxBytes, only for Type::Scene
};

/** "none", "preset", "file", "scene". */
const char* roomTypeKey(RoomRef::Type type) noexcept;
/** The type of a key written by roomTypeKey(); nothing for any other text. */
std::optional<RoomRef::Type> roomTypeFromKey(const juce::String& key);

struct StateContent
{
    /**
     * Type kParametersType. Children: PARAM (id, value) and at most one RoomAudioSettings with
     * Room children (roomKey and numeric settings). Read results hold finite numbers only.
     */
    juce::ValueTree parameters;
    RoomRef room;
    juce::String gpuDevice; // empty = not stored
    /**
     * {width, height} of the editor (P5-04), not a parameter; nothing = not stored. Written and read
     * clamped (clampEditorSize); read only from a format-1 root where both attributes are decimal
     * integers of at most 9 digits, otherwise ignored with a warning.
     */
    std::optional<std::pair<int, int>> editorSize;
};

struct StateReadResult
{
    /** False: the blob is rejected as a whole (too large, malformed, hostile); content is empty. */
    bool ok = false;
    /** 0 for states without stateFormat (0.9.2), otherwise the stored number; -1 if rejected. */
    int formatVersion = -1;
    StateContent content;
    /** Why it was rejected or what was ignored (English, no paths). At most a few dozen lines. */
    juce::StringArray warnings;
    /** nowaveVersion of a format-1 state (informational). */
    juce::String nowaveVersion;
};

/**
 * Format 1 blob of `content`. Writes the PARAM children with finite values and the last
 * kStateMaxRoomSettings room entries of content.parameters; the room as ROOM, an embedded scene
 * as CDATA; the editor size, if any, as root attributes. The result is always within the limits readState() enforces: if it would exceed
 * kStateMaxBytes, the room entries are left out, then the scene (written as room type "none").
 * A scene that is not valid UTF-8, contains NUL or exceeds kSceneJsonMaxBytes is written as room
 * type "none" too. What was left out is added to `warnings` (may be nullptr). Never throws except
 * std::bad_alloc.
 */
juce::MemoryBlock writeState(const StateContent& content, juce::StringArray* warnings = nullptr);

/**
 * Reads a blob of writeState() or of NoWave 0.9.2 (format 0). Never throws, never crashes, linear
 * time in `size`. A stateFormat above kStateFormatVersion loads what this version knows, with a
 * warning. Rejected (ok = false): more than kStateMaxBytes, no JUCE XML envelope, invalid UTF-8,
 * any limit above exceeded, a DTD or an unknown entity, malformed XML, an unknown root element,
 * an invalid stateFormat, or an embedded scene above kSceneJsonMaxBytes.
 */
StateReadResult readState(const void* data, std::size_t size) noexcept;
} // namespace nowave::state
