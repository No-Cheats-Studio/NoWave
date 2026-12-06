#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "state/StateFormat.h"

#include <nowave/generator/GeneratorLimits.h>
#include <nowave/generator/SceneBuilder.h>
#include <nowave/generator/SceneEdit.h>
#include <nowave/generator/SceneJson.h>
#include <nowave/scene/PathPolicy.h>
#include <nowave/scene/RoomPresets.h>
#include <nowave/scene/SceneFileLoader.h>
#include <nowave/types.h>

#include <algorithm>
#include <array>
#include <string_view>

namespace
{
using nowave::ParamIDs::sidechains;
using Setup = nowave::juce_adapter::ParameterBridge::Setup;

// Saved and restored per room: the 26 settings of phase 1 and the poses of the sidechains (plan
// 3.4; their type, gain and on/off are not room settings).
constexpr std::array<const char*, 26 + 5 * nowave::ParamIDs::kNumSidechains> kRoomAudioParameterIds {
    nowave::ParamIDs::inputGain,
    nowave::ParamIDs::inputType,
    nowave::ParamIDs::microphonePattern,
    nowave::ParamIDs::leftMicrophonePattern,
    nowave::ParamIDs::rightMicrophonePattern,
    nowave::ParamIDs::dstX,
    nowave::ParamIDs::dstY,
    nowave::ParamIDs::dstZ,
    nowave::ParamIDs::dstYaw,
    nowave::ParamIDs::dstPitch,
    nowave::ParamIDs::dstEqLowGain,
    nowave::ParamIDs::dstEqMidGain,
    nowave::ParamIDs::dstEqMidFreq,
    nowave::ParamIDs::dstEqHighGain,
    nowave::ParamIDs::gain,
    nowave::ParamIDs::outputType,
    nowave::ParamIDs::srcX,
    nowave::ParamIDs::srcY,
    nowave::ParamIDs::srcZ,
    nowave::ParamIDs::srcYaw,
    nowave::ParamIDs::srcPitch,
    nowave::ParamIDs::srcEqLowGain,
    nowave::ParamIDs::srcEqMidGain,
    nowave::ParamIDs::srcEqMidFreq,
    nowave::ParamIDs::srcEqHighGain,
    nowave::ParamIDs::dryWet,
    sidechains[0].x, sidechains[0].y, sidechains[0].z, sidechains[0].yaw, sidechains[0].pitch,
    sidechains[1].x, sidechains[1].y, sidechains[1].z, sidechains[1].yaw, sidechains[1].pitch,
    sidechains[2].x, sidechains[2].y, sidechains[2].z, sidechains[2].yaw, sidechains[2].pitch
};

const juce::Identifier kRoomSettingsRoot { "RoomAudioSettings" };
const juce::Identifier kRoomSettingsChild { "Room" };
const juce::Identifier kRoomSettingsKey { "roomKey" };

juce::String makeRoomSettingsKey(const juce::String& sourceType,
                                 const juce::String& identifier)
{
    return sourceType + "|" + identifier;
}

bool monoOrStereo(const juce::AudioChannelSet& set)
{
    return set == juce::AudioChannelSet::mono() || set == juce::AudioChannelSet::stereo();
}

bool samePose(const nowave::EmitterPose& a, const nowave::EmitterPose& b) noexcept
{
    return a.position == b.position && a.yawDegrees == b.yawDegrees && a.pitchDegrees == b.pitchDegrees;
}

/** Types, patterns, ray settings and active sidechains: a change re-traces the room. */
bool sameStructure(const Setup& a, const Setup& b) noexcept
{
    const auto& x = a.main;
    const auto& y = b.main;
    if (x.outputType != y.outputType || x.inputType != y.inputType || x.microphonePattern != y.microphonePattern
        || x.paMicrophonePatterns != y.paMicrophonePatterns || x.rayCount != y.rayCount
        || x.rayBounces != y.rayBounces || x.recordRayPaths != y.recordRayPaths)
        return false;
    for (std::size_t g = 1; g < a.groups.size(); ++g)
        if (a.groups[g].enabled != b.groups[g].enabled || a.groups[g].type != b.groups[g].type)
            return false;
    return true;
}

bool sameSetup(const Setup& a, const Setup& b) noexcept
{
    if (!sameStructure(a, b) || !samePose(a.main.source, b.main.source) || !samePose(a.main.receiver, b.main.receiver))
        return false;
    for (std::size_t i = 0; i < 2; ++i)
        if (!samePose(a.main.paSources[i], b.main.paSources[i]) || !samePose(a.main.paReceivers[i], b.main.paReceivers[i]))
            return false;
    for (std::size_t g = 1; g < a.groups.size(); ++g)
        if (!samePose(a.groups[g].pose, b.groups[g].pose))
            return false;
    return true;
}

using RoomType = nowave::state::RoomRef::Type;

/** Room identifier of a scene: its name (at most 128 characters), "scene" without one. */
juce::String sceneIdentifier(const nowave::SceneDocument& scene)
{
    const auto name = juce::String::fromUTF8(scene.name.c_str()).trim();
    return name.isEmpty() ? juce::String("scene") : name.substring(0, 128);
}

/** The first error of a diagnostics list, for messages and the log (English, no paths). */
juce::String firstError(const std::vector<nowave::Diagnostic>& diagnostics)
{
    for (const auto& diagnostic : diagnostics)
        if (diagnostic.severity == nowave::Diagnostic::Severity::Error)
            return juce::String::fromUTF8(diagnostic.message.c_str())
                   + (diagnostic.path.empty() ? juce::String() : " (" + juce::String::fromUTF8(diagnostic.path.c_str()) + ")");
    return "unknown error";
}

/**
 * Hints of a built scene (F13a): its warnings, except "furnishing_disabled" (the switch is off on
 * purpose; the overrides it keeps are not a problem).
 */
std::vector<juce::String> buildHints(const std::vector<nowave::Diagnostic>& warnings)
{
    std::vector<juce::String> hints;
    for (const auto& warning : warnings)
        if (warning.severity == nowave::Diagnostic::Severity::Warning && warning.code != "furnishing_disabled")
            hints.push_back("The scene: " + juce::String::fromUTF8(warning.message.c_str()) + ".");
    return hints;
}

/**
 * Hints of a loaded room file (F13a). The OBJ loader's notice that PathPolicy refused the material
 * library is explained for the network cases (an OBJ opened from a share, a link to one): the
 * reason is protection, and the remedy is a local copy. Other warnings pass as they are.
 */
std::vector<juce::String> loaderHints(const std::vector<std::string>& warnings)
{
    static constexpr std::string_view kRefusedMtl = "The material library of the OBJ file is not used: ";
    static constexpr std::array kNetworkProblems { nowave::PathProblem::NetworkPath, nowave::PathProblem::NetworkDrive,
                                                   nowave::PathProblem::NetworkFileSystem,
                                                   nowave::PathProblem::LinkOutside };
    std::vector<juce::String> hints;
    for (const auto& warning : warnings)
    {
        const bool network = std::any_of(kNetworkProblems.begin(), kNetworkProblems.end(), [&](auto problem) {
            return warning == std::string(kRefusedMtl) + nowave::describe(problem) + ".";
        });
        if (network)
            hints.push_back("The room's materials were not loaded: its material file (MTL) is on a network share or "
                            "behind a link to one, and NoWave opens material files from local drives only, so that a "
                            "room cannot make the computer connect to a foreign server. The room uses the default "
                            "material; copy the room folder to a local drive to use its materials.");
        else
            hints.push_back(juce::String::fromUTF8(warning.c_str()));
    }
    return hints;
}

/**
 * The built-in preset whose scene document has the canonical JSON `json` (P5-Q8: a reset scene that
 * is a preset again); nothing if none has.
 */
std::optional<nowave::RoomPresetId> presetWithDocument(const std::string& json)
{
    for (const auto& preset : nowave::RoomPresets::getAll())
        if (const auto document = nowave::RoomPresets::sceneDocument(preset.id);
            document.ok() && nowave::writeSceneJson(*document.value) == json)
            return preset.id;
    return std::nullopt;
}

bool hasPiece(const std::vector<nowave::FurnitureInstance>* furniture, const std::string& id)
{
    return furniture != nullptr
           && std::any_of(furniture->begin(), furniture->end(), [&](const auto& piece) { return piece.id == id; });
}

/** target = max(target, value) */
void raiseTo(std::atomic<std::uint64_t>& target, std::uint64_t value) noexcept
{
    std::uint64_t current = target.load(std::memory_order_relaxed);
    while (current < value && !target.compare_exchange_weak(current, value, std::memory_order_acq_rel))
    {
    }
}
} // namespace

