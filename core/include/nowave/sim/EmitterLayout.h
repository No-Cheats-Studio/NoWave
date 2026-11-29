// Emitters of a simulation: sound sources and receivers with position, direction and pattern
// (up to kMaxSources x kMaxReceivers), and the phase-1 plugin types that expand into them.
#pragma once

#include <nowave/types.h>

#include <array>
#include <cmath>
#include <glm/vec3.hpp>
#include <vector>

namespace nowave
{
/** One source or receiver. direction is the main axis of the pattern (need not be unit length). */
struct Emitter
{
    glm::vec3 position { 0.0f, 1.5f, 0.0f };
    glm::vec3 direction { 0.0f, 0.0f, -1.0f };
    MicrophonePattern pattern { MicrophonePattern::Omnidirectional };
};

/** Sources and receivers of one simulation (1..kMaxSources, 1..kMaxReceivers). */
struct EmitterLayout
{
    std::vector<Emitter> sources;
    std::vector<Emitter> receivers;
};

/** Position in metres and orientation in degrees (see directionFromYawPitch). */
struct EmitterPose
{
    glm::vec3 position { 0.0f, 1.5f, 0.0f };
    float yawDegrees { 0.0f };
    float pitchDegrees { 0.0f };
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

/**
 * The emitter types of the plugin (phase 1, at most 2 x 2). Defaults match the plugin's
 * parameter defaults.
 */
struct EmitterTypeSetup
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
};

/**
 * Expands the plugin types into emitters (index 0 = left, 1 = right):
 * - Vocal: 1 source at the centre; SpeakerBox: 2 sources at +-6 cm, yawed +-30 degrees;
 *   PA: 2 sources at their own poses. All sources radiate with a cardioid pattern.
 * - Microphone: 1 receiver at the centre with the chosen pattern; Ears: 2 cardioid receivers at
 *   +-9 cm, yawed +-10 degrees; PA: 2 receivers at their own poses with their own patterns.
 * Out-of-range enum values are treated as the last valid value.
 */
EmitterLayout makeEmitterLayout(const EmitterTypeSetup& types);
} // namespace nowave
