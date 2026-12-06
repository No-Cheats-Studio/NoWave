// Zero-latency convolver: FIR head + non-uniform FFT stages, lock-free kernel handover, linear
// crossfade (phase-1 plan 3.7) with level compensation (P5-06b), configurable length and the two
// sets readable separately (P5-06d); sparse kernel sets with a tag per set (phase-3 plan, P3-03).
#include <nowave/convolution/Convolver.h>

#include "convolution/FftStage.h"
#include "convolution/FirHead.h"
#include "convolution/PartitionPlan.h"
#include "convolution/RetireQueue.h"

#include <pffft/pffft.h>

#include <algorithm>
#include <atomic>
#include <cassert>
#include <cmath>
#include <cstring>
#include <memory>
#include <new>
#include <vector>

#if defined(_M_X64) || defined(_M_IX86) || defined(__x86_64__) || defined(__i386__)
#include <xmmintrin.h>
#define NOWAVE_X86 1
#endif

namespace nowave
{
using convolution::AlignedFloats;
using convolution::FftStage;
using convolution::FirHead;
using convolution::InputMap;
using convolution::InputRing;
using convolution::PartitionPlan;
using convolution::RetireQueue;
using convolution::StageKernels;

namespace
{
std::atomic<int> gLiveKernelSets { 0 };
std::atomic<std::uint64_t> gLayoutKeys { 0 };

constexpr int kTick = PartitionPlan::kTickSize;
constexpr int kRetireCapacity = 4;

static_assert(Convolver::kHeadLength == PartitionPlan::kHeadLength);
static_assert(Convolver::kMaxWarmUpSamples == 2 * PartitionPlan::kBlockSizes.back());
static_assert(std::atomic<std::uint64_t>::is_always_lock_free); // audibleTag() on the audio thread

// Flushes denormals to zero while the audio thread is inside process(): decaying tails would
// otherwise slow the FFT stages down by orders of magnitude.
class ScopedFlushDenormals
{
public:
    ScopedFlushDenormals() noexcept
    {
#if defined(NOWAVE_X86)
        saved_ = _mm_getcsr();
        _mm_setcsr(saved_ | 0x8040u); // FTZ | DAZ
#elif defined(__aarch64__) && (defined(__GNUC__) || defined(__clang__))
        std::uint64_t fpcr = 0;
        __asm__ __volatile__("mrs %0, fpcr" : "=r"(fpcr));
        saved_ = fpcr;
        __asm__ __volatile__("msr fpcr, %0" : : "r"(fpcr | (std::uint64_t(1) << 24))); // FZ
#endif
    }
    ~ScopedFlushDenormals()
    {
#if defined(NOWAVE_X86)
        _mm_setcsr(saved_);
#elif defined(__aarch64__) && (defined(__GNUC__) || defined(__clang__))
        __asm__ __volatile__("msr fpcr, %0" : : "r"(saved_));
#endif
    }
    ScopedFlushDenormals(const ScopedFlushDenormals&) = delete;
    ScopedFlushDenormals& operator=(const ScopedFlushDenormals&) = delete;

private:
#if defined(NOWAVE_X86)
    unsigned int saved_ = 0;
#else
    std::uint64_t saved_ = 0;
#endif
};

// A path is stored if any sample is non-zero. Same as ||h||^2 > 0 for finite samples, but
// without float underflow; a non-finite sample keeps the path (as a dense set would play it).
bool pathIsStored(const float* h, int length) noexcept
{
    for (int n = 0; n < length; ++n)
        if (h[n] != 0.0f)
            return true;
    return false;
}

// The active inputs among the first numSources sources (0 if none).
std::uint32_t inputMask(std::uint32_t inputs, int numSources) noexcept
{
    const std::uint32_t all = numSources >= 32 ? kAllInputs : (std::uint32_t { 1 } << numSources) - 1u;
    return inputs & all;
}

bool validLimits(const ConvolverLimits& l) noexcept
{
    return l.sampleRate >= kMinSampleRate && l.sampleRate <= kMaxSampleRate
           && l.numSources >= 1 && l.numSources <= kMaxSources && l.numReceivers >= 1
           && l.numReceivers <= kMaxReceivers && std::isfinite(l.maxIrSeconds)
           && l.maxIrSeconds > 0.0 && l.maxIrSeconds <= kMaxIrSeconds
           && inputMask(l.activeInputs, l.numSources) != 0 && std::isfinite(l.crossfadeSeconds)
           && l.crossfadeSeconds > 0.0 && l.crossfadeSeconds <= kMaxCrossfadeSeconds;
}
} // namespace

// ---------------------------------------------------------------------------------- KernelSet
KernelSet::KernelSet() { gLiveKernelSets.fetch_add(1, std::memory_order_relaxed); }
KernelSet::~KernelSet()
{
    if (ownerLive_ != nullptr)
        ownerLive_->fetch_sub(1, std::memory_order_acq_rel);
    gLiveKernelSets.fetch_sub(1, std::memory_order_relaxed);
}
int KernelSet::liveCount() noexcept { return gLiveKernelSets.load(std::memory_order_relaxed); }
void KernelSet::AlignedFree::operator()(float* p) const noexcept { pffft_aligned_free(p); }

// ------------------------------------------------------------------------------- Convolver::Impl
struct Convolver::Impl
{
    // ---- configuration (prepare)
    ConvolverLimits limits;
    bool prepared = false;
    int maxIrLength = 0;
    int fadeLength = 1;
    std::uint64_t layoutKey = 0;
    PartitionPlan maxPlan;
    std::vector<std::unique_ptr<FftStage>> stages;