NoWaveAudioProcessor::NoWaveAudioProcessor()
    : AudioProcessor(BusesProperties()
                         .withInput("Input", juce::AudioChannelSet::stereo(), true)
                         // Sidechains 1..3 (Q29): optional, off until the host enables them.
                         .withInput("Sidechain 1", juce::AudioChannelSet::stereo(), false)
                         .withInput("Sidechain 2", juce::AudioChannelSet::stereo(), false)
                         .withInput("Sidechain 3", juce::AudioChannelSet::stereo(), false)
                         .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      apvts(*this, nullptr, "Parameters", nowave::createParameterLayout())
{
    params.bind(apvts);
    storeSidechainChannels(hostBusChannels());
    // Parameters -> emitters and raytracing settings of the engine (pushed now; polled between
    // prepareToPlay and releaseResources, P3-Q12).
    parameterBridge = std::make_unique<nowave::juce_adapter::ParameterBridge>(bridge.engine(),
                                                                              [this] { return currentSetup(); });
    apvts.state.setProperty(nowave::StateProps::roomSourceType, "none", nullptr);
    apvts.state.setProperty(nowave::StateProps::roomIdentifier, "", nullptr);
    // The device wish from the start (P5-04): setStateInformation always stores one, so a fresh
    // state without it would not be byte-stable over its first load.
    apvts.state.setProperty(nowave::StateProps::gpuDevice, juce::String(deviceWish.str()), nullptr);
    setLatencySamples(0);
}

NoWaveAudioProcessor::~NoWaveAudioProcessor()
{
    // The parameter thread first, then the simulation thread (the bridge member stops it).
    parameterBridge.reset();
}

const juce::String NoWaveAudioProcessor::getName() const
{
    return JucePlugin_Name;
}

bool NoWaveAudioProcessor::acceptsMidi() const { return false; }
bool NoWaveAudioProcessor::producesMidi() const { return false; }
bool NoWaveAudioProcessor::isMidiEffect() const { return false; }

double NoWaveAudioProcessor::getTailLengthSeconds() const
{
    // Length of the current IR, the same in seconds at every sample rate. Without an IR (before
    // the first one) the longest possible IR is reported: some hosts ask only on activation and
    // would cut the reverb tail otherwise.
    const double tail = bridge.engine().tailSeconds();
    return tail > 0.0 ? tail : nowave::kMaxIrSeconds;
}

int NoWaveAudioProcessor::getNumPrograms() { return 1; }
int NoWaveAudioProcessor::getCurrentProgram() { return 0; }
void NoWaveAudioProcessor::setCurrentProgram(int index) { juce::ignoreUnused(index); }
const juce::String NoWaveAudioProcessor::getProgramName(int index) { juce::ignoreUnused(index); return {}; }
void NoWaveAudioProcessor::changeProgramName(int index, const juce::String& newName) { juce::ignoreUnused(index, newName); }

void NoWaveAudioProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    setLatencySamples(0); // zero-latency convolution (P03)
    const auto buses = hostBusChannels();
    storeSidechainChannels(buses);
    const int outputs = std::clamp(getTotalNumOutputChannels(), 1, 2);
    // The current setup reaches the engine before its thread starts, so a change made while the
    // plugin was released is traced once.
    const Setup handedOver = currentSetup();
    parameterBridge->push();
    // Prepares the engine (a new rate re-synthesises the IR without a new trace) and starts the
    // simulation thread (again after releaseResources).
    const bool engineReady = reverbEngine.prepare(sampleRate, samplesPerBlock, buses, outputs);
    if (!engineReady)
        juce::Logger::writeToLog("NoWave: The engine does not support " + juce::String(sampleRate)
                                 + " Hz (44.1 to 192 kHz); only the dry signal passes.");
    else
        simulationRunning.store(true, std::memory_order_release);

    // A pass is due when the engine never traced (Idle) or one is running or was cancelled by
    // releaseResources (Computing; also the resynthesis at a new rate): an offline bounce waits
    // for it (P3-Q8). The count before the status, so a pass ending in between is not owed twice.
    const std::uint64_t passes = bridge.passCount();
    const auto status = bridge.engine().status().status;
    if (simulationRunning.load(std::memory_order_acquire)
        && (status == nowave::SimulationStatus::Idle || status == nowave::SimulationStatus::Computing))
        raiseTo(owedPasses, passes + 1);
    offlineSetup = handedOver;
    offlineRestart.store(true, std::memory_order_release);

    parameterBridge->start();
}

