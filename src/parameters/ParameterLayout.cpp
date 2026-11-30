#include "ParameterLayout.h"

#include "ui/SoundView.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

namespace nowave
{
namespace
{
void addPositionParams(std::vector<std::unique_ptr<juce::RangedAudioParameter>>& params,
                       const char* idX,
                       const char* idY,
                       const char* idZ,
                       const juce::String& prefix,
                       float defaultX,
                       float defaultY,
                       float defaultZ)
{
    const juce::NormalisableRange<float> posRange(-25.0f, 25.0f, 0.01f);
    const auto attrs = juce::AudioParameterFloatAttributes().withLabel("m");

    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{idX, 1}, prefix + " X", posRange, defaultX, attrs));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{idY, 1}, prefix + " Y", posRange, defaultY, attrs));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{idZ, 1}, prefix + " Z", posRange, defaultZ, attrs));
}

void addEqParams(std::vector<std::unique_ptr<juce::RangedAudioParameter>>& params,
                 const char* idLow,
                 const char* idMidGain,
                 const char* idMidFreq,
                 const char* idHigh,
                 const juce::String& prefix)
{
    const juce::NormalisableRange<float> eqGainRange(-18.0f, 18.0f, 0.1f);
    const auto dbAttrs = juce::AudioParameterFloatAttributes().withLabel("dB");

    juce::NormalisableRange<float> midFreqRange(200.0f, 5000.0f, 1.0f);
    midFreqRange.setSkewForCentre(1000.0f);
    const auto hzAttrs = juce::AudioParameterFloatAttributes().withLabel("Hz");

    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{idLow, 1}, prefix + " EQ Low", eqGainRange, 0.0f, dbAttrs));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{idMidGain, 1}, prefix + " EQ Mid", eqGainRange, 0.0f, dbAttrs));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{idMidFreq, 1}, prefix + " EQ Mid Freq", midFreqRange, 1000.0f, hzAttrs));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{idHigh, 1}, prefix + " EQ High", eqGainRange, 0.0f, dbAttrs));
}

void addRotationParams(std::vector<std::unique_ptr<juce::RangedAudioParameter>>& params,
                       const char* idYaw,
                       const char* idPitch,
                       const juce::String& prefix,
                       float defaultYaw)
{
    const auto angleAttrs = juce::AudioParameterFloatAttributes().withLabel("deg");
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{idYaw, 1}, prefix + " Yaw",
        juce::NormalisableRange<float>(-180.0f, 180.0f, 0.1f), defaultYaw, angleAttrs));
    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{idPitch, 1}, prefix + " Pitch",
        juce::NormalisableRange<float>(-89.0f, 89.0f, 0.1f), 0.0f, angleAttrs));
}

float parameterValue(const std::atomic<float>* parameter, float fallback) noexcept
{
    return parameter != nullptr ? parameter->load(std::memory_order_relaxed) : fallback;
}

int roundedValue(const std::atomic<float>* parameter, int fallback, int minimum, int maximum) noexcept
{
    const int value = static_cast<int>(std::round(parameterValue(parameter,
                                                                 static_cast<float>(fallback))));
    return std::clamp(value, minimum, maximum);
}

template <typename Enum>
Enum choiceValue(const std::atomic<float>* parameter, Enum fallback, Enum maximum) noexcept
{
    return static_cast<Enum>(roundedValue(parameter, static_cast<int>(fallback), 0,
                                          static_cast<int>(maximum)));
}

EmitterPose poseValue(const std::atomic<float>* x,
                      const std::atomic<float>* y,
                      const std::atomic<float>* z,
                      const std::atomic<float>* yaw,
                      const std::atomic<float>* pitch,
                      const EmitterPose& fallback) noexcept
{
    EmitterPose pose;
    pose.position = { parameterValue(x, fallback.position.x),
                      parameterValue(y, fallback.position.y),
                      parameterValue(z, fallback.position.z) };
    pose.yawDegrees = parameterValue(yaw, fallback.yawDegrees);
    pose.pitchDegrees = parameterValue(pitch, fallback.pitchDegrees);
    return pose;
}

