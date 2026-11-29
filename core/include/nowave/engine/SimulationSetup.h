// Input of one simulation besides the room and the sample rate: emitter types, placements and
// ray settings. Plain data, produced by the host (the plugin builds it from its parameters) and
// read by RaytracingWorker on its thread through the setup provider.
#pragma once

#include <nowave/types.h>

#include <array>
#include <cmath>
#include <glm/vec3.hpp>

namespace nowave
{
/** Position in metres and orientation in degrees (see directionFromYawPitch). */
struct EmitterPose
{
    glm::vec3 position { 0.0f, 1.5f, 0.0f };
    float yawDegrees { 0.0f };
    float pitchDegrees { 0.0f };
};

/**
 * Defaults match the plugin's parameter defaults. The worker clamps rayCount to
 * [kMinRayCount, kMaxRayCount], rayBounces to [0, kMaxRayBounces] and enum values to their range.
 */
struct SimulationSetup
{
    OutputType outputType { OutputType::Vocal };
    InputType inputType { InputType::Microphone };
    MicrophonePattern microphonePattern { MicrophonePattern::Cardioid }; // InputType::Microphone
    std::array<MicrophonePattern, 2> paMicrophonePatterns { MicrophonePattern::Cardioid,
                                                            MicrophonePattern::Cardioid };

    EmitterPose source { { -2.0f, 1.5f, 0.0f }, 90.0f, 0.0f };  // centre for Vocal / SpeakerBox
    EmitterPose receiver { { 2.0f, 1.5f, 0.0f }, -90.0f, 0.0f }; // centre for Microphone / Ears
    // Individually placed left (0) and right (1) speakers / microphones for the PA types.
    std::array<EmitterPose, 2> paSources { EmitterPose { { 0.0f, 1.5f, 0.0f }, 90.0f, 0.0f },
                                           EmitterPose { { 0.0f, 1.5f, 0.0f }, 90.0f, 0.0f } };
    std::array<EmitterPose, 2> paReceivers { EmitterPose { { 2.0f, 1.5f, 0.0f }, -90.0f, 0.0f },
                                             EmitterPose { { 2.0f, 1.5f, 0.0f }, -90.0f, 0.0f } };

    int rayCount { kDefaultRayCount }; // rays per source
    int rayBounces { kDefaultRayBounces };
    bool recordRayPaths { true }; // capture ray segments for visualisation
};

/** Unit vector for yaw/pitch in degrees: yaw 0 looks along -Z, yaw 90 along +X, pitch 90 up. */
inline glm::vec3 directionFromYawPitch(float yawDegrees, float pitchDegrees) noexcept
{
    const float yaw = yawDegrees * 0.01745329251994329577f;
    const float pitch = pitchDegrees * 0.01745329251994329577f;
    return {
        std::cos(pitch) * std::sin(yaw),
        std::sin(pitch),
        -std::cos(pitch) * std::cos(yaw)
    };
}

/** Horizontal unit vector to the right of an emitter with the given yaw in degrees. */
inline glm::vec3 rightFromYaw(float yawDegrees) noexcept
{
    const float yaw = yawDegrees * 0.01745329251994329577f;
    return { std::cos(yaw), 0.0f, std::sin(yaw) };
}
} // namespace nowave