void NoWaveAudioProcessor::releaseResources()
{
    // P3-Q12: no thread runs while the host does not process. The parameters first, so nothing is
    // handed to the stopping engine; the IR stays and plays again after prepareToPlay.
    parameterBridge->stop();
    reverbEngine.release();
    simulationRunning.store(false, std::memory_order_release);
    reverbEngine.reset();
}

bool NoWaveAudioProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    if (layouts.inputBuses.size() != 1 + nowave::ParamIDs::kNumSidechains || layouts.outputBuses.size() != 1)
        return false;
    if (!monoOrStereo(layouts.getMainInputChannelSet()) || !monoOrStereo(layouts.getMainOutputChannelSet()))
        return false;
    for (int bus = 1; bus <= nowave::ParamIDs::kNumSidechains; ++bus)
    {
        const auto& set = layouts.getChannelSet(true, bus);
        if (!set.isDisabled() && !monoOrStereo(set))
            return false;
    }
    return true;
}

void NoWaveAudioProcessor::processorLayoutsChanged()
{
    // The parameter thread enables or disables the sidechain sources with its next poll.
    storeSidechainChannels(hostBusChannels());
}

nowave::juce_adapter::BusChannels NoWaveAudioProcessor::hostBusChannels() const
{
    const int busCount = getBusCount(true);
    nowave::juce_adapter::BusChannels buses;
    buses.main = std::clamp(busCount > 0 ? getChannelCountOfBus(true, 0) : 0, 1, 2);
    for (int n = 1; n <= nowave::ParamIDs::kNumSidechains; ++n)
        buses.sidechain[static_cast<std::size_t>(n - 1)] = std::clamp(n < busCount ? getChannelCountOfBus(true, n) : 0, 0, 2);
    return buses;
}

void NoWaveAudioProcessor::storeSidechainChannels(const nowave::juce_adapter::BusChannels& buses) noexcept
{
    for (std::size_t n = 0; n < sidechainChannels.size(); ++n)
        sidechainChannels[n].store(buses.sidechain[n], std::memory_order_relaxed);
}

Setup NoWaveAudioProcessor::currentSetup() const noexcept
{
    std::array<int, nowave::ParamIDs::kNumSidechains> widths {};
    for (std::size_t n = 0; n < widths.size(); ++n)
        widths[n] = sidechainChannels[n].load(std::memory_order_relaxed);
    Setup setup;
    setup.main = nowave::makeSimulationSetup(params);
    setup.groups = nowave::makeSidechainGroups(params, widths);
    return setup;
}

nowave::EmitterLayout NoWaveAudioProcessor::emitterSnapshot() const
{
    return nowave::juce_adapter::ParameterBridge::emittersOf(currentSetup());
}

void NoWaveAudioProcessor::expectPass() noexcept
{
    // Called before the handover. The pass that sees it ends after every pass counted now; one
    // that runs right now (and does not see it) may end first, and the settle window of
    // waitForSimulation() then still catches the pass that follows. Owing one more would wait 30 s
    // whenever the change joins a resynthesis or a pass still in its debounce.
    raiseTo(owedPasses, bridge.passCount() + 1);
    noteHandover();
    offlineRestart.store(true, std::memory_order_release); // a new room or device: start fresh
}

void NoWaveAudioProcessor::noteHandover() noexcept
{
    const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
    handoverPasses.store(bridge.passCount(), std::memory_order_relaxed);
    settleFrom.store(static_cast<std::int64_t>(now), std::memory_order_release);
}

bool NoWaveAudioProcessor::waitForSimulation(std::chrono::milliseconds timeout, const std::atomic<bool>* cancel)
{
    using Clock = std::chrono::steady_clock;
    const auto deadline = Clock::now() + std::max(timeout, std::chrono::milliseconds { 0 });
    auto settleStart = Clock::time_point(Clock::duration(settleFrom.load(std::memory_order_acquire)));
    std::uint64_t seen = bridge.passCount();
    // A pass ended since the last handover (or the last settled wait) at an unknown time: the
    // engine may start the next one now, so the settle window starts again.
    if (seen > std::max(handoverPasses.load(std::memory_order_relaxed), settledPasses.load(std::memory_order_relaxed)))
        settleStart = std::max(settleStart, Clock::now());
    for (;;)
    {
        if (cancel != nullptr && cancel->load(std::memory_order_acquire))
            return false;
        const std::uint64_t count = bridge.passCount();
        const auto now = Clock::now();
        if (count != seen)
        {
            seen = count;
            settleStart = std::max(settleStart, now); // the engine may start the next pass at once
        }
        const auto status = bridge.engine().status().status;
        if (!simulationRunning.load(std::memory_order_acquire))
            return status == nowave::SimulationStatus::Ready; // nothing will change
        Clock::time_point until;
        if (count < owedPasses.load(std::memory_order_acquire) || status == nowave::SimulationStatus::Computing)
            until = deadline; // a pass is owed or runs: wait for its end
        else if (now < settleStart + kSettle)
            until = std::min(deadline, Clock::time_point(settleStart + kSettle)); // one may still start
        else
        {
            settledPasses.store(count, std::memory_order_relaxed);
            return status == nowave::SimulationStatus::Ready;
        }
        if (now >= deadline)
            return false;
        bridge.waitForPass(count, std::chrono::ceil<std::chrono::milliseconds>(until - now), cancel);
    }
}

