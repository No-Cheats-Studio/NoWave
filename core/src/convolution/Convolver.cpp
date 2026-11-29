// Zero-latency convolver: FIR head + non-uniform FFT stages, lock-free kernel handover, linear
// crossfade (phase-1 plan 3.7).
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

bool validLimits(const ConvolverLimits& l) noexcept
{
    return l.sampleRate >= kMinSampleRate && l.sampleRate <= kMaxSampleRate
           && l.numSources >= 1 && l.numSources <= kMaxSources && l.numReceivers >= 1
           && l.numReceivers <= kMaxReceivers && std::isfinite(l.maxIrSeconds)
           && l.maxIrSeconds > 0.0 && l.maxIrSeconds <= kMaxIrSeconds;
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

    // ---- audio thread
    InputRing ring;
    FirHead head;
    KernelSet* slots[FftStage::kSlots] {};
    int active = 0;                 // slot that plays; the other one is incoming (or empty)
    KernelSet* heldBack = nullptr;  // retired set waiting for room in the retire queue
    ConvolverPhase phase = ConvolverPhase::Idle;
    std::int64_t time = 0;
    std::int64_t pickupTime = 0;
    std::int64_t fadeStart = -1;
    std::vector<float> mix;         // kSlots x numReceivers x kTick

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
        return { set->data_.get() + set->stageData_[stage], set->stagePartitions_[stage] };
    }

    void writeInput(const float* const* in, int offset, int n) noexcept
    {
        const std::int64_t mask = ring.size - 1;
        const std::int64_t at = time & mask;
        const std::int64_t first = std::min<std::int64_t>(n, ring.size - at);
        for (int s = 0; s < limits.numSources; ++s)
        {
            const float* x = in[s] + offset;
            float* r = ring.channel(s);
            std::memcpy(r + at, x, sizeof(float) * static_cast<std::size_t>(first));
            if (first < n)
                std::memcpy(r, x + first, sizeof(float) * static_cast<std::size_t>(n - first));
            head.write(s, x, n);
        }
    }

    /** The slot's full output for [time, time + n) of every receiver into its mix scratch. */
    void renderSlot(int slot, int n) noexcept
    {
        const KernelSet* set = slots[slot];
        const int S = limits.numSources;
        for (int r = 0; r < limits.numReceivers; ++r)
        {
            float* y = mixBuffer(slot, r);
            std::fill(y, y + n, 0.0f);
            for (int s = 0; s < S; ++s)
            {
                const float* taps = set->data_.get()
                                    + static_cast<std::size_t>(r * S + s) * Convolver::kHeadLength;
                FirHead::accumulate(taps, set->headLength_, head.segment(s), y, n);
            }
            for (std::size_t k = 0; k < set->stagePartitions_.size(); ++k)
                stages[k]->addOutput(slot, r, time, n, y);
        }
    }

    void renderSegment(float* const* out, int offset, int n) noexcept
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
        for (int r = 0; r < limits.numReceivers; ++r)
        {
            float* o = out[r] + offset;
            const float* ya = mixBuffer(a, r);
            const float* yb = mixBuffer(b, r);
            if (!fading)
            {
                if (haveOld)
                    std::memcpy(o, ya, sizeof(float) * static_cast<std::size_t>(n));
                else
                    std::fill(o, o + n, 0.0f);
                continue;
            }
            const auto t0 = static_cast<float>(time - fadeStart);
            for (int i = 0; i < n; ++i)
            {
                const float w = (t0 + static_cast<float>(i)) * invFade; // linear, 0 at fadeStart
                const float old = haveOld ? ya[i] : 0.0f;
                const float neu = haveNew ? yb[i] : 0.0f;
                o[i] = (1.0f - w) * old + w * neu;
            }
        }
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
    m.maxIrLength = static_cast<int>(std::ceil(limits.maxIrSeconds * limits.sampleRate - 1e-6));
    const long fade = std::lround(kCrossfadeSeconds * limits.sampleRate);
    m.fadeLength = std::max(1, static_cast<int>(fade));
    m.maxPlan = PartitionPlan::make(m.maxIrLength);

    int largestBlock = kTick;
    for (const auto& layout : m.maxPlan.stages)
    {
        auto stage = std::make_unique<FftStage>();
        if (!stage->prepare(layout, limits.numSources, limits.numReceivers))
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
    m.ring.samples.assign(static_cast<std::size_t>(ringSize) * limits.numSources, 0.0f);
    m.head.prepare(limits.numSources);
    m.mix.assign(static_cast<std::size_t>(FftStage::kSlots) * limits.numReceivers * kTick, 0.0f);

    m.layoutKey = gLayoutKeys.fetch_add(1, std::memory_order_relaxed) + 1;
    m.time = 0;
    m.pickupTime = 0;
    m.fadeStart = -1;
    m.prepared = true;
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
    set->numFloats_ = paths * plan.floatsPerPath();
    set->data_.reset(static_cast<float*>(pffft_aligned_malloc(set->numFloats_ * sizeof(float))));
    if (set->data_ == nullptr)
        throw std::bad_alloc();
    float* data = set->data_.get();

    // Layout: head taps of all paths, then per stage the partition spectra of all paths.
    std::size_t offset = paths * kHeadLength;
    for (const auto& stage : plan.stages)
    {
        set->stagePartitions_.push_back(stage.partitions);
        set->stageData_.push_back(offset);
        offset += paths * static_cast<std::size_t>(stage.partitions) * 2u
                  * static_cast<std::size_t>(stage.blockSize);
    }
    assert(offset == set->numFloats_);

    const int largestFft = plan.stages.empty() ? 0 : 2 * plan.stages.back().blockSize;
    AlignedFloats scratch(static_cast<std::size_t>(largestFft));
    AlignedFloats work(static_cast<std::size_t>(largestFft));
    for (int r = 0; r < irs.numReceivers; ++r)
        for (int s = 0; s < irs.numSources; ++s)
        {
            const std::size_t path = static_cast<std::size_t>(r * irs.numSources + s);
            const float* h = irs.path(r, s);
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

bool Convolver::submit(std::unique_ptr<KernelSet> kernels)
{
    Impl& m = *impl_;
    if (kernels == nullptr || !m.prepared || kernels->layoutKey_ != m.layoutKey)
        return false;
    delete m.pending.exchange(kernels.release(), std::memory_order_acq_rel);
    return true;
}

int Convolver::liveKernelSets() const noexcept { return impl_->live->load(std::memory_order_acquire); }

std::size_t Convolver::kernelSetBytes(int paths, int length)
{
    if (paths <= 0)
        return 0;
    return static_cast<std::size_t>(paths) * PartitionPlan::make(std::max(0, length)).floatsPerPath()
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
    Impl& m = *impl_;
    if (!m.prepared || numSamples <= 0)
        return;
    ScopedFlushDenormals flushDenormals;

    m.retryHeldBack();
    m.pickUpPending();
    for (int pos = 0; pos < numSamples;)
    {
        m.updatePhase();
        int n = std::min<int>(numSamples - pos, kTick - static_cast<int>(m.time % kTick));
        if (m.phase == ConvolverPhase::Crossfading)
            n = static_cast<int>(std::min<std::int64_t>(n, m.fadeStart + m.fadeLength - m.time));
        else if (m.phase == ConvolverPhase::WarmingUp)
        {
            const std::int64_t ready = m.readyTime();
            if (ready > m.time)
                n = static_cast<int>(std::min<std::int64_t>(n, ready - m.time));
        }

        m.writeInput(in, pos, n); // before any output: in and out may alias
        m.renderSegment(out, pos, n);
        m.head.advance(n);
        m.time += n;
        if (m.time % kTick == 0)
            m.runTick();
        pos += n;
    }
    m.updatePhase();
}

void Convolver::reset() noexcept
{
    Impl& m = *impl_;
    if (!m.prepared)
        return;
    if (m.phase != ConvolverPhase::Idle)
        m.switchToIncoming(); // without input history the new set is complete at once
    m.time = 0;
    m.fadeStart = -1;
    for (auto& stage : m.stages)
        stage->reset();
    m.head.reset();
}

ConvolverPhase Convolver::phase() const noexcept { return impl_->phase; }
std::int64_t Convolver::position() const noexcept { return impl_->time; }
std::int64_t Convolver::crossfadeStart() const noexcept { return impl_->fadeStart; }
} // namespace nowave