// Parameters added in phase 3 (sidechains) carry version hint 2 (plan 3.4); 0.9.2 has 1.
constexpr int kSidechainVersionHint = 2;

/**
 * Default poses of the sidechains (assumption A-11, P3-08-3): sidechain 1 left and sidechain 2
 * right of the main input (1.5 m sideways; left and right as the listener hears them, i.e. +Z and
 * -Z, see rightFromYaw), sidechain 3 behind it, each aimed at the listener at (2, 1.5, 0). Behind
 * is 0.4 m instead of the 1.5 m of A-11: the presets are centred at the origin, the living room is
 * 5 m and the studio 6 m wide, so x = -3.5 would lie outside them.
 */
struct SidechainDefault
{
    float x;
    float y;
    float z;
    float yaw;
};
constexpr std::array<SidechainDefault, ParamIDs::kNumSidechains> kSidechainDefaults { {
    { -2.0f, 1.5f, 1.5f, 69.4f },  // atan2(4, 1.5): aimed at the listener
    { -2.0f, 1.5f, -1.5f, 110.6f },
    { -2.4f, 1.5f, 0.0f, 90.0f },
} };

void addChoiceParam(std::vector<std::unique_ptr<juce::RangedAudioParameter>>& params,
                    const char* id,
                    const juce::String& name,
                    const juce::StringArray& choices,
                    int defaultIndex)
{
    params.push_back(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{id, 1}, name, choices, defaultIndex));
}
} // namespace

