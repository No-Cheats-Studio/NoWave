#include <nowave/sim/EmitterLayout.h>

#include <algorithm>

namespace nowave
{
namespace
{
template <typename Enum>
Enum clampEnum(Enum value, Enum maximum) noexcept
{
    return static_cast<Enum>(std::clamp(static_cast<int>(value), 0, static_cast<int>(maximum)));
}

Emitter fromPose(const EmitterPose& pose, MicrophonePattern pattern) noexcept
{
    return { pose.position, directionFromYawPitch(pose.yawDegrees, pose.pitchDegrees), pattern };
}

// A pair of emitters left (-) and right (+) of the centre pose, each yawed outwards.
Emitter sidePair(const EmitterPose& centre, float side, float offsetMetres, float yawOffsetDegrees,
                 MicrophonePattern pattern) noexcept
{
    const glm::vec3 right = rightFromYaw(centre.yawDegrees);
    return { centre.position + right * (side * offsetMetres),
             directionFromYawPitch(centre.yawDegrees + side * yawOffsetDegrees,
                                   centre.pitchDegrees),
             pattern };
}
} // namespace

EmitterLayout makeEmitterLayout(const EmitterTypeSetup& types)
{
    EmitterLayout layout;
    const auto outputType = clampEnum(types.outputType, OutputType::PA);
    const auto inputType = clampEnum(types.inputType, InputType::PA);
    const auto sourcePattern = MicrophonePattern::Cardioid;

    switch (outputType)
    {
        case OutputType::Vocal:
            layout.sources.push_back(fromPose(types.source, sourcePattern));
            break;
        case OutputType::SpeakerBox:
            layout.sources.push_back(sidePair(types.source, -1.0f, 0.06f, 30.0f, sourcePattern));
            layout.sources.push_back(sidePair(types.source, 1.0f, 0.06f, 30.0f, sourcePattern));
            break;
        case OutputType::PA:
            layout.sources.push_back(fromPose(types.paSources[0], sourcePattern));
            layout.sources.push_back(fromPose(types.paSources[1], sourcePattern));
            break;
    }

    switch (inputType)
    {
        case InputType::Microphone:
            layout.receivers.push_back(
                fromPose(types.receiver,
                         clampEnum(types.microphonePattern, MicrophonePattern::FigureEight)));
            break;
        case InputType::Ears:
            layout.receivers.push_back(
                sidePair(types.receiver, -1.0f, 0.09f, 10.0f, MicrophonePattern::Cardioid));
            layout.receivers.push_back(
                sidePair(types.receiver, 1.0f, 0.09f, 10.0f, MicrophonePattern::Cardioid));
            break;
        case InputType::PA:
            for (size_t receiver = 0; receiver < 2; ++receiver)
                layout.receivers.push_back(fromPose(
                    types.paReceivers[receiver],
                    clampEnum(types.paMicrophonePatterns[receiver], MicrophonePattern::FigureEight)));
            break;
    }
    return layout;
}
} // namespace nowave
