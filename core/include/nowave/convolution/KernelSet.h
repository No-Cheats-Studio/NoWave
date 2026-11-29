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
 * The impulse responses of the stored receiver/source paths, partitioned and transformed for one
 * Convolver configuration: the FIR head taps and the partition spectra of every FFT stage.
 *
 * Sparse: only paths whose impulse response has a non-zero sample are stored (the path list);
 * a path whose samples are all exactly zero costs neither memory nor computation and sounds
 * silent, exactly like a zero path in a dense set. Memory and cost scale with storedPaths().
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
    /** Heap memory held by the kernels in bytes (Convolver::kernelSetBytes(storedPaths(), length())). */
    std::size_t memoryBytes() const noexcept { return numFloats_ * sizeof(float); }

    /** Paths in the path list: those with at least one non-zero sample (0 .. sources x receivers). */
    int storedPaths() const noexcept { return static_cast<int>(pathSources_.size()); }
    /** True if the path from `source` to `receiver` is in the path list. */
    bool hasPath(int receiver, int source) const noexcept
    {
        if (receiver < 0 || receiver >= numReceivers_ || receiverPaths_.empty())
            return false;
        for (int i = receiverPaths_[receiver]; i < receiverPaths_[receiver + 1]; ++i)
            if (pathSources_[i] == source)
                return true;
        return false;
    }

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
    std::uint64_t tag_ = 0;              // caller's tag, set by Convolver::submit()
    int headLength_ = 0;                 // used FIR head taps (<= Convolver head length)
    // Path list, receiver-major: receiver r owns the stored paths [receiverPaths_[r],
    // receiverPaths_[r + 1]); stored path i comes from source pathSources_[i] (ascending per
    // receiver). Kernels of stored path i: head taps at data_ + i * kHeadLength, spectra per stage.
    std::vector<int> receiverPaths_;     // numReceivers + 1 offsets
    std::vector<int> pathSources_;       // one source index per stored path
    std::vector<int> stagePartitions_;   // partitions per FFT stage (prefix of the stage list)
    std::vector<std::size_t> stageData_; // float offset of each stage's spectra in data_
    std::unique_ptr<float[], AlignedFree> data_;
    std::size_t numFloats_ = 0;
    std::shared_ptr<std::atomic<int>> ownerLive_; // live counter of the Convolver that made it
};
} // namespace nowave