void ParameterPointers::bind(juce::AudioProcessorValueTreeState& apvts) noexcept
{
    gainDb = apvts.getRawParameterValue(ParamIDs::gain);
    inputGainDb = apvts.getRawParameterValue(ParamIDs::inputGain);
    dryWetPercent = apvts.getRawParameterValue(ParamIDs::dryWet);
    rayDensity = apvts.getRawParameterValue(ParamIDs::rayDensity);
    rayBounces = apvts.getRawParameterValue(ParamIDs::rayBounces);
    showRayPaths = apvts.getRawParameterValue(ParamIDs::showRayPaths);
    soundView = apvts.getRawParameterValue(ParamIDs::soundView);
    soundViewBand = apvts.getRawParameterValue(ParamIDs::soundViewBand);
    soundViewArrival = apvts.getRawParameterValue(ParamIDs::soundViewArrival);
    outputType = apvts.getRawParameterValue(ParamIDs::outputType);
    inputType = apvts.getRawParameterValue(ParamIDs::inputType);
    microphonePattern = apvts.getRawParameterValue(ParamIDs::microphonePattern);
    leftMicrophonePattern = apvts.getRawParameterValue(ParamIDs::leftMicrophonePattern);
    rightMicrophonePattern = apvts.getRawParameterValue(ParamIDs::rightMicrophonePattern);

    srcX = apvts.getRawParameterValue(ParamIDs::srcX);
    srcY = apvts.getRawParameterValue(ParamIDs::srcY);
    srcZ = apvts.getRawParameterValue(ParamIDs::srcZ);
    srcYawDeg = apvts.getRawParameterValue(ParamIDs::srcYaw);
    srcPitchDeg = apvts.getRawParameterValue(ParamIDs::srcPitch);
    srcEqLowGainDb = apvts.getRawParameterValue(ParamIDs::srcEqLowGain);
    srcEqMidGainDb = apvts.getRawParameterValue(ParamIDs::srcEqMidGain);
    srcEqMidFreqHz = apvts.getRawParameterValue(ParamIDs::srcEqMidFreq);
    srcEqHighGainDb = apvts.getRawParameterValue(ParamIDs::srcEqHighGain);

    dstX = apvts.getRawParameterValue(ParamIDs::dstX);
    dstY = apvts.getRawParameterValue(ParamIDs::dstY);
    dstZ = apvts.getRawParameterValue(ParamIDs::dstZ);
    dstYawDeg = apvts.getRawParameterValue(ParamIDs::dstYaw);
    dstPitchDeg = apvts.getRawParameterValue(ParamIDs::dstPitch);
    dstEqLowGainDb = apvts.getRawParameterValue(ParamIDs::dstEqLowGain);
    dstEqMidGainDb = apvts.getRawParameterValue(ParamIDs::dstEqMidGain);
    dstEqMidFreqHz = apvts.getRawParameterValue(ParamIDs::dstEqMidFreq);
    dstEqHighGainDb = apvts.getRawParameterValue(ParamIDs::dstEqHighGain);

    paSrcX[0] = apvts.getRawParameterValue(ParamIDs::paSrcLeftX);
    paSrcY[0] = apvts.getRawParameterValue(ParamIDs::paSrcLeftY);
    paSrcZ[0] = apvts.getRawParameterValue(ParamIDs::paSrcLeftZ);
    paSrcYawDeg[0] = apvts.getRawParameterValue(ParamIDs::paSrcLeftYaw);
    paSrcPitchDeg[0] = apvts.getRawParameterValue(ParamIDs::paSrcLeftPitch);
    paSrcX[1] = apvts.getRawParameterValue(ParamIDs::paSrcRightX);
    paSrcY[1] = apvts.getRawParameterValue(ParamIDs::paSrcRightY);
    paSrcZ[1] = apvts.getRawParameterValue(ParamIDs::paSrcRightZ);
    paSrcYawDeg[1] = apvts.getRawParameterValue(ParamIDs::paSrcRightYaw);
    paSrcPitchDeg[1] = apvts.getRawParameterValue(ParamIDs::paSrcRightPitch);

    paDstX[0] = apvts.getRawParameterValue(ParamIDs::paDstLeftX);
    paDstY[0] = apvts.getRawParameterValue(ParamIDs::paDstLeftY);
    paDstZ[0] = apvts.getRawParameterValue(ParamIDs::paDstLeftZ);
    paDstYawDeg[0] = apvts.getRawParameterValue(ParamIDs::paDstLeftYaw);
    paDstPitchDeg[0] = apvts.getRawParameterValue(ParamIDs::paDstLeftPitch);
    paDstX[1] = apvts.getRawParameterValue(ParamIDs::paDstRightX);
    paDstY[1] = apvts.getRawParameterValue(ParamIDs::paDstRightY);
    paDstZ[1] = apvts.getRawParameterValue(ParamIDs::paDstRightZ);
    paDstYawDeg[1] = apvts.getRawParameterValue(ParamIDs::paDstRightYaw);
    paDstPitchDeg[1] = apvts.getRawParameterValue(ParamIDs::paDstRightPitch);

    for (std::size_t n = 0; n < sidechains.size(); ++n)
    {
        const auto& ids = ParamIDs::sidechains[n];
        Sidechain& sc = sidechains[n];
        sc.enabled = apvts.getRawParameterValue(ids.enabled);
        sc.type = apvts.getRawParameterValue(ids.type);
        sc.x = apvts.getRawParameterValue(ids.x);
        sc.y = apvts.getRawParameterValue(ids.y);
        sc.z = apvts.getRawParameterValue(ids.z);
        sc.yawDeg = apvts.getRawParameterValue(ids.yaw);
        sc.pitchDeg = apvts.getRawParameterValue(ids.pitch);
        sc.gainDb = apvts.getRawParameterValue(ids.gain);
    }
}

juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout()
{
    std::vector<std::unique_ptr<juce::RangedAudioParameter>> params;

    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ParamIDs::gain, 1},
        "Output Gain",
        juce::NormalisableRange<float>(-120.0f, 120.0f, 0.1f),
        0.0f,
        juce::AudioParameterFloatAttributes().withLabel("dB")));

    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ParamIDs::inputGain, 1},
        "Input Gain",
        juce::NormalisableRange<float>(-120.0f, 120.0f, 0.1f),
        0.0f,
        juce::AudioParameterFloatAttributes().withLabel("dB")));

    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ParamIDs::dryWet, 1},
        "Dry/Wet",
        juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f),
        50.0f,
        juce::AudioParameterFloatAttributes().withLabel("%")));

    params.push_back(std::make_unique<juce::AudioParameterInt>(
        juce::ParameterID{ParamIDs::rayDensity, 1},
        "Ray Density",
        kMinRayCount,
        kMaxRayCount,
        kDefaultRayCount));
    params.push_back(std::make_unique<juce::AudioParameterInt>(
        juce::ParameterID{ParamIDs::rayBounces, 1},
        "Max Ray Bounces",
        0,
        kMaxRayBounces,
        kDefaultRayBounces));
    params.push_back(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID{ParamIDs::showRayPaths, 1},
        "Visualize Ray Paths",
        false));
    addChoiceParam(params, ParamIDs::soundView, "Sound View",
                   { "Off", "Cloud" },
                   static_cast<int>(SoundViewMode::Cloud));
    addChoiceParam(params, ParamIDs::soundViewBand, "Sound View Band",
                   { "Broadband", "Low", "Mid", "High" },
                   static_cast<int>(SoundViewBand::Broadband));
    addChoiceParam(params, ParamIDs::soundViewArrival, "Sound View Arrival",
                   { "All", "Direct", "Early", "Late" },
                   static_cast<int>(ArrivalFilter::All));

    addChoiceParam(params, ParamIDs::outputType, "Output Type",
                   { "Vocal", "Speaker Box", "PA" },
                   static_cast<int>(OutputType::Vocal));
    addChoiceParam(params, ParamIDs::inputType, "Input Type",
                   { "Microphone", "Ears", "PA" },
                   static_cast<int>(InputType::Microphone));
    const juce::StringArray microphonePatterns {
        "Omnidirectional", "Cardioid", "Supercardioid", "Figure-Eight"
    };
    addChoiceParam(params, ParamIDs::microphonePattern, "Microphone Pattern",
                   microphonePatterns, static_cast<int>(MicrophonePattern::Cardioid));
    addChoiceParam(params, ParamIDs::leftMicrophonePattern, "Left PA Microphone Pattern",
                   microphonePatterns, static_cast<int>(MicrophonePattern::Cardioid));
    addChoiceParam(params, ParamIDs::rightMicrophonePattern, "Right PA Microphone Pattern",
                   microphonePatterns, static_cast<int>(MicrophonePattern::Cardioid));

    addPositionParams(params,
                      ParamIDs::srcX,
                      ParamIDs::srcY,
                      ParamIDs::srcZ,
                      "Source",
                      -2.0f,
                      1.5f,
                      0.0f);
    addRotationParams(params, ParamIDs::srcYaw, ParamIDs::srcPitch, "Source", 90.0f);
    addEqParams(params,
                ParamIDs::srcEqLowGain,
                ParamIDs::srcEqMidGain,
                ParamIDs::srcEqMidFreq,
                ParamIDs::srcEqHighGain,
                "Source");

    addPositionParams(params,
                      ParamIDs::dstX,
                      ParamIDs::dstY,
                      ParamIDs::dstZ,
                      "Listener",
                      2.0f,
                      1.5f,
                      0.0f);
    addRotationParams(params, ParamIDs::dstYaw, ParamIDs::dstPitch, "Listener", -90.0f);
    addEqParams(params,
                ParamIDs::dstEqLowGain,
                ParamIDs::dstEqMidGain,
                ParamIDs::dstEqMidFreq,
                ParamIDs::dstEqHighGain,
                "Listener");

    // PA channel placement. Defaults mirror the centred speaker/mic pair at Â±0.15 m.
    addPositionParams(params, ParamIDs::paSrcLeftX, ParamIDs::paSrcLeftY, ParamIDs::paSrcLeftZ,
                      "PA Source Left", -2.15f, 1.5f, 0.0f);
    addRotationParams(params, ParamIDs::paSrcLeftYaw, ParamIDs::paSrcLeftPitch,
                      "PA Source Left", 90.0f);
    addPositionParams(params, ParamIDs::paSrcRightX, ParamIDs::paSrcRightY, ParamIDs::paSrcRightZ,
                      "PA Source Right", -1.85f, 1.5f, 0.0f);
    addRotationParams(params, ParamIDs::paSrcRightYaw, ParamIDs::paSrcRightPitch,
                      "PA Source Right", 90.0f);

    addPositionParams(params, ParamIDs::paDstLeftX, ParamIDs::paDstLeftY, ParamIDs::paDstLeftZ,
                      "PA Listener Left", 1.85f, 1.5f, 0.0f);
    addRotationParams(params, ParamIDs::paDstLeftYaw, ParamIDs::paDstLeftPitch,
                      "PA Listener Left", -90.0f);
    addPositionParams(params, ParamIDs::paDstRightX, ParamIDs::paDstRightY, ParamIDs::paDstRightZ,
                      "PA Listener Right", 2.15f, 1.5f, 0.0f);
    addRotationParams(params, ParamIDs::paDstRightYaw, ParamIDs::paDstRightPitch,
                      "PA Listener Right", -90.0f);

    // Sidechains 1..3 (phase 3, plan 3.4): appended with version hint 2, IDs frozen since P3-08.
    const juce::NormalisableRange<float> posRange(-25.0f, 25.0f, 0.01f);
    const auto metres = juce::AudioParameterFloatAttributes().withLabel("m");
    const auto degrees = juce::AudioParameterFloatAttributes().withLabel("deg");
    const auto decibels = juce::AudioParameterFloatAttributes().withLabel("dB").withStringFromValueFunction(
        [](float value, int)
        { return value <= kSidechainGainMinDb ? juce::String("-inf") : juce::String(value, 1); });
    for (std::size_t n = 0; n < ParamIDs::sidechains.size(); ++n)
    {
        const auto& ids = ParamIDs::sidechains[n];
        const SidechainDefault& pose = kSidechainDefaults[n];
        const juce::String name = "Sidechain " + juce::String(static_cast<int>(n) + 1);
        params.push_back(std::make_unique<juce::AudioParameterBool>(
            juce::ParameterID{ids.enabled, kSidechainVersionHint}, name + " On", false));
        params.push_back(std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID{ids.type, kSidechainVersionHint}, name + " Type",
            juce::StringArray{ "Vocal", "Speaker Box" }, static_cast<int>(SidechainType::Vocal)));
        params.push_back(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{ids.x, kSidechainVersionHint}, name + " X", posRange, pose.x, metres));
        params.push_back(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{ids.y, kSidechainVersionHint}, name + " Y", posRange, pose.y, metres));
        params.push_back(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{ids.z, kSidechainVersionHint}, name + " Z", posRange, pose.z, metres));
        params.push_back(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{ids.yaw, kSidechainVersionHint}, name + " Yaw",
            juce::NormalisableRange<float>(-180.0f, 180.0f, 0.1f), pose.yaw, degrees));
        params.push_back(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{ids.pitch, kSidechainVersionHint}, name + " Pitch",
            juce::NormalisableRange<float>(-89.0f, 89.0f, 0.1f), 0.0f, degrees));
        params.push_back(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{ids.gain, kSidechainVersionHint}, name + " Gain",
            juce::NormalisableRange<float>(kSidechainGainMinDb, kSidechainGainMaxDb, 0.1f), 0.0f, decibels));
    }

    return {params.begin(), params.end()};
}

