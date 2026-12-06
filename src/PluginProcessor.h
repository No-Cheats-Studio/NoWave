#pragma once

#include "audio/ReverbEngine.h"
#include "parameters/ParameterLayout.h"

#include <nowave/juce/EngineAudioBridge.h>
#include <nowave/generator/RoomPresets.h>
#include <nowave/generator/SceneBuilder.h>
#include <nowave/generator/SceneDocument.h>
#include <nowave/juce/ParameterBridge.h>
#include <nowave/scene/RoomMesh.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <juce_audio_processors/juce_audio_processors.h>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace nowave
{
/** Why the furniture of the room cannot be changed (P5-04; the toolbar's reason, P4-11-E1). */
enum class RoomEditBlock
{
    none,             // a preset or a scene with its document: editRoom works
    noRoom,           // no room, or the room of a state could not be loaded or built
    roomFile,         // a room file (OBJ/FBX): only a mesh, no scene document
    notEditableSource // a mesh without a document from another source (setRoomMesh, e.g. a preset mesh of the CLI)
};

/**
 * The room as the editor shows it (P4-05b): one consistent snapshot, taken under one lock.
 * `generation` grows with every change of the room (another room, an applied state, a furniture
 * edit), so a viewport that polls it uploads only after a change. `editable` is
 * `block == RoomEditBlock::none`.
 */
struct RoomView
{
    std::shared_ptr<const RoomMesh> mesh;                            // nullptr: no room
    std::shared_ptr<const std::vector<FurnitureInstance>> furniture; // nullptr: not editable
    bool editable = false;          // a preset or a scene; room files (OBJ/FBX) are not
    bool furnishingEnabled = false; // the furnishing switch of the scene (false if not editable)
    std::uint64_t generation = 0;
    /** Short English notes for the hint line (F13a): loader and build warnings, the room problem. No paths. */
    std::vector<juce::String> hints;
    /**
     * The document of the preset or scene the room was built from (P5-04, for the generator and
     * material panels); nullptr for room files, meshes without a document and no room. Immutable:
     * a change of the room makes a new document.
     */
    std::shared_ptr<const SceneDocument> scene;
    RoomEditBlock block = RoomEditBlock::noRoom; // a default view is no room
};

/** One furniture change from the editor (P4-05b; Add since P5-04). */
struct RoomEdit
{
    enum class Kind
    {
        Move,          // id, transform
        Remove,        // id
        SetFurnishing, // enabled: the furnishing switch; overrides stay in the scene while it is off
        Reset,         // drops every override and added piece (moved and removed pieces are back as generated)
        Add            // item, transform: a new piece of a catalogue item (furnitureItemKeys()), placed as given
    };

    Kind kind = Kind::Move;
    std::string id;   // a piece of RoomView::furniture (Move, Remove)
    std::string item; // Add: the catalogue key of the piece (e.g. "chair")
    FurnitureTransform transform; // Move: the new place; Add: the place of the new piece
    bool enabled = true;
};
} // namespace nowave

// Not final: the standalone's render processor derives from it to hold the message manager lock
// while it is deleted on the render thread (src/standalone/StandaloneHost.cpp, P3-13).
class NoWaveAudioProcessor : public juce::AudioProcessor
{
public:
    NoWaveAudioProcessor();
    ~NoWaveAudioProcessor() override;

    /** Offline bounces wait at most this long for the simulation (P3-Q8). */
    static constexpr std::chrono::seconds kOfflineWait { 30 };
    /**
     * After a handed-over change or an ended pass the engine may still start a pass for it (its
     * 40-ms debounce): waitForSimulation() watches the status this long before it trusts it.
     */
    static constexpr std::chrono::milliseconds kSettle { 150 };

    /**
     * Starts the simulation thread (EngineAudioBridge::prepare) and the parameter thread, after one
     * push of the current setup (P3-08 step 5, P3-Q12).
     */
    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    /** Stops the parameter thread and the simulation thread; the IR stays (P3-Q12). */
    void releaseResources() override;

    /** Main input and output mono or stereo, each sidechain off, mono or stereo (Q29). */
    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    void processorLayoutsChanged() override;