bool NoWaveAudioProcessor::waitReady(juce::AudioProcessor& processor, std::chrono::milliseconds timeout,
                                     const std::atomic<bool>& cancel)
{
    if (auto* plugin = dynamic_cast<NoWaveAudioProcessor*>(&processor))
        return plugin->waitForSimulation(timeout, &cancel);
    return true;
}

void NoWaveAudioProcessor::prepareOfflineBlock()
{
    // P3-Q8, not real-time (isNonRealtime): changed parameters are handed over here, at the block
    // they belong to, and an offline bounce waits for the IR (at most kOfflineWait) at its first
    // block after prepareToPlay, after a new room or device, and after a source change. Moving
    // sources and listeners (automation) are handed over without waiting, as in real time.
    const Setup setup = currentSetup();
    const bool restart = offlineRestart.exchange(false, std::memory_order_acq_rel);
    if (!offlineSetup || !sameSetup(*offlineSetup, setup))
    {
        if (restart || !offlineSetup || !sameStructure(*offlineSetup, setup))
            noteHandover();
        parameterBridge->push();
        offlineSetup = setup;
    }
    const auto settleTicks = std::chrono::duration_cast<std::chrono::steady_clock::duration>(kSettle).count();
    const bool awaiting = bridge.passCount() < owedPasses.load(std::memory_order_acquire)
                          || std::chrono::steady_clock::now().time_since_epoch().count()
                                 < settleFrom.load(std::memory_order_acquire) + settleTicks;
    if (!restart && !awaiting)
        return;
    if (!waitForSimulation(kOfflineWait))
        juce::Logger::writeToLog("NoWave: The offline render starts without a finished room (timeout or no IR).");
    // The new IR plays from the first sample, without warm-up and crossfade (one silent sample,
    // then reset()). Only when the bounce starts or the room or device changed: a reset in the
    // middle of a bounce would cut the reverb of the audio before; a source change crossfades as
    // in real time.
    if (restart)
        reverbEngine.skipFades(params);
}

void NoWaveAudioProcessor::processBlock(juce::AudioBuffer<float>& buffer,
                                        juce::MidiBuffer& midiMessages)
{
    juce::ignoreUnused(midiMessages);
    juce::ScopedNoDenormals noDenormals;

    // Output channels without an input channel (the inputs include the sidechains).
    const auto totalNumInputChannels  = getTotalNumInputChannels();
    const auto totalNumOutputChannels = getTotalNumOutputChannels();

    for (auto i = totalNumInputChannels; i < totalNumOutputChannels; ++i)
        buffer.clear(i, 0, buffer.getNumSamples());

    if (isNonRealtime())
        prepareOfflineBlock(); // may wait: allowed only offline (plan 11, P3-Q8)
    reverbEngine.processBlock(buffer, params);
}

bool NoWaveAudioProcessor::hasEditor() const { return true; }

juce::AudioProcessorEditor* NoWaveAudioProcessor::createEditor()
{
    return new NoWaveAudioProcessorEditor(*this);
}

void NoWaveAudioProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    try
    {
        // Any host thread (an autosave may run while the message thread edits the room, R5-N6):
        // the tree and the scene JSON are copied in one step under stateTreeMutex, and the current
        // room's settings go into the copy, so this thread never writes the shared tree.
        nowave::state::StateContent content;
        std::shared_ptr<const std::string> sceneJson;
        {
            const std::lock_guard<std::recursive_mutex> lock(stateTreeMutex);
            content.parameters = apvts.copyState();
            content.editorSize = editorSize;
            const std::lock_guard<std::mutex> meshLock(roomMeshMutex);
            sceneJson = roomSceneJson;
        }
        storeRoomAudioSettings(content.parameters);
        // Byte-stable from the first save on (P5-04): every value is written as the fixed point of
        // its parameter, the value a load gives the parameter back. Before its first change the
        // APVTS holds a value that is not (e.g. 999.99994 for a skewed 1000 Hz default), and a load
        // that restores the room settings would turn it into 1000 for the next save.
        for (auto child : content.parameters)
        {
            if (!child.hasType("PARAM"))
                continue;
            // Every parameter with its value: the APVTS leaves a PARAM without value until the
            // parameter changes, and a state without the value would load the default of a later
            // version instead of this one.
            const auto id = child.getProperty("id").toString();
            const auto* parameter = apvts.getParameter(id);
            if (parameter == nullptr)
                continue;
            const float value = child.hasProperty("value") ? static_cast<float>(child.getProperty("value"))
                                                           : apvts.getRawParameterValue(id)->load();
            child.setProperty("value", canonicalValue(*parameter, value), nullptr);
        }
        // The stored settings of the other rooms as well (the current room's are canonical already):
        // the value a switch to that room would restore. Other attributes stay as they are.
        for (auto room : content.parameters.getChildWithName(kRoomSettingsRoot))
            for (const auto* parameterId : kRoomAudioParameterIds)
            {
                const juce::Identifier property(parameterId);
                if (const auto* parameter = apvts.getParameter(parameterId); parameter != nullptr && room.hasProperty(property))
                    room.setProperty(property, canonicalValue(*parameter, static_cast<float>(room.getProperty(property))),
                                     nullptr);
            }
        content.gpuDevice = content.parameters.getProperty(nowave::StateProps::gpuDevice).toString();
        content.room.type = nowave::state::roomTypeFromKey(
                                content.parameters.getProperty(nowave::StateProps::roomSourceType).toString())
                                .value_or(RoomType::None);
        content.room.identifier = content.parameters.getProperty(nowave::StateProps::roomIdentifier).toString();
        if (content.room.type == RoomType::Scene && sceneJson != nullptr)
            content.room.sceneJson = *sceneJson;
        juce::StringArray warnings;
        destData = nowave::state::writeState(content, &warnings);
        for (const auto& warning : warnings)
            juce::Logger::writeToLog("NoWave: " + warning);
    }
    catch (...)
    {
        destData.reset(); // nothing reaches the host
        juce::Logger::writeToLog("NoWave: The state could not be written (out of memory).");
    }
}

void NoWaveAudioProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    // The blob comes from the host or a file and counts as hostile (plan 11): readState() checks
    // it before anything is parsed, and nothing is thrown to the host. A rejected blob leaves the
    // state as it is.
    try
    {
        if (data == nullptr || sizeInBytes <= 0)
            return;
        auto read = nowave::state::readState(data, static_cast<std::size_t>(sizeInBytes));
        for (const auto& warning : read.warnings)
            juce::Logger::writeToLog("NoWave: " + warning);
        if (!read.ok)
            return;

        juce::ValueTree state(apvts.state.getType());
        state.copyPropertiesAndChildrenFrom(read.content.parameters, nullptr);
        // Parameters of a newer version are dropped, so the state holds this version's ids only.
        for (int i = state.getNumChildren(); --i >= 0;)
        {
            const auto child = state.getChild(i);
            if (child.hasType("PARAM") && apvts.getParameter(child.getProperty("id").toString()) == nullptr)
                state.removeChild(i, nullptr);
        }
        auto& room = read.content.room;
        state.setProperty(nowave::StateProps::roomSourceType, juce::String(nowave::state::roomTypeKey(room.type)), nullptr);
        state.setProperty(nowave::StateProps::roomIdentifier, room.identifier, nullptr);
        if (read.content.gpuDevice.isNotEmpty())
            state.setProperty(nowave::StateProps::gpuDevice, read.content.gpuDevice, nullptr);
        auto sceneJson = room.type == RoomType::Scene ? std::make_shared<const std::string>(std::move(room.sceneJson))
                                                      : nullptr;
        {
            // Tree and scene JSON in one step for getStateInformation on another thread (R5-N6).
            const std::lock_guard<std::recursive_mutex> lock(stateTreeMutex);
            {
                const std::lock_guard<std::mutex> meshLock(roomMeshMutex);
                roomSceneJson = std::move(sceneJson);
            }
            // A state without a (valid) editor size leaves the size as it is (P5-04).
            if (read.content.editorSize)
                editorSize = read.content.editorSize;
            apvts.replaceState(state);
        }
        // Stores the id again, so a legacy device name becomes a DeviceId.
        setDevice(getDevice());
        restoreRoomFromState();
    }
    catch (...)
    {
        juce::Logger::writeToLog("NoWave: The state could not be applied (out of memory).");
    }
}

void NoWaveAudioProcessor::setDevice(const nowave::DeviceId& device)
{
    {
        const std::lock_guard<std::recursive_mutex> lock(stateTreeMutex);
        apvts.state.setProperty(nowave::StateProps::gpuDevice, juce::String(device.str()), nullptr);
    }
    if (!(device == deviceWish))
    {
        expectPass(); // a new device always traces (it is never a skipped round)
        deviceWish = device;
    }
    bridge.engine().setDevice(device);
}

nowave::DeviceId NoWaveAudioProcessor::getDevice() const
{
    std::string stored;
    {
        const std::lock_guard<std::recursive_mutex> lock(stateTreeMutex);
        stored = apvts.state.getProperty(nowave::StateProps::gpuDevice).toString().toStdString();
    }
    if (stored.empty() || nowave::DeviceId::parse(stored))
        return nowave::deviceIdFromSetting(stored, {});
    // Legacy state (before P06) stored the GPU name: mapped by name, otherwise automatic.
    return nowave::deviceIdFromSetting(stored, nowave::Engine::listDevices());
}

void NoWaveAudioProcessor::setEditorSize(int width, int height)
{
    const std::lock_guard<std::recursive_mutex> lock(stateTreeMutex);
    editorSize = nowave::state::clampEditorSize(width, height);
}

std::optional<std::pair<int, int>> NoWaveAudioProcessor::getEditorSize() const
{
    const std::lock_guard<std::recursive_mutex> lock(stateTreeMutex);
    return editorSize;
}

nowave::EngineStatus NoWaveAudioProcessor::getEngineStatus() const
{
    return bridge.engine().status();
}

juce::String NoWaveAudioProcessor::getActiveDeviceName() const
{
    const auto status = getEngineStatus();
    return status.activeDevice ? juce::String::fromUTF8(status.activeDevice->name.c_str()) : juce::String();
}

bool NoWaveAudioProcessor::isDeviceFallbackActive() const
{
    return getEngineStatus().fallbackActive;
}

nowave::SimulationStatus NoWaveAudioProcessor::getSimulationStatus() const
{
    return getEngineStatus().status;
}

void NoWaveAudioProcessor::setRoomMesh(std::shared_ptr<const nowave::RoomMesh> mesh,
                                       const juce::String& sourceType,
                                       const juce::String& identifier,
                                       const std::vector<std::string>& loaderWarnings)
{
    PreparedRoom room;
    room.mesh = std::move(mesh);
    room.hints = loaderHints(loaderWarnings);
    switchRoom(std::move(room), sourceType, identifier, false);
}

void NoWaveAudioProcessor::switchRoom(PreparedRoom room, const juce::String& sourceType,
                                      const juce::String& identifier, bool keepRoomSettings,
                                      std::shared_ptr<const std::string> sceneJson)
{
    {
        // One step for getStateInformation on a host thread (R5-N6): the old room's settings are
        // stored, the tree names the new room and a scene room's JSON is in place. Nothing in here
        // calls the host.
        const std::lock_guard<std::recursive_mutex> lock(stateTreeMutex);
        storeRoomAudioSettings(apvts.state);
        apvts.state.setProperty(nowave::StateProps::roomSourceType, sourceType, nullptr);
        apvts.state.setProperty(nowave::StateProps::roomIdentifier, identifier, nullptr);
        if (sceneJson != nullptr)
        {
            const std::lock_guard<std::mutex> meshLock(roomMeshMutex);
            roomSceneJson = std::move(sceneJson);
        }
        // A preset becomes a scene (P4-Q4): the listener keeps every value, and an entry an older
        // edit left under the scene's key must not bring back older values.
        if (keepRoomSettings)
            storeRoomAudioSettings(apvts.state);
    }
    if (!keepRoomSettings)
        restoreRoomAudioSettings(sourceType, identifier);
    room.roomFile = room.mesh != nullptr && sourceType == nowave::state::roomTypeKey(RoomType::File);
    applyRoom(std::move(room), {});

    // Only the room changed (no parameter, unless room settings were restored): without this the
    // host would not mark the project as changed.
    updateHostDisplay(juce::AudioProcessorListener::ChangeDetails().withNonParameterStateChanged(true));
}