SimulationSetup makeSimulationSetup(const ParameterPointers& p) noexcept
{
    const SimulationSetup defaults;
    SimulationSetup setup;
    setup.outputType = choiceValue(p.outputType, defaults.outputType, OutputType::PA);
    setup.inputType = choiceValue(p.inputType, defaults.inputType, InputType::PA);
    setup.microphonePattern = choiceValue(p.microphonePattern, defaults.microphonePattern,
                                          MicrophonePattern::FigureEight);
    setup.paMicrophonePatterns[0] = choiceValue(p.leftMicrophonePattern,
                                                defaults.paMicrophonePatterns[0],
                                                MicrophonePattern::FigureEight);
    setup.paMicrophonePatterns[1] = choiceValue(p.rightMicrophonePattern,
                                                defaults.paMicrophonePatterns[1],
                                                MicrophonePattern::FigureEight);

    setup.source = poseValue(p.srcX, p.srcY, p.srcZ, p.srcYawDeg, p.srcPitchDeg, defaults.source);
    setup.receiver = poseValue(p.dstX, p.dstY, p.dstZ, p.dstYawDeg, p.dstPitchDeg,
                               defaults.receiver);
    for (size_t channel = 0; channel < 2; ++channel)
    {
        setup.paSources[channel] = poseValue(p.paSrcX[channel], p.paSrcY[channel],
                                             p.paSrcZ[channel], p.paSrcYawDeg[channel],
                                             p.paSrcPitchDeg[channel], defaults.paSources[channel]);
        setup.paReceivers[channel] = poseValue(p.paDstX[channel], p.paDstY[channel],
                                               p.paDstZ[channel], p.paDstYawDeg[channel],
                                               p.paDstPitchDeg[channel],
                                               defaults.paReceivers[channel]);
    }

    setup.rayCount = roundedValue(p.rayDensity, defaults.rayCount, kMinRayCount, kMaxRayCount);
    setup.rayBounces = roundedValue(p.rayBounces, defaults.rayBounces, 0, kMaxRayBounces);
    // Ray segments are only captured while the cloud or the ray view is active.
    setup.recordRayPaths = parameterValue(p.showRayPaths, 0.0f) >= 0.5f ||
                           choiceValue(p.soundView, SoundViewMode::Cloud, SoundViewMode::Cloud) !=
                               SoundViewMode::Off;
    return setup;
}

