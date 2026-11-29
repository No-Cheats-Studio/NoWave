// Prepared filter kernels of one impulse-response set for the zero-latency convolver.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace nowave
{
class Convolver;

/**
 * The impulse responses of all receiver/source paths, partitioned and transformed for one
 * Convolver configuration: the FIR head taps and the partition spectra of every FFT stage.
 *
 * Built by Convolver::makeKernels() on any non-real-time thread, handed to the audio thread with
 * Convolver::submit() and freed again on a non-real-time thread (Convolver::collectRetired()).
 * A set only fits the Convolver that made it, and only until that Convolver is prepared again.
 */
class KernelSet
{
public:
    ~KernelSet();

    KernelSet(const KernelSet&) = delete;
    KernelSet& operator=(const KernelSet&) = delete;

    int numSources() const noexcept { return numSources_; }
    int numReceivers() const noexcept { return numReceivers_; }
    /** Impulse-response length in samples (0 = silence). */
    int length() const noexcept { return length_; }
    double sampleRate() const noexcept { return sampleRate_; }
    /** Heap memory held by the kernels in bytes. */
    std::size_t memoryBytes() const noexcept { return numFloats_ * sizeof(float); }

    /** Number of KernelSet objects alive in the process (diagnostics and tests). */
    static int liveCount() noexcept;

private:
    friend class Convolver;
    KernelSet();

    struct AlignedFree
    {
        void operator()(float* p) const noexcept;
    };

    int numSources_ = 0;
    int numReceivers_ = 0;
    int length_ = 0;
    double sampleRate_ = 0.0;
    std::uint64_t layoutKey_ = 0;        // identifies the Convolver configuration
    int headLength_ = 0;                 // used FIR head taps (<= Convolver head length)
    std::vector<int> stagePartitions_;   // partitions per FFT stage (prefix of the stage list)
    std::vector<std::size_t> stageData_; // float offset of each stage's spectra in data_
    std::unique_ptr<float[], AlignedFree> data_;
    std::size_t numFloats_ = 0;
    std::shared_ptr<std::atomic<int>> ownerLive_; // live counter of the Convolver that made it
};
} // namespace nowave
