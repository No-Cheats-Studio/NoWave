// Emitters of a simulation: sound sources and receivers with position, direction and pattern
// (up to kMaxSources x kMaxReceivers), the phase-1 plugin types that expand into them, and the
// fixed source slots of the main input and the sidechains (phase 3, P3-02).
#pragma once

#include <nowave/types.h>

#include <array>
#include <cmath>
#include <cstdint>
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

/** Source groups (Q29): the main input is group 0, sidechain n is group n (n = 1 .. 3). */
inline constexpr int kMaxSourceGroups = 4;
/** Engine slots per source group: group g always owns the slots 2g and 2g + 1. */
inline constexpr int kSlotsPerGroup = 2;
static_assert(kMaxSourceGroups * kSlotsPerGroup == kMaxSources, "every group owns two of the source slots");

/**
 * One source slot (Engine::setEmitters with slots). An inactive slot is not traced and gets a
 * silent IR; its audio input stays connected, so switching a source on or off moves no channel.
 * group (0 .. kMaxSources - 1, so every slot may form its own group) is the normalisation group:
 * with NormalizationMode::PerReceiver every group reaches each receiver with the energy 1
 * (P3-Q2). makeSlottedEmitterLayout() uses the groups 0 .. kMaxSourceGroups - 1.
 */
struct SourceSlot
{
    bool active = true;
    std::uint8_t group = 0;

    friend bool operator==(const SourceSlot&, const SourceSlot&) = default;
};

/**
 * Sources and receivers of one simulation (1..kMaxSources, 1..kMaxReceivers). slots is empty
 * (every source active in group 0, the phase-1 behaviour) or holds one entry per source.
 */
struct EmitterLayout
{
    std::vector<Emitter> sources;
    std::vector<Emitter> receivers;
    std::vector<SourceSlot> slots;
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

/** A sidechain source (P3-Q1 a: the plugin offers Vocal and SpeakerBox with a centre pose). */
struct SourceGroupSetup
{
    bool enabled = false;
    OutputType type = OutputType::Vocal;
    EmitterPose pose { { -2.0f, 1.5f, 0.0f }, 90.0f, 0.0f }; // centre for Vocal / SpeakerBox
    std::array<EmitterPose, 2> paPoses {};                    // left and right speaker for OutputType::PA
};

/**
 * The main input, the receiver and up to 3 sidechains. receiverAndMain is the phase-1 setup (the
 * plugin's SimulationSetup is one): the receiver and group 0, the main input, which is always
 * active. groups[n] (n = 1 .. 3) is sidechain n; groups[0] is not used, so that the index is the
 * group number.
 */
struct MultiSourceSetup
{
    std::array<SourceGroupSetup, kMaxSourceGroups> groups {};
    EmitterTypeSetup receiverAndMain {};
};

/**
 * Expands the setup into kMaxSources sources with their slots (always 8) plus the receivers. Group
 * g fills the slots 2g and 2g + 1 (both have group g):
 * - group 0 from receiverAndMain exactly as makeEmitterLayout() (so slots 0/1 and the receivers
 *   equal makeEmitterLayout(receiverAndMain));
 * - group n = 1 .. 3 from groups[n] if enabled, with the emitters of makeEmitterLayout() for its
 *   type (Vocal: 1, SpeakerBox and PA: 2) at its pose or PA poses.
 * Slots the type does not use (the second slot of Vocal, both slots of a disabled sidechain) are
 * inactive and hold a default Emitter. Out-of-range enum values are treated as the last valid value.
 */
EmitterLayout makeSlottedEmitterLayout(const MultiSourceSetup& setup);
} // namespace nowave