std::array<SourceGroupSetup, kMaxSourceGroups>
makeSidechainGroups(const ParameterPointers& p, const std::array<int, ParamIDs::kNumSidechains>& sidechainChannels) noexcept
{
    std::array<SourceGroupSetup, kMaxSourceGroups> groups {};
    for (std::size_t n = 0; n < p.sidechains.size(); ++n)
    {
        const auto& sc = p.sidechains[n];
        const SidechainDefault& fallback = kSidechainDefaults[n];
        SourceGroupSetup& group = groups[n + 1];
        group.enabled = parameterValue(sc.enabled, 0.0f) >= 0.5f && sidechainChannels[n] >= 1;
        group.type = choiceValue(sc.type, SidechainType::Vocal, SidechainType::SpeakerBox) == SidechainType::SpeakerBox
                         ? OutputType::SpeakerBox
                         : OutputType::Vocal;
        group.pose = poseValue(sc.x, sc.y, sc.z, sc.yawDeg, sc.pitchDeg,
                               EmitterPose { { fallback.x, fallback.y, fallback.z }, fallback.yaw, 0.0f });
    }
    return groups;
}

float sidechainGain(const ParameterPointers& p, int sidechain) noexcept
{
    if (sidechain < 1 || sidechain > ParamIDs::kNumSidechains)
        return 0.0f;
    const auto& sc = p.sidechains[static_cast<std::size_t>(sidechain - 1)];
    if (parameterValue(sc.enabled, 0.0f) < 0.5f)
        return 0.0f; // switched off: silent at once, before the IR without its paths arrives
    const float db = parameterValue(sc.gainDb, 0.0f);
    if (!(db > kSidechainGainMinDb)) // also NaN
        return 0.0f;
    return juce::Decibels::decibelsToGain(std::min(db, kSidechainGainMaxDb), kSidechainGainMinDb);
}
} // namespace nowave