    // ---- handover
    std::shared_ptr<std::atomic<int>> live = std::make_shared<std::atomic<int>>(0);
    std::atomic<KernelSet*> pending { nullptr };
    RetireQueue<KernelSet, kRetireCapacity> retired;
    std::atomic<std::uint64_t> audible { 0 }; // tag of the fading-in or playing set

    // ---- audio thread
    InputMap inputs;                // sources with an input (rows of the ring and delay lines)
    InputRing ring;
    FirHead head;                   // all numSources (small); sources without an input stay unread
    KernelSet* slots[FftStage::kSlots] {};
    int active = 0;                 // slot that plays; the other one is incoming (or empty)
    KernelSet* heldBack = nullptr;  // retired set waiting for room in the retire queue
    ConvolverPhase phase = ConvolverPhase::Idle;
    std::int64_t time = 0;
    std::int64_t pickupTime = 0;
    std::int64_t fadeStart = -1;
    std::vector<float> mix;         // kSlots x numReceivers x kTick
    CrossfadeLaw fades[kMaxReceivers]; // per receiver, reset when a crossfade starts

    int incoming() const noexcept { return 1 - active; }

    float* mixBuffer(int slot, int receiver) noexcept
    {
        const auto index = static_cast<std::size_t>(slot) * limits.numReceivers + receiver;
        return mix.data() + index * kTick;
    }

    void dropAll() noexcept
    {
        delete pending.exchange(nullptr, std::memory_order_acq_rel);
        while (KernelSet* k = retired.pop())
            delete k;
        for (auto*& s : slots)
        {
            delete s;
            s = nullptr;
        }
        delete heldBack;
        heldBack = nullptr;
        phase = ConvolverPhase::Idle;
        active = 0;
    }

    // ---- audio-thread helpers (all noexcept, no allocation)
    void retire(KernelSet* set) noexcept
    {
        if (set == nullptr)
            return;
        if (!retired.push(set))
        {
            assert(heldBack == nullptr);
            heldBack = set; // freed later through the queue, never here
        }
    }

    void retryHeldBack() noexcept
    {
        if (heldBack != nullptr && retired.push(heldBack))
            heldBack = nullptr;
    }

    /** The tag of the set in `slot` becomes the audible one (0 for no set). */
    void publishAudible(int slot) noexcept
    {
        const KernelSet* set = slots[slot];
        audible.store(set != nullptr ? set->tag_ : 0, std::memory_order_release);
    }

    /** The incoming set takes over at once; the playing one is retired. */
    void switchToIncoming() noexcept
    {
        const int old = active;
        retire(slots[old]);
        slots[old] = nullptr;
        for (auto& stage : stages)
            stage->clearSlot(old);
        active = incoming();
        phase = ConvolverPhase::Idle;
        publishAudible(active); // unchanged after a crossfade; new after an immediate switch
    }

    void pickUpPending() noexcept
    {
        if (phase != ConvolverPhase::Idle || heldBack != nullptr)
            return;
        KernelSet* next = pending.exchange(nullptr, std::memory_order_acquire);
        if (next == nullptr)
            return;
        const int in = incoming();
        assert(slots[in] == nullptr);
        slots[in] = next;
        for (auto& stage : stages)
            stage->clearSlot(in);
        if (time == 0)
        {
            switchToIncoming(); // no input history yet: the new set is complete at once
            return;
        }
        phase = ConvolverPhase::WarmingUp;
        pickupTime = time;
    }

