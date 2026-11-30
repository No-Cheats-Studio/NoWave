#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "state/StateFormat.h"

#include <nowave/generator/GeneratorLimits.h>
#include <nowave/generator/SceneBuilder.h>
#include <nowave/generator/SceneJson.h>
#include <nowave/scene/PathPolicy.h>
#include <nowave/scene/RoomPresets.h>
#include <nowave/scene/SceneFileLoader.h>
#include <nowave/types.h>

#include <algorithm>
#include <array>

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
        saveCurrentRoomAudioSettings();
        nowave::state::StateContent content;
        content.parameters = apvts.copyState();
        // Every parameter with its value: the APVTS leaves a PARAM without value until the
        // parameter changes, and a state without the value would load the default of a later
        // version instead of this one.
        for (auto child : content.parameters)
            if (child.hasType("PARAM") && !child.hasProperty("value"))
                if (const auto* raw = apvts.getRawParameterValue(child.getProperty("id").toString()))
                    child.setProperty("value", raw->load(), nullptr);
        content.gpuDevice = content.parameters.getProperty(nowave::StateProps::gpuDevice).toString();
        content.room.type = nowave::state::roomTypeFromKey(
                                content.parameters.getProperty(nowave::StateProps::roomSourceType).toString())
                                .value_or(RoomType::None);
        content.room.identifier = content.parameters.getProperty(nowave::StateProps::roomIdentifier).toString();
        if (content.room.type == RoomType::Scene)
        {
            const std::lock_guard<std::mutex> lock(roomMeshMutex);
            if (roomSceneJson != nullptr)
                content.room.sceneJson = *roomSceneJson;
        }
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
        {
            const std::lock_guard<std::mutex> lock(roomMeshMutex);
            roomSceneJson = room.type == RoomType::Scene ? std::make_shared<const std::string>(std::move(room.sceneJson))
                                                         : nullptr;
        }
        apvts.replaceState(state);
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
    apvts.state.setProperty(nowave::StateProps::gpuDevice, juce::String(device.str()), nullptr);
    if (!(device == deviceWish))
    {
        expectPass(); // a new device always traces (it is never a skipped round)
        deviceWish = device;
    }
    bridge.engine().setDevice(device);
}

nowave::DeviceId NoWaveAudioProcessor::getDevice() const
{
    const auto stored = apvts.state.getProperty(nowave::StateProps::gpuDevice).toString().toStdString();
    if (stored.empty() || nowave::DeviceId::parse(stored))
        return nowave::deviceIdFromSetting(stored, {});
    // Legacy state (before P06) stored the GPU name: mapped by name, otherwise automatic.
    return nowave::deviceIdFromSetting(stored, nowave::Engine::listDevices());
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
                                       const juce::String& identifier)
{
    saveCurrentRoomAudioSettings();
    restoreRoomAudioSettings(sourceType, identifier);
    applyRoomMesh(std::move(mesh));
    {
        const std::lock_guard<std::mutex> lock(roomMeshMutex);
        roomProblem = juce::String();
    }

    apvts.state.setProperty(nowave::StateProps::roomSourceType, sourceType, nullptr);
    apvts.state.setProperty(nowave::StateProps::roomIdentifier, identifier, nullptr);
}

void NoWaveAudioProcessor::applyRoomMesh(std::shared_ptr<const nowave::RoomMesh> mesh)
{
    // The restored emitter positions reach the engine before the room, so the room is traced once.
    parameterBridge->push();
    bool changed = false;
    {
        const std::lock_guard<std::mutex> lock(roomMeshMutex);
        changed = activeRoomMesh != mesh;
        activeRoomMesh = mesh;
    }
    if (changed)
        expectPass(); // another room is always traced (the scene pointer differs)
    bridge.engine().setScene(std::move(mesh));
}