    void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) override;
    using AudioProcessor::processBlock;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override;

    const juce::String getName() const override;

    bool acceptsMidi() const override;
    bool producesMidi() const override;
    bool isMidiEffect() const override;
    double getTailLengthSeconds() const override;

    int getNumPrograms() override;
    int getCurrentProgram() override;
    void setCurrentProgram(int index) override;
    const juce::String getProgramName(int index) override;
    void changeProgramName(int index, const juce::String& newName) override;

    /**
     * State format 1 (src/state/StateFormat.h, Q30): parameters, per-room settings, device and the
     * room; a scene room embeds its JSON.
     */
    void getStateInformation(juce::MemoryBlock& destData) override;
    /**
     * Reads format 1 and the unversioned 0.9.2 state (best effort). The blob is hostile: limits,
     * no exception to the host; a rejected blob leaves the state as it was (the defaults or the
     * last valid state). Parameters this version does not know are dropped.
     */
    void setStateInformation(const void* data, int sizeInBytes) override;

    juce::AudioProcessorValueTreeState& getAPVTS() noexcept { return apvts; }
    const nowave::ParameterPointers& getParameterPointers() const noexcept { return params; }

    /** The NoWave engine behind the JUCE adapter (status, IRs, devices). Not for the audio thread. */
    nowave::Engine& getEngine() noexcept { return bridge.engine(); }
    const nowave::Engine& getEngine() const noexcept { return bridge.engine(); }
    /** Sources and receivers of the IR handed to the convolver last (for tests and the UI). */
    const nowave::juce_adapter::EngineAudioBridge& getAudioBridge() const noexcept { return bridge; }
    /** The parameter polling (lifecycle tests: isRunning(), wakeups()). */
    const nowave::juce_adapter::ParameterBridge& getParameterBridge() const noexcept { return *parameterBridge; }

    /**
     * The setup the parameter thread hands to the engine: main input, receiver and ray settings
     * from the parameters, the sidechains enabled by sc{n}_enabled and their bus widths (plan 3.3).
     * Lock- and allocation-free.
     */
    nowave::juce_adapter::ParameterBridge::Setup currentSetup() const noexcept;
    /**
     * Message thread (for the sources view, P3-12): the engine inputs of the current setup, i.e.
     * the 8 source slots with their groups and the receivers (ParameterBridge::emittersOf).
     */
    nowave::EmitterLayout emitterSnapshot() const;

    /**
     * Not real-time (P3-Q8, the WaitReady adapter of P3-09): waits until the simulation has
     * settled, i.e. no pass the plugin handed work to is pending or running and none started
     * within kSettle, at most `timeout`; `cancel` (may be nullptr) aborts. True if the engine is
     * then Ready. Without a running simulation thread (before prepareToPlay, after
     * releaseResources) it does not wait.
     */
    bool waitForSimulation(std::chrono::milliseconds timeout, const std::atomic<bool>* cancel = nullptr);
    /** OfflineRenderer::WaitReady for NoWave processors (other processors are ready at once). */
    static bool waitReady(juce::AudioProcessor& processor, std::chrono::milliseconds timeout,
                          const std::atomic<bool>& cancel);

    /**
     * Why the room of the last loaded state is missing (refused path, unreadable file or scene,
     * unknown preset), as a short text without paths; empty when the state had a room or none.
     * Cleared when another room is set (setRoomMesh, setRoomScene, loadRoomPreset). Also the last
     * hint of getRoomView(). OfflineRenderer::RoomProblem for NoWave processors
     * (other processors: empty).
     */
    juce::String getRoomProblem() const;
    static juce::String roomProblemOf(juce::AudioProcessor& processor);

    std::shared_ptr<const std::vector<nowave::RaySegment>> getRayPathsSnapshot() const;

    /**
     * Raytracing device ("auto", "cpu" or "gpu:<uuid>", see nowave::DeviceId). Persisted in the
     * plugin state as the id string; a device name stored before P06 is mapped by name.
     */
    void setDevice(const nowave::DeviceId& device);
    nowave::DeviceId getDevice() const;
    /** Snapshot of the simulation: status, active device, CPU fallback, shortened IR. */
    nowave::EngineStatus getEngineStatus() const;
    /** Device of the last simulation pass; empty before the first. */
    juce::String getActiveDeviceName() const;
    /** True while the CPU replaces a GPU that was asked for but is missing or failed. */
    bool isDeviceFallbackActive() const;
    nowave::SimulationStatus getSimulationStatus() const;

    /**
     * Message thread. Makes a mesh the room (a room file, or any mesh of a caller): the room
     * settings of the previous room are saved and those stored for (sourceType, identifier) are
     * restored. Such a room has no scene document and cannot be edited; `loaderWarnings`
     * (SceneLoadResult::warnings of a room file) become hints of the RoomView. Tells the host that
     * the state changed.
     */
    void setRoomMesh(std::shared_ptr<const nowave::RoomMesh> mesh,
                     const juce::String& sourceType,
                     const juce::String& identifier,
                     const std::vector<std::string>& loaderWarnings = {});
    /**
     * Message thread. Builds the scene (buildScene, built-in materials plus the scene's own) and
     * makes it the room, type "scene" with the scene name as identifier; the state embeds its
     * canonical JSON (writeSceneJson). On failure the room stays and the result names the error.
     */
    juce::Result setRoomScene(const nowave::SceneDocument& scene);
    /**
     * Message thread. Makes a built-in preset the room, type "preset" with its key. The preset's
     * scene document is built once (RoomPresets::sceneDocument + buildScene: the mesh of
     * RoomPresets::createMesh), so its furniture is known and editRoom can change it. On failure
     * the room stays.
     */
    juce::Result loadRoomPreset(nowave::RoomPresetId preset);
    std::shared_ptr<const nowave::RoomMesh> getRoomMesh() const;

    /** Any thread (the editor polls it): mesh, furniture, switch, generation and hints of the room. */
    nowave::RoomView getRoomView() const;
    /**
     * Message thread only. Changes the furniture of a preset or scene room through SceneEdit, then
     * buildScene (at most kMaxSceneTriangles) and the 4-MiB JSON limit of the state. The first
     * change of a preset makes it a scene (type "scene", the scene name as identifier; the room
     * settings move to the new key unchanged). Later changes only swap the mesh: no room setting
     * is saved or restored. Each change raises the generation and tells the host that the state
     * changed (non-parameter state). Fails without any change for a room file, no room, an id that
     * is not in RoomView::furniture, an argument out of range or a room that cannot be built. An
     * edit that leaves the scene as it was succeeds without any change (a preset stays a preset).
     * Runs buildScene on the calling thread (measured: see the furniture tests).
     *
     * Add (P5-04): SceneEdit::addFurniture with `item` and `transform` (its ranges: a catalogue key,
     * x/z within +-1000 m, yaw within +-360 degrees, at most 200 added pieces); it fails while the
     * furnishing is off (buildScene would ignore the piece). On success `addedId` (may be nullptr)
     * receives the new piece's id, as in RoomView::furniture; it is cleared first, so it is empty
     * after any failure.
     *
     * Reset (P5-Q8): if the scene's document then equals the document of a built-in preset
     * (RoomPresets::sceneDocument, compared as canonical JSON), the room is that preset again (type
     * "preset", its key; the room settings move to the preset's key unchanged, as at the first
     * change). Otherwise it stays a scene.
     */
    juce::Result editRoom(const nowave::RoomEdit& edit, std::string* addedId = nullptr);

    /**
     * Message thread (the editor). The editor's size, stored in the state as attributes of the
     * root (not a parameter, so no automation and no notice to the host); clamped to
     * 880..3840 x 560..2160 (nowave::state::clampEditorSize).
     */
    void setEditorSize(int width, int height);
    /**
     * Any thread: the size set last or loaded with a state, {width, height}; nothing before either.
     * A state without a size, or with an invalid one, leaves the size as it was.
     */
    std::optional<std::pair<int, int>> getEditorSize() const;