    /** Sample at which the incoming set has computed every FFT stage it has, -1 = not known yet. */
    std::int64_t readyTime() const noexcept
    {
        std::int64_t ready = pickupTime;
        const KernelSet* set = slots[incoming()];
        for (std::size_t k = 0; k < set->stagePartitions_.size(); ++k)
        {
            const std::int64_t from = stages[k]->validFrom(incoming());
            if (from < 0)
                return -1;
            ready = std::max(ready, from);
        }
        return ready;
    }

    void updatePhase() noexcept
    {
        if (phase == ConvolverPhase::WarmingUp)
        {
            const std::int64_t ready = readyTime();
            if (ready >= 0 && time >= ready)
            {
                phase = ConvolverPhase::Crossfading;
                fadeStart = time;
                for (auto& fade : fades)
                    fade.reset();
                publishAudible(incoming()); // the tag changes when the crossfade starts
            }
        }
        if (phase == ConvolverPhase::Crossfading && time >= fadeStart + fadeLength)
            switchToIncoming();
    }

    StageKernels stageKernels(int slot, std::size_t stage) const noexcept
    {
        const KernelSet* set = slots[slot];
        if (set == nullptr || stage >= set->stagePartitions_.size())
            return {};
        const float* data = set->data_ != nullptr ? set->data_.get() + set->stageData_[stage]
                                                  : nullptr;
        return { data, set->stagePartitions_[stage], set->receiverPaths_.data(),
                 set->pathSources_.data() };
    }

    void writeInput(const float* const* in, int offset, int n) noexcept
    {
        const std::int64_t mask = ring.size - 1;
        const std::int64_t at = time & mask;
        const std::int64_t first = std::min<std::int64_t>(n, ring.size - at);
        for (int row = 0; row < inputs.count; ++row)
        {
            const int s = inputs.sourceOf[row];
            const float* x = in[s] + offset;
            float* r = ring.channel(row);
            std::memcpy(r + at, x, sizeof(float) * static_cast<std::size_t>(first));
            if (first < n)
                std::memcpy(r, x + first, sizeof(float) * static_cast<std::size_t>(n - first));
            head.write(s, x, n);
        }
    }

    /**
     * The slot's full output for [time, time + n) of every receiver into its mix scratch: the
     * stored paths only; a receiver without one stays silent.
     */
    void renderSlot(int slot, int n) noexcept
    {
        const KernelSet* set = slots[slot];
        const int* receiverPaths = set->receiverPaths_.data();
        const int* pathSources = set->pathSources_.data();
        for (int r = 0; r < limits.numReceivers; ++r)
        {
            float* y = mixBuffer(slot, r);
            std::fill(y, y + n, 0.0f);
            const int first = receiverPaths[r];
            const int last = receiverPaths[r + 1];
            if (first == last)
                continue;
            for (int i = first; i < last; ++i)
            {
                if (inputs.rowOf[pathSources[i]] < 0)
                    continue; // a source without an input is silent
                const float* taps = set->data_.get()
                                    + static_cast<std::size_t>(i) * Convolver::kHeadLength;
                FirHead::accumulate(taps, set->headLength_, head.segment(pathSources[i]), y, n);
            }
            for (std::size_t k = 0; k < set->stagePartitions_.size(); ++k)
                stages[k]->addOutput(slot, r, time, n, y);
        }
    }

    /** Copies the slot's output of receiver r (silence without the set) to o. */
    void copySlot(bool haveSet, const float* y, float* o, int n) noexcept
    {
        if (haveSet)
            std::memcpy(o, y, sizeof(float) * static_cast<std::size_t>(n));
        else
            std::fill(o, o + n, 0.0f);
    }