void NoWaveAudioProcessor::saveCurrentRoomAudioSettings()
{
    const auto sourceType = apvts.state.getProperty(nowave::StateProps::roomSourceType).toString();
    const auto identifier = apvts.state.getProperty(nowave::StateProps::roomIdentifier).toString();
    if (sourceType.isEmpty() || sourceType == "none" || identifier.isEmpty())
        return;

    auto settingsRoot = apvts.state.getChildWithName(kRoomSettingsRoot);
    if (!settingsRoot.isValid())
    {
        settingsRoot = juce::ValueTree(kRoomSettingsRoot);
        apvts.state.addChild(settingsRoot, -1, nullptr);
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

    for (const auto* parameterId : kRoomAudioParameterIds)
    {
        if (const auto* value = apvts.getRawParameterValue(parameterId))
            roomSettings.setProperty(juce::Identifier(parameterId),
                                    value->load(std::memory_order_relaxed),
                                    nullptr);
    }
}

void NoWaveAudioProcessor::restoreRoomAudioSettings(
    const juce::String& sourceType,
    const juce::String& identifier)
{
    const auto settingsRoot = apvts.state.getChildWithName(kRoomSettingsRoot);
    if (!settingsRoot.isValid())
        return;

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
            {
                const float value = static_cast<float>(roomSettings.getProperty(property));
                parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
            }
        }
        return;
    }
}

juce::Result NoWaveAudioProcessor::setRoomScene(const nowave::SceneDocument& scene)
{
    try
    {
        auto built = nowave::buildScene(scene);
        if (!built.ok() || built.value->mesh == nullptr)
            return juce::Result::fail("The scene cannot be built: " + firstError(built.diagnostics));
        auto json = std::make_shared<const std::string>(nowave::writeSceneJson(scene));
        if (json->size() > nowave::kSceneJsonMaxBytes)
            return juce::Result::fail("The scene is larger than 4 MiB and cannot be stored in the plugin state.");
        {
            const std::lock_guard<std::mutex> lock(roomMeshMutex);
            roomSceneJson = std::move(json);
        }
        setRoomMesh(std::move(built.value->mesh), nowave::state::roomTypeKey(RoomType::Scene), sceneIdentifier(scene));
        return juce::Result::ok();
    }
    catch (...)
    {
        return juce::Result::fail("The scene cannot be loaded (out of memory).");
    }
}

std::shared_ptr<const nowave::RoomMesh> NoWaveAudioProcessor::getRoomMesh() const
{
    const std::lock_guard<std::mutex> lock(roomMeshMutex);
    return activeRoomMesh;
}

std::shared_ptr<const std::vector<nowave::RaySegment>>
NoWaveAudioProcessor::getRayPathsSnapshot() const
{
    return bridge.engine().rayPaths();
}

void NoWaveAudioProcessor::restoreRoomFromState()
{
    const auto sourceType = apvts.state.getProperty(nowave::StateProps::roomSourceType).toString();
    const auto identifier = apvts.state.getProperty(nowave::StateProps::roomIdentifier).toString();

    const auto type = nowave::state::roomTypeFromKey(sourceType).value_or(RoomType::None);

    std::shared_ptr<const nowave::RoomMesh> restored;
    juce::String problem;  // short reason without a path, for getRoomProblem()
    try
    {
        if (type == RoomType::Preset)
        {
            if (const auto presetId = nowave::RoomPresets::fromKey(identifier.toStdString()))
                restored = nowave::RoomPresets::createMesh(*presetId);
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
                    restored = result.mesh;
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
            else if (auto built = nowave::buildScene(*parsed.value); built.ok() && built.value->mesh != nullptr)
                restored = std::move(built.value->mesh);
            else
            {
                juce::Logger::writeToLog("NoWave: The scene of the state cannot be built: " + firstError(built.diagnostics));
                problem = "The room scene of the state cannot be built";
            }
        }
    }
    catch (...)
    {
        restored = nullptr; // e.g. a path the file system rejects: no room, no exception to the host
        juce::Logger::writeToLog("NoWave: The room of the state cannot be loaded.");
        problem = "The room of the state cannot be loaded";
    }

    restoreRoomAudioSettings(sourceType, identifier);
    applyRoomMesh(std::move(restored));
    const std::lock_guard<std::mutex> lock(roomMeshMutex);
    roomProblem = problem;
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