private:
    using Setup = nowave::juce_adapter::ParameterBridge::Setup;

    /** A room to be made current: the mesh and, for presets and scenes, document and furniture. */
    struct PreparedRoom
    {
        std::shared_ptr<const nowave::RoomMesh> mesh;
        std::shared_ptr<const nowave::SceneDocument> scene; // nullptr: not editable
        std::shared_ptr<const std::vector<nowave::FurnitureInstance>> furniture;
        std::vector<juce::String> hints;
        bool roomFile = false; // the mesh of a room file (RoomView::block)
    };

    /** buildScene of `scene` into `room`; the first error (English, no path) on failure. */
    static juce::Result buildRoom(const nowave::SceneDocument& scene, PreparedRoom& room);
    /**
     * Another room (setRoomMesh, setRoomScene, loadRoomPreset, the first edit of a preset): saves
     * the room settings of the old room, sets the room type and identifier and a scene room's
     * `sceneJson` (nullptr keeps the stored JSON) in one step under stateTreeMutex, then either
     * restores the settings of the new key or, with `keepRoomSettings`, stores the current values
     * under it; applies the room and tells the host.
     */
    void switchRoom(PreparedRoom room, const juce::String& sourceType, const juce::String& identifier,
                    bool keepRoomSettings, std::shared_ptr<const std::string> sceneJson = nullptr);

    nowave::juce_adapter::BusChannels hostBusChannels() const;
    void storeSidechainChannels(const nowave::juce_adapter::BusChannels& buses) noexcept;
    /** Records a pass the engine is certain to run for a change handed over right after (P3-Q8). */
    void expectPass() noexcept;
    /** Starts the settle window of waitForSimulation() (a handed-over change that may trace). */
    void noteHandover() noexcept;
    /** Offline blocks (isNonRealtime): hands changes over and waits as P3-Q8 says. */
    void prepareOfflineBlock();

    void restoreRoomFromState();
    /** Room type and identifier of apvts.state, read under stateTreeMutex. */
    std::pair<juce::String, juce::String> roomKeyOfState() const;
    /** Stores the room parameters' current values (canonical, see canonicalValue) under the room key
        `tree` names (apvts.state under stateTreeMutex, or getStateInformation's copy). */
    void storeRoomAudioSettings(juce::ValueTree& tree) const;
    /**
     * Any thread, lock-free: `value` as the JUCE fixed point of the parameter,
     * convertFrom0to1(convertTo0to1(value)), i.e. the value that loading it gives the parameter
     * (P5-04: the state is byte-stable from its first save on).
     */
    static float canonicalValue(const juce::RangedAudioParameter& parameter, float value) noexcept;
    /** Message thread: the values stored for the key, read under stateTreeMutex, set after it. */
    void restoreRoomAudioSettings(const juce::String& sourceType,
                                  const juce::String& identifier);

    /**
     * Hands the room to the engine and stores mesh, document, furniture, hints and `problem` in one
     * step under roomMeshMutex (getRoomView never sees half a change); raises the generation.
     */
    void applyRoom(PreparedRoom room, const juce::String& problem);

    juce::AudioProcessorValueTreeState apvts;
    // apvts.state (a ValueTree, not thread-safe) beyond the APVTS's own parameter values: room
    // type and identifier, GPU device and room settings are written on the message thread and
    // copied by getStateInformation on any host thread, which writes nothing (review R5-N6). Held
    // only around reads and writes of the tree, never around a call to the host or the engine
    // (except APVTS::replaceState, which notifies parameters under its own lock as well), never in
    // the audio thread; taken before the APVTS's lock (copyState, replaceState). Recursive: a host
    // may answer a parameter notification from replaceState with getStateInformation on the same
    // thread.
    mutable std::recursive_mutex stateTreeMutex;
    nowave::ParameterPointers params;

    // Owns the engine; destroyed after the parameter bridge and the reverb engine that use it.
    nowave::juce_adapter::EngineAudioBridge bridge;
    std::unique_ptr<nowave::juce_adapter::ParameterBridge> parameterBridge;
    nowave::ReverbEngine reverbEngine { bridge };

    mutable std::mutex roomMeshMutex;
    std::shared_ptr<const nowave::RoomMesh> activeRoomMesh;
    juce::String roomProblem;  // roomMeshMutex; see getRoomProblem()
    // JSON of the scene room (roomMeshMutex); written to the state only while the room type is
    // "scene".
    std::shared_ptr<const std::string> roomSceneJson;
    // The room's scene document and furniture (roomMeshMutex; nullptr for room files and no
    // room), its hints and the generation of getRoomView() (P4-05b).
    std::shared_ptr<const nowave::SceneDocument> roomScene;
    std::shared_ptr<const std::vector<nowave::FurnitureInstance>> roomFurniture;
    std::vector<juce::String> roomHints;
    std::uint64_t roomGeneration = 0;
    nowave::DeviceId deviceWish = nowave::DeviceId::automatic(); // message thread
    bool roomIsFile = false; // roomMeshMutex: the room is a room file (RoomView::block)
    // The editor's size of the state (stateTreeMutex, like the tree): set by the editor or a state.
    std::optional<std::pair<int, int>> editorSize;

    // Host widths of the sidechain buses 1..3 (prepareToPlay, processorLayoutsChanged), read by
    // the setup provider on the parameter thread.
    std::array<std::atomic<int>, nowave::ParamIDs::kNumSidechains> sidechainChannels {};

    // Simulation thread between prepareToPlay and releaseResources.
    std::atomic<bool> simulationRunning { false };
    // Offline wait (P3-Q8): pass count the engine owes, start of the settle window (steady_clock
    // ticks), whether the next offline block starts fresh (after prepareToPlay, a new room or
    // device), and the setup an offline block handed over last (audio thread, offline only).
    std::atomic<std::uint64_t> owedPasses { 0 };
    std::atomic<std::int64_t> settleFrom { 0 };
    std::atomic<std::uint64_t> handoverPasses { 0 }; // pass count at the last handover
    std::atomic<std::uint64_t> settledPasses { 0 };  // pass count at the end of the last settled wait
    std::atomic<bool> offlineRestart { true };
    std::optional<Setup> offlineSetup;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(NoWaveAudioProcessor)
};