void NoWaveAudioProcessor::applyRoom(PreparedRoom room, const juce::String& problem)
{
    // The restored emitter positions reach the engine before the room, so the room is traced once.
    parameterBridge->push();
    auto mesh = room.mesh;
    bool changed = false;
    {
        const std::lock_guard<std::mutex> lock(roomMeshMutex);
        changed = activeRoomMesh != mesh;
        activeRoomMesh = mesh;
        roomScene = std::move(room.scene);
        roomFurniture = std::move(room.furniture);
        roomHints = std::move(room.hints);
        roomIsFile = room.roomFile;
        roomProblem = problem;
        ++roomGeneration;
    }
    if (changed)
        expectPass(); // another room is always traced (the scene pointer differs)
    bridge.engine().setScene(std::move(mesh));
}

juce::Result NoWaveAudioProcessor::buildRoom(const nowave::SceneDocument& scene, PreparedRoom& room)
{
    auto built = nowave::buildScene(scene);
    if (!built.ok() || built.value->mesh == nullptr)
        return juce::Result::fail(firstError(built.diagnostics));
    room.mesh = std::move(built.value->mesh);
    room.scene = std::make_shared<const nowave::SceneDocument>(scene);
    room.furniture = std::make_shared<const std::vector<nowave::FurnitureInstance>>(std::move(built.value->furniture));
    room.hints = buildHints(built.value->warnings);
    return juce::Result::ok();
}

std::pair<juce::String, juce::String> NoWaveAudioProcessor::roomKeyOfState() const
{
    const std::lock_guard<std::recursive_mutex> lock(stateTreeMutex);
    return { apvts.state.getProperty(nowave::StateProps::roomSourceType).toString(),
             apvts.state.getProperty(nowave::StateProps::roomIdentifier).toString() };
}

void NoWaveAudioProcessor::storeRoomAudioSettings(juce::ValueTree& tree) const
{
    const auto sourceType = tree.getProperty(nowave::StateProps::roomSourceType).toString();
    const auto identifier = tree.getProperty(nowave::StateProps::roomIdentifier).toString();
    if (sourceType.isEmpty() || sourceType == "none" || identifier.isEmpty())
        return;

    auto settingsRoot = tree.getChildWithName(kRoomSettingsRoot);
    if (!settingsRoot.isValid())
    {
        settingsRoot = juce::ValueTree(kRoomSettingsRoot);
        tree.addChild(settingsRoot, -1, nullptr);
    }

    const auto roomKey = makeRoomSettingsKey(sourceType, identifier);
    juce::ValueTree roomSettings;
    for (int i = 0; i < settingsRoot.getNumChildren(); ++i)
    {
        const auto candidate = settingsRoot.getChild(i);
        if (candidate.getType() == kRoomSettingsChild &&
            candidate.getProperty(kRoomSettingsKey).toString() == roomKey)
        {
            roomSettings = candidate;
            break;
        }
    }

    if (!roomSettings.isValid())
    {
        roomSettings = juce::ValueTree(kRoomSettingsChild);
        roomSettings.setProperty(kRoomSettingsKey, roomKey, nullptr);
        settingsRoot.addChild(roomSettings, -1, nullptr);
    }

    // As the fixed point of each parameter (P5-04): the value a restore of this room gives back.
    for (const auto* parameterId : kRoomAudioParameterIds)
    {
        const auto* parameter = apvts.getParameter(parameterId);
        const auto* value = apvts.getRawParameterValue(parameterId);
        if (parameter != nullptr && value != nullptr)
            roomSettings.setProperty(juce::Identifier(parameterId),
                                     canonicalValue(*parameter, value->load(std::memory_order_relaxed)), nullptr);
    }
}

float NoWaveAudioProcessor::canonicalValue(const juce::RangedAudioParameter& parameter, float value) noexcept
{
    return parameter.convertFrom0to1(parameter.convertTo0to1(value));
}

void NoWaveAudioProcessor::restoreRoomAudioSettings(
    const juce::String& sourceType,
    const juce::String& identifier)
{
    // Read under stateTreeMutex, applied after it: setValueNotifyingHost calls the host, which may
    // hold its own lock while another of its threads waits in getStateInformation (R5-N6).
    std::vector<std::pair<juce::RangedAudioParameter*, float>> stored;
    {
        const std::lock_guard<std::recursive_mutex> lock(stateTreeMutex);
        const auto settingsRoot = apvts.state.getChildWithName(kRoomSettingsRoot);
        const auto roomKey = makeRoomSettingsKey(sourceType, identifier);
        for (int i = 0; i < settingsRoot.getNumChildren(); ++i)
        {
            const auto roomSettings = settingsRoot.getChild(i);
            if (roomSettings.getType() != kRoomSettingsChild ||
                roomSettings.getProperty(kRoomSettingsKey).toString() != roomKey)
                continue;

            for (const auto* parameterId : kRoomAudioParameterIds)
            {
                const juce::Identifier property(parameterId);
                auto* parameter = apvts.getParameter(parameterId);
                if (parameter != nullptr && roomSettings.hasProperty(property))
                    stored.emplace_back(parameter, static_cast<float>(roomSettings.getProperty(property)));
            }
            break;
        }
    }
    for (const auto& [parameter, value] : stored)
        parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
}

