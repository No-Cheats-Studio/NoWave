#include "PluginProcessor.h"
#include "PluginEditor.h"

#include <nowave/scene/RoomPresets.h>
#include <nowave/scene/SceneFileLoader.h>
#include <nowave/types.h>

#include <algorithm>
#include <array>

namespace
{
constexpr std::array<const char*, 26> kRoomAudioParameterIds {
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
    nowave::ParamIDs::dryWet
};

const juce::Identifier kRoomSettingsRoot { "RoomAudioSettings" };
const juce::Identifier kRoomSettingsChild { "Room" };
const juce::Identifier kRoomSettingsKey { "roomKey" };

juce::String makeRoomSettingsKey(const juce::String& sourceType,
                                 const juce::String& identifier)
{
    return sourceType + "|" + identifier;
}
} // namespace

NoWaveAudioProcessor::NoWaveAudioProcessor()
    : AudioProcessor(BusesProperties()
                         .withInput("Input", juce::AudioChannelSet::stereo(), true)
                         .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      apvts(*this, nullptr, "Parameters", nowave::createParameterLayout())
{
    params.bind(apvts);
    // Parameters -> emitters and raytracing settings of the engine (pushed now, then polled).
    parameterBridge = std::make_unique<nowave::juce_adapter::ParameterBridge>(
        bridge.engine(), [this] { return nowave::makeSimulationSetup(params); });
    parameterBridge->start(); // P3-07: no thread in the constructor any more; P3-08 ties it to prepare/release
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
    parameterBridge->push();
    const int inputs = std::clamp(getTotalNumInputChannels(), 1, 2);
    const int outputs = std::clamp(getTotalNumOutputChannels(), 1, 2);
    // Prepares the engine (a new rate re-synthesises the IR without a new trace) and starts the
    // simulation thread, which keeps running until the processor is destroyed.
    if (!reverbEngine.prepare(sampleRate, samplesPerBlock, inputs, outputs))
        juce::Logger::writeToLog("NoWave: The engine does not support " + juce::String(sampleRate)
                                 + " Hz (44.1 to 192 kHz); only the dry signal passes.");
}

void NoWaveAudioProcessor::releaseResources()
{
    reverbEngine.reset();
}

// Input and output independently mono or stereo (phase-1 P11).
bool NoWaveAudioProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    const auto supported = [](const juce::AudioChannelSet& set)
    { return set == juce::AudioChannelSet::mono() || set == juce::AudioChannelSet::stereo(); };
    return supported(layouts.getMainInputChannelSet()) && supported(layouts.getMainOutputChannelSet());
}

void NoWaveAudioProcessor::processBlock(juce::AudioBuffer<float>& buffer,
                                        juce::MidiBuffer& midiMessages)
{
    juce::ignoreUnused(midiMessages);
    juce::ScopedNoDenormals noDenormals;

    const auto totalNumInputChannels  = getTotalNumInputChannels();
    const auto totalNumOutputChannels = getTotalNumOutputChannels();

    for (auto i = totalNumInputChannels; i < totalNumOutputChannels; ++i)
        buffer.clear(i, 0, buffer.getNumSamples());

    reverbEngine.processBlock(buffer, params);
}

bool NoWaveAudioProcessor::hasEditor() const { return true; }

juce::AudioProcessorEditor* NoWaveAudioProcessor::createEditor()
{
    return new NoWaveAudioProcessorEditor(*this);
}

void NoWaveAudioProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    saveCurrentRoomAudioSettings();
    const auto state = apvts.copyState();
    if (const auto xml = state.createXml())
        copyXmlToBinary(*xml, destData);
}

void NoWaveAudioProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    if (const auto xml = getXmlFromBinary(data, sizeInBytes))
    {
        if (xml->hasTagName(apvts.state.getType()))
        {
            apvts.replaceState(juce::ValueTree::fromXml(*xml));
            // Stores the id again, so a legacy device name becomes a DeviceId.
            setDevice(getDevice());
            restoreRoomFromState();
        }
    }
}

void NoWaveAudioProcessor::setDevice(const nowave::DeviceId& device)
{
    apvts.state.setProperty(nowave::StateProps::gpuDevice, juce::String(device.str()), nullptr);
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

    apvts.state.setProperty(nowave::StateProps::roomSourceType, sourceType, nullptr);
    apvts.state.setProperty(nowave::StateProps::roomIdentifier, identifier, nullptr);
}

void NoWaveAudioProcessor::applyRoomMesh(std::shared_ptr<const nowave::RoomMesh> mesh)
{
    // The restored emitter positions reach the engine before the room, so the room is traced once.
    parameterBridge->push();
    {
        const std::lock_guard<std::mutex> lock(roomMeshMutex);
        activeRoomMesh = mesh;
    }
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

    std::shared_ptr<const nowave::RoomMesh> restored;
    if (sourceType == "preset")
    {
        if (const auto presetId = nowave::RoomPresets::fromKey(identifier.toStdString()))
            restored = nowave::RoomPresets::createMesh(*presetId);
    }
    else if (sourceType == "file" && identifier.isNotEmpty())
    {
        const auto result = nowave::SceneFileLoader::loadFromFile(identifier.toStdString());
        if (result.success)
            restored = result.mesh;
    }

    restoreRoomAudioSettings(sourceType, identifier);
    applyRoomMesh(std::move(restored));
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new NoWaveAudioProcessor();
}