    /**
     * Output for [time, time + n): the playing set, during a crossfade mixed with the incoming one
     * (CrossfadeLaw per receiver), or with `split` both sets apart and the weight (P5-06d).
     */
    void renderSegment(float* const* out, int offset, int n, const ConvolverSwitchOutput* split) noexcept
    {
        const int a = active;
        const int b = incoming();
        const bool haveOld = slots[a] != nullptr;
        const bool fading = phase == ConvolverPhase::Crossfading;
        const bool haveNew = fading && slots[b] != nullptr;
        if (haveOld)
            renderSlot(a, n);
        if (haveNew)
            renderSlot(b, n);

        const float invFade = 1.0f / static_cast<float>(fadeLength);
        const auto t0 = static_cast<float>(time - fadeStart);
        if (split != nullptr)
        {
            float* weight = split->weight + offset;
            for (int i = 0; i < n; ++i) // linear, 0 at fadeStart (as below)
                weight[i] = fading ? (t0 + static_cast<float>(i)) * invFade : ConvolverSwitchOutput::kNoCrossfade;
            for (int r = 0; r < limits.numReceivers; ++r)
            {
                copySlot(haveOld, mixBuffer(a, r), out[r] + offset, n);
                copySlot(haveNew, mixBuffer(b, r), split->incoming[r] + offset, n);
            }
            return;
        }
        for (int r = 0; r < limits.numReceivers; ++r)
        {
            float* o = out[r] + offset;
            const float* ya = mixBuffer(a, r);
            const float* yb = mixBuffer(b, r);
            if (!fading)
            {
                copySlot(haveOld, ya, o, n);
                continue;
            }
            CrossfadeLaw fade = fades[r];
            for (int i = 0; i < n; ++i)
            {
                const float w = (t0 + static_cast<float>(i)) * invFade; // linear, 0 at fadeStart
                o[i] = fade.next(w, haveOld ? ya[i] : 0.0f, haveNew ? yb[i] : 0.0f);
            }
            fades[r] = fade;
        }
    }

    void run(const float* const* in, float* const* out, int numSamples, const ConvolverSwitchOutput* split) noexcept
    {
        if (!prepared || numSamples <= 0)
            return;
        ScopedFlushDenormals flushDenormals;

        retryHeldBack();
        pickUpPending();
        for (int pos = 0; pos < numSamples;)
        {
            updatePhase();
            int n = std::min<int>(numSamples - pos, kTick - static_cast<int>(time % kTick));
            if (phase == ConvolverPhase::Crossfading)
                n = static_cast<int>(std::min<std::int64_t>(n, fadeStart + fadeLength - time));
            else if (phase == ConvolverPhase::WarmingUp)
            {
                const std::int64_t ready = readyTime();
                if (ready > time)
                    n = static_cast<int>(std::min<std::int64_t>(n, ready - time));
            }

            writeInput(in, pos, n); // before any output: in and out may alias
            renderSegment(out, pos, n, split);
            head.advance(n);
            time += n;
            if (time % kTick == 0)
                runTick();
            pos += n;
        }
        updatePhase();
    }