juce::Result NoWaveAudioProcessor::setRoomScene(const nowave::SceneDocument& scene)
{
    try
    {
        PreparedRoom room;
        if (const auto built = buildRoom(scene, room); built.failed())
            return juce::Result::fail("The scene cannot be built: " + built.getErrorMessage());
        auto json = std::make_shared<const std::string>(nowave::writeSceneJson(scene));
        if (json->size() > nowave::kSceneJsonMaxBytes)
            return juce::Result::fail("The scene is larger than 4 MiB and cannot be stored in the plugin state.");
        switchRoom(std::move(room), nowave::state::roomTypeKey(RoomType::Scene), sceneIdentifier(scene), false,
                   std::move(json));
        return juce::Result::ok();
    }
    catch (...)
    {
        return juce::Result::fail("The scene cannot be loaded (out of memory).");
    }
}

juce::Result NoWaveAudioProcessor::loadRoomPreset(nowave::RoomPresetId preset)
{
    try
    {
        const auto document = nowave::RoomPresets::sceneDocument(preset);
        if (!document.ok())
            return juce::Result::fail("The room preset cannot be loaded: " + firstError(document.diagnostics));
        PreparedRoom room;
        if (const auto built = buildRoom(*document.value, room); built.failed())
            return juce::Result::fail("The room preset cannot be built: " + built.getErrorMessage());
        switchRoom(std::move(room), nowave::state::roomTypeKey(RoomType::Preset), nowave::RoomPresets::toKey(preset),
                   false);
        return juce::Result::ok();
    }
    catch (...)
    {
        return juce::Result::fail("The room preset cannot be loaded (out of memory).");
    }
}

std::shared_ptr<const nowave::RoomMesh> NoWaveAudioProcessor::getRoomMesh() const
{
    const std::lock_guard<std::mutex> lock(roomMeshMutex);
    return activeRoomMesh;
}

nowave::RoomView NoWaveAudioProcessor::getRoomView() const
{
    nowave::RoomView view;
    // Before the lock: the engine's status takes its own mutex, which never nests with roomMeshMutex.
    const bool roomOpen = bridge.engine().status().roomOpen;
    const std::lock_guard<std::mutex> lock(roomMeshMutex);
    view.mesh = activeRoomMesh;
    view.furniture = roomFurniture;
    view.editable = roomScene != nullptr;
    view.furnishingEnabled = roomScene != nullptr && roomScene->furnishing.enabled;
    view.generation = roomGeneration;
    view.hints = roomHints;
    if (roomOpen && activeRoomMesh != nullptr)
        view.hints.push_back("The room is not a closed, consistently wound surface, so its reverberation ends "
                             "with the traced reflections and sounds clearly shorter. Close the gaps and turn "
                             "flipped faces round in the room file.");
    if (roomProblem.isNotEmpty())
        view.hints.push_back(roomProblem + ".");
    view.scene = roomScene;
    if (activeRoomMesh == nullptr)
        view.block = nowave::RoomEditBlock::noRoom;
    else if (roomScene != nullptr)
        view.block = nowave::RoomEditBlock::none;
    else
        view.block = roomIsFile ? nowave::RoomEditBlock::roomFile : nowave::RoomEditBlock::notEditableSource;
    return view;
}

juce::Result NoWaveAudioProcessor::editRoom(const nowave::RoomEdit& edit, std::string* addedId)
{
    if (addedId != nullptr)
        addedId->clear();
    try
    {
        std::shared_ptr<const nowave::SceneDocument> current;
        std::shared_ptr<const std::vector<nowave::FurnitureInstance>> furniture;
        {
            const std::lock_guard<std::mutex> lock(roomMeshMutex);
            current = roomScene;
            furniture = roomFurniture;
        }
        const auto type = nowave::state::roomTypeFromKey(roomKeyOfState().first).value_or(RoomType::None);
        if (type == RoomType::File)
            return juce::Result::fail("Only the furniture of a room preset or a scene can be changed, not that of a "
                                      "room file.");
        // No room, a preset or scene of a state that could not be built (no room, R5-N4), or a
        // mesh set without its document (setRoomMesh).
        if (current == nullptr || (type != RoomType::Preset && type != RoomType::Scene))
            return juce::Result::fail("The room has no scene to change.");

        nowave::SceneDocument document = *current;
        std::string newPiece; // Add: the id of the new piece
        switch (edit.kind)
        {
            case nowave::RoomEdit::Kind::Move:
            case nowave::RoomEdit::Kind::Remove:
            {
                // Only pieces the room has: SceneEdit would keep an unknown id as an override.
                if (!hasPiece(furniture.get(), edit.id))
                    return juce::Result::fail("The room has no such piece of furniture.");
                const auto changed = edit.kind == nowave::RoomEdit::Kind::Move
                                         ? nowave::moveFurniture(document, edit.id, edit.transform)
                                         : nowave::removeFurniture(document, edit.id);
                if (!changed.ok())
                    return juce::Result::fail("The furniture cannot be changed: " + firstError(changed.diagnostics));
                break;
            }
            case nowave::RoomEdit::Kind::SetFurnishing:
                document.furnishing.enabled = edit.enabled;
                break;
            case nowave::RoomEdit::Kind::Reset:
                nowave::resetFurniture(document);
                break;
            case nowave::RoomEdit::Kind::Add:
            {
                // buildScene ignores added pieces while the furnishing is off: the piece would not
                // be in the room.
                if (!document.furnishing.enabled)
                    return juce::Result::fail("The furnishing is off: switch it on to add furniture.");
                auto added = nowave::addFurniture(document, edit.item, edit.transform);
                if (!added.ok() || !added.value)
                    return juce::Result::fail("The furniture cannot be added: " + firstError(added.diagnostics));
                newPiece = std::move(*added.value);
                break;
            }
        }

        // The canonical JSON is what the state stores: equal JSON means nothing to change (a
        // preset stays a preset, invariant 2), and its size is the limit of the state. A reset
        // scene that is a preset's document again becomes that preset (P5-Q8), also when the reset
        // changed nothing in the document.
        auto json = std::make_shared<const std::string>(nowave::writeSceneJson(document));
        const auto preset = edit.kind == nowave::RoomEdit::Kind::Reset && type == RoomType::Scene
                                ? presetWithDocument(*json)
                                : std::optional<nowave::RoomPresetId> {};
        if (!preset && *json == nowave::writeSceneJson(*current))
            return juce::Result::ok();
        if (json->size() > nowave::kSceneJsonMaxBytes)
            return juce::Result::fail("The changed scene would be larger than 4 MiB and cannot be stored in the plugin "
                                      "state.");
        PreparedRoom room;
        if (const auto built = buildRoom(document, room); built.failed())
            return juce::Result::fail("The changed room cannot be built: " + built.getErrorMessage());

        if (preset)
        {
            // P5-Q8: the preset again (type "preset", its key), the room settings go with it as at
            // the first change; the state no longer embeds the scene.
            switchRoom(std::move(room), nowave::state::roomTypeKey(RoomType::Preset), nowave::RoomPresets::toKey(*preset),
                       true);
            return juce::Result::ok();
        }
        if (type == RoomType::Preset)
        {
            // The first change of a preset: it becomes a scene, the room settings go with it.
            switchRoom(std::move(room), nowave::state::roomTypeKey(RoomType::Scene), sceneIdentifier(document), true,
                       std::move(json));
        }
        else
        {
            {
                const std::lock_guard<std::mutex> lock(roomMeshMutex);
                roomSceneJson = std::move(json);
            }
            // A scene: only the mesh changes; no room setting is saved or restored, so no parameter
            // reaches the host, only the notice that the state changed.
            applyRoom(std::move(room), {});
            updateHostDisplay(juce::AudioProcessorListener::ChangeDetails().withNonParameterStateChanged(true));
        }
        if (addedId != nullptr)
            *addedId = std::move(newPiece);
        return juce::Result::ok();
    }
    catch (...)
    {
        return juce::Result::fail("The room cannot be changed (out of memory).");
    }
}

