// RoutingMatrix: on/off cross points from the device inputs to the 8 bus channels of the processor
// and from its 2 outputs to the device outputs (P3-Q6, A-2). Pure (no JUCE): the standalone host
// and its routing view use it, the settings file stores it as text.
//
// Threads: one writer (the message thread: set(), setInput(), setOutput()) and one reader (the
// audio thread: acquire()). The reader always sees a whole state that set() published, never a mix
// of two, without waiting and without allocation (triple buffer, one atomic index exchange per
// side). Several inputs on one bus channel, and both processor outputs on one device output, are
// summed without any automatic gain reduction.

#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace nowave::standalone
{
/** Processor input channels: main L/R, sidechain 1 L/R, 2 L/R, 3 L/R (all stereo, A-13). */
inline constexpr int kBusChannels = 8;
/** Processor output channels: one receiver, stereo (P3-Q6). */
inline constexpr int kOutputChannels = 2;
/**
 * Device channels the matrix can address (bit positions of a 64-bit mask): channel numbers as the
 * device names them (getInputChannelNames / getOutputChannelNames), not the position among the
 * active ones. Higher device channels cannot be routed; they stay silent.
 */
inline constexpr int kMaxDeviceChannels = 64;

/** The cross points of the matrix, a plain value. */
struct RoutingState
{
    /** inputs[b] bit d: device input d feeds bus channel b. */
    std::array<std::uint64_t, kBusChannels> inputs {};
    /** outputs[o] bit d: processor output o feeds device output d. */
    std::array<std::uint64_t, kOutputChannels> outputs {};

    /** False for indices out of range. */
    bool input(int deviceInput, int busChannel) const noexcept;
    /** Indices out of range are ignored. */
    void setInput(int deviceInput, int busChannel, bool on) noexcept;
    bool output(int processorOutput, int deviceOutput) const noexcept;
    void setOutput(int processorOutput, int deviceOutput, bool on) noexcept;

    /** Device inputs 1 and 2 to main L and R, outputs L and R to device outputs 1 and 2. */
    static RoutingState defaults() noexcept;

    /** Text for the settings file: "nowave-routing 1" and the 10 masks in hex. */
    std::string toText() const;
    /** The state of a text from toText(); nothing for any other text (the file is not trusted). */
    static std::optional<RoutingState> fromText(std::string_view text);

    bool operator==(const RoutingState&) const = default;
};

class RoutingMatrix
{
public:
    explicit RoutingMatrix(const RoutingState& initial = RoutingState::defaults()) noexcept;

    RoutingMatrix(const RoutingMatrix&) = delete;
    RoutingMatrix& operator=(const RoutingMatrix&) = delete;

    // --- Message thread (the only writer) --------------------------------------------------
    /** Publishes `next`; the audio thread takes it at its next acquire(). */
    void set(const RoutingState& next) noexcept;
    /** The state set last (writer side). */
    const RoutingState& state() const noexcept { return current; }
    /** set() with one cross point changed. */
    void setInput(int deviceInput, int busChannel, bool on) noexcept;
    void setOutput(int processorOutput, int deviceOutput, bool on) noexcept;

    // --- Audio thread (the only reader) ----------------------------------------------------
    /**
     * The newest published state. Wait-free, no allocation; the reference stays valid until the
     * next acquire() on this thread.
     */
    const RoutingState& acquire() noexcept;

private:
    // Triple buffer: the writer owns one slot, the reader one, the third is shared. `shared` holds
    // the index of the shared slot (bits 0-1) and a "new" flag (bit 2). The writer fills its slot
    // and exchanges it with the shared one (flag set); the reader exchanges its slot with the shared
    // one only when the flag is set. The three indices are always distinct, so neither side ever
    // touches the slot the other one uses.
    static constexpr std::uint8_t kIndexMask = 0x3;
    static constexpr std::uint8_t kNewFlag = 0x4;

    std::array<RoutingState, 3> slots;
    std::atomic<std::uint8_t> shared { 1 };
    std::uint8_t writeIndex = 0; // writer only
    std::uint8_t readIndex = 2;  // reader only
    RoutingState current;        // writer only
};

/**
 * Audio thread: fills the 8 bus channels from the device inputs. deviceInputs[i] is the i-th
 * active device input (as the device callback passes them, may be nullptr) and
 * inputChannelNumbers[i] its device channel number. Every bus channel is written (silence where
 * nothing is routed); routed inputs are added at unit gain. No allocation, no lock.
 */
void routeInputs(const RoutingState& state, const float* const* deviceInputs, const int* inputChannelNumbers,
                 int numDeviceInputs, float* const* busChannels, int numSamples) noexcept;

/**
 * Audio thread: fills the device outputs from the 2 processor outputs. deviceOutputs[j] is the
 * j-th active device output (may be nullptr) and outputChannelNumbers[j] its device channel number.
 * Every device output is written (silence where nothing is routed). No allocation, no lock.
 */
void routeOutputs(const RoutingState& state, const float* const* processorOutputs, float* const* deviceOutputs,
                  const int* outputChannelNumbers, int numDeviceOutputs, int numSamples) noexcept;
} // namespace nowave::standalone