    void runTick() noexcept
    {
        for (std::size_t k = 0; k < stages.size(); ++k)
        {
            const StageKernels kernels[FftStage::kSlots] { stageKernels(0, k), stageKernels(1, k) };
            stages[k]->tick(time, ring, kernels);
        }
    }
};

// ----------------------------------------------------------------------------------- Convolver
Convolver::Convolver() : impl_(std::make_unique<Impl>()) {}

Convolver::~Convolver() { impl_->dropAll(); }

bool Convolver::prepare(const ConvolverLimits& limits)
{
    Impl& m = *impl_;
    m.dropAll();
    m.prepared = false;
    m.stages.clear();
    if (!validLimits(limits))
        return false;

    m.limits = limits;
    m.limits.activeInputs = inputMask(limits.activeInputs, limits.numSources);
    m.inputs = InputMap::of(m.limits.activeInputs, limits.numSources);
    m.maxIrLength = static_cast<int>(std::ceil(limits.maxIrSeconds * limits.sampleRate - 1e-6));
    const long fade = std::lround(limits.crossfadeSeconds * limits.sampleRate);
    m.fadeLength = std::max(1, static_cast<int>(fade));
    m.maxPlan = PartitionPlan::make(m.maxIrLength);

    int largestBlock = kTick;
    for (const auto& layout : m.maxPlan.stages)
    {
        auto stage = std::make_unique<FftStage>();
        if (!stage->prepare(layout, m.inputs, limits.numReceivers))
        {
            m.stages.clear();
            return false;
        }
        m.stages.push_back(std::move(stage));
        largestBlock = std::max(largestBlock, layout.blockSize);
    }

    // The forward FFT of block j may run until (j + 2) B and reads back to jB - B: 3B samples.
    std::int64_t ringSize = 1;
    while (ringSize < 3 * static_cast<std::int64_t>(largestBlock) + 2 * kTick)
        ringSize <<= 1;
    m.ring.size = ringSize;
    m.ring.samples.assign(static_cast<std::size_t>(ringSize) * static_cast<std::size_t>(m.inputs.count), 0.0f);
    m.head.prepare(limits.numSources);
    m.mix.assign(static_cast<std::size_t>(FftStage::kSlots) * limits.numReceivers * kTick, 0.0f);

    m.layoutKey = gLayoutKeys.fetch_add(1, std::memory_order_relaxed) + 1;
    m.time = 0;
    m.pickupTime = 0;
    m.fadeStart = -1;
    m.audible.store(0, std::memory_order_release);
    m.prepared = true;
    return true;
}

bool Convolver::setActiveInputs(std::uint32_t inputs)
{
    Impl& m = *impl_;
    if (!m.prepared)
        return false;
    const std::uint32_t mask = inputMask(inputs, m.limits.numSources);
    if (mask == 0)
        return false;
    if (mask == m.limits.activeInputs)
        return true;

    // Allocate everything first: a std::bad_alloc leaves the convolver as it was.
    const InputMap map = InputMap::of(mask, m.limits.numSources);
    std::vector<AlignedFloats> delayLines;
    delayLines.reserve(m.stages.size());
    for (const auto& stage : m.stages)
        delayLines.push_back(stage->makeDelayLine(map.count));
    std::vector<float> ring(static_cast<std::size_t>(m.ring.size) * static_cast<std::size_t>(map.count), 0.0f);

    // Commit (no throw from here): as reset(), with the new rows. The kernel sets stay.
    if (m.phase != ConvolverPhase::Idle)
        m.switchToIncoming(); // without input history the new set is complete at once
    m.publishAudible(m.active);
    for (std::size_t k = 0; k < m.stages.size(); ++k)
        m.stages[k]->setInputs(map, std::move(delayLines[k]));
    m.ring.samples.swap(ring);
    m.inputs = map;
    m.limits.activeInputs = mask;
    m.time = 0;
    m.fadeStart = -1;
    m.head.reset();
    return true;
}

bool Convolver::isPrepared() const noexcept { return impl_->prepared; }
const ConvolverLimits& Convolver::limits() const noexcept { return impl_->limits; }
int Convolver::maxIrLength() const noexcept { return impl_->prepared ? impl_->maxIrLength : 0; }
int Convolver::crossfadeLength() const noexcept { return impl_->fadeLength; }

std::unique_ptr<KernelSet> Convolver::makeKernels(const ImpulseResponseSet& irs) const
{
    const Impl& m = *impl_;
    if (!m.prepared || irs.numSources != m.limits.numSources
        || irs.numReceivers != m.limits.numReceivers || irs.length < 0
        || irs.length > m.maxIrLength
        || std::abs(irs.sampleRate - m.limits.sampleRate) > 1e-6 * m.limits.sampleRate)
        return nullptr;
    const std::size_t paths = static_cast<std::size_t>(irs.numPaths());
    if (irs.data.size() < paths * static_cast<std::size_t>(irs.length))
        return nullptr;

    const PartitionPlan plan = PartitionPlan::make(irs.length);
    std::unique_ptr<KernelSet> set(new KernelSet());
    set->numSources_ = irs.numSources;
    set->numReceivers_ = irs.numReceivers;
    set->length_ = irs.length;
    set->sampleRate_ = irs.sampleRate;
    set->layoutKey_ = m.layoutKey;
    set->ownerLive_ = m.live;
    m.live->fetch_add(1, std::memory_order_acq_rel);
    set->headLength_ = plan.headLength;

    // Path list (receiver-major): only paths with a non-zero sample are stored.
    auto& receiverPaths = set->receiverPaths_;
    auto& pathSources = set->pathSources_;
    receiverPaths.assign(static_cast<std::size_t>(irs.numReceivers) + 1, 0);
    pathSources.reserve(paths);
    for (int r = 0; r < irs.numReceivers; ++r)
    {
        receiverPaths[static_cast<std::size_t>(r)] = static_cast<int>(pathSources.size());
        for (int s = 0; s < irs.numSources; ++s)
            if (irs.length > 0 && pathIsStored(irs.path(r, s), irs.length))
                pathSources.push_back(s);
    }
    const std::size_t stored = pathSources.size();
    receiverPaths.back() = static_cast<int>(stored);

    set->numFloats_ = stored * plan.floatsPerPath();
    if (set->numFloats_ > 0)
    {
        set->data_.reset(
            static_cast<float*>(pffft_aligned_malloc(set->numFloats_ * sizeof(float))));
        if (set->data_ == nullptr)
            throw std::bad_alloc();
    }
    float* data = set->data_.get();

    // Layout: head taps of all stored paths, then per stage the partition spectra of all stored
    // paths (stored path i, partition p at (i * partitions + p) * 2B).
    std::size_t offset = stored * kHeadLength;
    for (const auto& stage : plan.stages)
    {
        set->stagePartitions_.push_back(stage.partitions);
        set->stageData_.push_back(offset);
        offset += stored * static_cast<std::size_t>(stage.partitions) * 2u
                  * static_cast<std::size_t>(stage.blockSize);
    }
    assert(offset == set->numFloats_);
    if (stored == 0)
        return set; // silent set: nothing to transform

    const int largestFft = plan.stages.empty() ? 0 : 2 * plan.stages.back().blockSize;
    AlignedFloats scratch(static_cast<std::size_t>(largestFft));
    AlignedFloats work(static_cast<std::size_t>(largestFft));
    for (int r = 0; r < irs.numReceivers; ++r)
        for (int i = receiverPaths[static_cast<std::size_t>(r)];
             i < receiverPaths[static_cast<std::size_t>(r) + 1]; ++i)
        {
            const auto path = static_cast<std::size_t>(i);
            const float* h = irs.path(r, pathSources[path]);
            float* headTaps = data + path * kHeadLength;
            std::fill(headTaps, headTaps + kHeadLength, 0.0f);
            std::copy(h, h + plan.headLength, headTaps);

            for (std::size_t k = 0; k < plan.stages.size(); ++k)
            {
                const auto& stage = plan.stages[k];
                const std::size_t fft = 2u * static_cast<std::size_t>(stage.blockSize);
                for (int p = 0; p < stage.partitions; ++p)
                {
                    const int first = stage.offset + p * stage.blockSize;
                    const std::size_t index = path * stage.partitions + static_cast<std::size_t>(p);
                    float* spectrum = data + set->stageData_[k] + index * fft;
                    m.stages[k]->transformPartition(h + first, irs.length - first, spectrum,
                                                    scratch.data(), work.data());
                }
            }
        }
    return set;
}

bool Convolver::submit(std::unique_ptr<KernelSet> kernels, std::uint64_t tag)
{
    Impl& m = *impl_;
    if (kernels == nullptr || !m.prepared || kernels->layoutKey_ != m.layoutKey)
        return false;
    kernels->tag_ = tag; // published together with the set by the release below
    delete m.pending.exchange(kernels.release(), std::memory_order_acq_rel);
    return true;
}

int Convolver::liveKernelSets() const noexcept { return impl_->live->load(std::memory_order_acquire); }

std::size_t Convolver::kernelSetBytes(int storedPaths, int length)
{
    if (storedPaths <= 0 || length <= 0)
        return 0; // a set of length 0 stores no path
    return static_cast<std::size_t>(storedPaths) * PartitionPlan::make(length).floatsPerPath()
           * sizeof(float);
}

int Convolver::collectRetired()
{
    int count = 0;
    while (KernelSet* k = impl_->retired.pop())
    {
        delete k;
        ++count;
    }
    return count;
}

void Convolver::process(const float* const* in, float* const* out, int numSamples) noexcept
{
    impl_->run(in, out, numSamples, nullptr);
}

void Convolver::process(const float* const* in, float* const* out, int numSamples,
                        const ConvolverSwitchOutput& split) noexcept
{
    impl_->run(in, out, numSamples, &split);
}

void Convolver::reset() noexcept
{
    Impl& m = *impl_;
    if (!m.prepared)
        return;
    if (m.phase != ConvolverPhase::Idle)
        m.switchToIncoming(); // without input history the new set is complete at once
    m.publishAudible(m.active); // the set that plays from now on
    m.time = 0;
    m.fadeStart = -1;
    for (auto& stage : m.stages)
        stage->reset();
    m.head.reset();
}

ConvolverPhase Convolver::phase() const noexcept { return impl_->phase; }
std::int64_t Convolver::position() const noexcept { return impl_->time; }
std::int64_t Convolver::crossfadeStart() const noexcept { return impl_->fadeStart; }

std::uint64_t Convolver::audibleTag() const noexcept
{
    return impl_->audible.load(std::memory_order_acquire);
}
} // namespace nowave