std::shared_ptr<const std::vector<nowave::RaySegment>>
NoWaveAudioProcessor::getRayPathsSnapshot() const
{
    return bridge.engine().rayPaths();
}

void NoWaveAudioProcessor::restoreRoomFromState()
{
    const auto [sourceType, identifier] = roomKeyOfState();

    const auto type = nowave::state::roomTypeFromKey(sourceType).value_or(RoomType::None);

    PreparedRoom restored;
    juce::String problem;  // short reason without a path, for getRoomProblem()
    try
    {
        if (type == RoomType::Preset)
        {
            // The preset's scene document, built once (the mesh of RoomPresets::createMesh): the
            // room is editable and its furniture known (P4-05b).
            if (const auto presetId = nowave::RoomPresets::fromKey(identifier.toStdString()))
            {
                const auto document = nowave::RoomPresets::sceneDocument(*presetId);
                if (!document.ok() || buildRoom(*document.value, restored).failed())
                {
                    restored = {};
                    problem = "The room preset of the state cannot be built";
                }
            }
            else
                problem = "The room preset of the state is unknown";
        }
        else if (type == RoomType::File && identifier.isNotEmpty())
        {
            // F10/P3-11b: the path comes from a foreign state, so only a local absolute path to a
            // regular file is opened (no UNC, device names, streams, links leading outside). A
            // rejected path leaves no room; the log names the reason, never the path. The loader
            // checks the OBJ's mtllib names the same way (P3-11c) and reports them as warnings.
            const auto checked = nowave::checkForeignFilePath(nowave::pathFromUtf8(identifier.toStdString()));
            if (!checked.allowed())
            {
                juce::Logger::writeToLog(juce::String("NoWave: The room file of the state is not loaded: ")
                                         + nowave::describe(checked.problem) + ".");
                problem = juce::String("The room file of the state was refused (local absolute paths only): ")
                          + nowave::describe(checked.problem);
            }
            else
            {
                const auto result = nowave::SceneFileLoader::loadFromFile(checked.path);
                for (const auto& warning : result.warnings)
                    juce::Logger::writeToLog("NoWave: " + juce::String::fromUTF8(warning.c_str()));
                if (result.success)
                {
                    restored.mesh = result.mesh;
                    restored.hints = loaderHints(result.warnings);
                    restored.roomFile = true;
                }
                else
                    problem = "The room file of the state could not be read";
            }
        }
        else if (type == RoomType::Scene)
        {
            std::shared_ptr<const std::string> json;
            {
                const std::lock_guard<std::mutex> lock(roomMeshMutex);
                json = roomSceneJson;
            }
            // The embedded JSON goes through the hardened parser (JsonGuard limits, A-3). A scene
            // that does not build leaves no room but stays in the state, like a missing file.
            auto parsed = json != nullptr ? nowave::parseSceneJson(*json) : nowave::Result<nowave::SceneDocument> {};
            if (!parsed.ok())
            {
                juce::Logger::writeToLog("NoWave: The scene of the state cannot be read: " + firstError(parsed.diagnostics));
                problem = "The room scene of the state cannot be read";
            }
            // Built, the document with its overrides becomes the room's (P4-Q4): the furniture
            // stands where it was saved and the room can be edited on.
            else if (const auto built = buildRoom(*parsed.value, restored); built.failed())
            {
                restored = {};
                juce::Logger::writeToLog("NoWave: The scene of the state cannot be built: " + built.getErrorMessage());
                problem = "The room scene of the state cannot be built";
            }
        }
    }
    catch (...)
    {
        restored = {}; // e.g. a path the file system rejects: no room, no exception to the host
        juce::Logger::writeToLog("NoWave: The room of the state cannot be loaded.");
        problem = "The room of the state cannot be loaded";
    }

    restoreRoomAudioSettings(sourceType, identifier);
    applyRoom(std::move(restored), problem);
}

juce::String NoWaveAudioProcessor::getRoomProblem() const
{
    const std::lock_guard<std::mutex> lock(roomMeshMutex);
    return roomProblem;
}

juce::String NoWaveAudioProcessor::roomProblemOf(juce::AudioProcessor& processor)
{
    if (auto* plugin = dynamic_cast<NoWaveAudioProcessor*>(&processor))
        return plugin->getRoomProblem();
    return {};
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new NoWaveAudioProcessor();
}
