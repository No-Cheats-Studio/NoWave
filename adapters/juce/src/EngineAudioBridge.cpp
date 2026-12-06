#include <nowave/juce/EngineAudioBridge.h>

#include <nowave/convolution/Convolver.h>

#include <juce_core/juce_core.h>

#include <string_view>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace nowave::juce_adapter
{
namespace
{
constexpr double kInvSqrt2 = 0.70710678118654752440;
constexpr double kHalf = 0.5;
// Mono input into two slots (see routing in the header): unscaled.
constexpr float kMonoToTwoSlotsGain = 1.0f;
// Below this smoothed power (about -150 dBFS) the gain is kept: silence carries no correlation.
constexpr double kSilentPower = 1.0e-15;

// LayoutStore word: bits 0-7 slot mask, bit 8 two receivers, bits 9-63 the IR serial.
constexpr int kSerialShift = 9;
constexpr std::uint64_t kSerialMask = ~std::uint64_t { 0 } >> kSerialShift;

void copy(float* destination, const float* source, int numSamples) noexcept
{
    std::memcpy(destination, source, sizeof(float) * static_cast<std::size_t>(numSamples));
}

void clear(float* destination, int numSamples) noexcept
{
    std::memset(destination, 0, sizeof(float) * static_cast<std::size_t>(numSamples));
}

void scaled(float* destination, const float* source, float gain, int numSamples) noexcept
{
    for (int i = 0; i < numSamples; ++i)
        destination[i] = gain * source[i];
}

// True if any sample of the path is not zero (paths of unused emitters are exactly zero).
bool carriesSignal(const float* path, int length) noexcept
{
    for (int i = 0; i < length; ++i)
        if (path[i] != 0.0f)
            return true;
    return false;
}

// Engine sources with an audio input: both slots of the main group and of every sidechain whose bus
// has channels (review R4a-M1, decision F9 B: only they get the convolver's FFT delay lines).
constexpr std::uint32_t kMainInputs = (1u << kSlotsPerGroup) - 1u;

std::uint32_t activeInputsOf(const BusChannels& in) noexcept
{
    std::uint32_t inputs = kMainInputs;
    for (int bus = 1; bus < routing::kMaxBuses; ++bus)
        if (in.of(bus) > 0)
            inputs |= kMainInputs << (kSlotsPerGroup * bus);
    return inputs;
}
} // namespace

void PowerPreservingDownmix::prepare(double sampleRate) noexcept
{
    if (sampleRate > 0.0 && std::isfinite(sampleRate))
        coefficient = std::exp(-1.0 / (kTimeConstantSeconds * sampleRate));
    reset();
}

void PowerPreservingDownmix::reset() noexcept
{
    powerA = 0.0;
    powerB = 0.0;
    powerSum = 0.0;
    currentGain = static_cast<float>(kInvSqrt2);
}

void PowerPreservingDownmix::process(const float* a, const float* b, float* out, int numSamples) noexcept
{
    const double c = coefficient;
    const double d = 1.0 - c;
    double gain = currentGain;
    for (int i = 0; i < numSamples; ++i)
    {
        const double x = a[i];
        const double y = b[i];
        const double sum = x + y;
        powerA = c * powerA + d * x * x;
        powerB = c * powerB + d * y * y;
        powerSum = c * powerSum + d * sum * sum;
        const double mean = 0.5 * (powerA + powerB);
        if (mean > kSilentPower)
        {
            // power(out) = gain^2 * powerSum = mean. Opposite channels (powerSum ~ 0) end at the
            // upper clamp, identical ones at 1/2.
            gain = powerSum > 0.0 ? std::clamp(std::sqrt(mean / powerSum), kHalf, kInvSqrt2) : kInvSqrt2;
        }
        out[i] = static_cast<float>(gain * sum);
    }
    if (!std::isfinite(powerA) || !std::isfinite(powerB) || !std::isfinite(powerSum))
    {
        reset(); // NaN or Inf in the input must not stick
        return;
    }
    // Long silence: no denormals.
    if (powerA < 1.0e-30)
        powerA = 0.0;
    if (powerB < 1.0e-30)
        powerB = 0.0;
    if (powerSum < 1.0e-30)
        powerSum = 0.0;
    currentGain = static_cast<float>(gain);
}

int BusChannels::of(int bus) const noexcept
{
    if (bus == 0)
        return main;
    if (bus >= 1 && bus <= static_cast<int>(sidechain.size()))
        return sidechain[static_cast<std::size_t>(bus - 1)];
    return 0;
}

bool BusChannels::valid() const noexcept
{
    if (main < 1 || main > routing::kMaxHostChannels)
        return false;
    return std::all_of(sidechain.begin(), sidechain.end(),
                       [](int channels) { return channels >= 0 && channels <= routing::kMaxHostChannels; });
}

namespace routing
{
void toSources(const float* const* host, int hostChannels, float* const* slots, GroupRouting mode,
               int numSamples, PowerPreservingDownmix& downmix) noexcept
{
    if (numSamples <= 0)
        return;
    if (hostChannels <= 0)
    {
        clear(slots[0], numSamples);
        clear(slots[1], numSamples);
        return;
    }
    if (hostChannels == 1)
    {
        scaled(slots[0], host[0], kMonoToTwoSlotsGain, numSamples);
        scaled(slots[1], host[0], kMonoToTwoSlotsGain, numSamples);
        return;
    }
    if (mode == GroupRouting::Split)
        copy(slots[0], host[0], numSamples);
    else
        downmix.process(host[0], host[1], slots[0], numSamples);
    copy(slots[1], host[1], numSamples);
}

void toHost(const float* const* receivers, int activeReceivers, float* const* host, int hostChannels,
            int numSamples, PowerPreservingDownmix& downmix) noexcept
{
    if (numSamples <= 0)
        return;
    if (hostChannels >= 2)
    {
        copy(host[0], receivers[0], numSamples);
        copy(host[1], receivers[activeReceivers >= 2 ? 1 : 0], numSamples);
        return;
    }
    if (activeReceivers >= 2)
        downmix.process(receivers[0], receivers[1], host[0], numSamples);
    else
        copy(host[0], receivers[0], numSamples);
}

void dry(const float* const* in, int inputs, float* const* out, int outputs, int numSamples,
         PowerPreservingDownmix& downmix) noexcept
{
    if (numSamples <= 0)
        return;
    if (inputs >= 2 && outputs >= 2)
    {
        copy(out[0], in[0], numSamples);
        copy(out[1], in[1], numSamples);
    }
    else if (inputs >= 2)
        downmix.process(in[0], in[1], out[0], numSamples);
    else
        for (int ch = 0; ch < std::min(outputs, kMaxHostChannels); ++ch)
            copy(out[ch], in[0], numSamples);
}
} // namespace routing

// --- Ramp --------------------------------------------------------------------------------------

void EngineAudioBridge::Ramp::jump(float to) noexcept
{
    value = to;
    target = to;
    step = 0.0f;
    remaining = 0;
}

void EngineAudioBridge::Ramp::moveTo(float to, int samples) noexcept
{
    if (to == value)
    {
        jump(to);
        return;
    }
    samples = std::max(samples, 1);
    target = to;
    step = (to - value) / static_cast<float>(samples);
    remaining = samples;
}

float EngineAudioBridge::Ramp::next() noexcept
{
    if (remaining > 0)
        value = --remaining == 0 ? target : value + step;
    return value;
}

void EngineAudioBridge::Ramp::advance(int samples) noexcept
{
    if (remaining <= 0 || samples <= 0)
        return;
    if (samples >= remaining)
    {
        jump(target);
        return;
    }
    value += step * static_cast<float>(samples);
    remaining -= samples;
}

// --- LayoutStore -------------------------------------------------------------------------------

void EngineAudioBridge::LayoutStore::push(std::uint64_t serial, RoutingLayout layout) noexcept
{
    if (serial == 0)
        return; // 0 means "no IR" and is never a published serial
    const std::uint64_t word = ((serial & kSerialMask) << kSerialShift)
                               | (layout.twoReceivers ? std::uint64_t { 0x100 } : std::uint64_t { 0 })
                               | layout.slotMask;
    const std::uint32_t place = nextPlace.fetch_add(1, std::memory_order_relaxed) % kPlaces;
    places[place].store(word, std::memory_order_release); // overwrites the oldest pair
    latestSerial.store(serial, std::memory_order_release);
}

bool EngineAudioBridge::LayoutStore::find(std::uint64_t serial, RoutingLayout& layout) const noexcept
{
    const std::uint64_t key = serial & kSerialMask;
    for (const auto& place : places)
    {
        const std::uint64_t word = place.load(std::memory_order_acquire);
        if (word != 0 && (word >> kSerialShift) == key)
        {
            layout.slotMask = static_cast<std::uint8_t>(word & 0xff);
            layout.twoReceivers = (word & 0x100) != 0;
            return true;
        }
    }
    return false;
}

bool EngineAudioBridge::LayoutStore::newest(std::uint64_t& serial, RoutingLayout& layout) const noexcept
{
    // Serials grow with every published IR: the largest stored one is the newest pair.
    std::uint64_t newestWord = 0;
    for (const auto& place : places)
    {
        const std::uint64_t word = place.load(std::memory_order_acquire);
        if ((word >> kSerialShift) > (newestWord >> kSerialShift))
            newestWord = word;
    }
    if (newestWord == 0)
        return false;
    serial = newestWord >> kSerialShift;
    layout.slotMask = static_cast<std::uint8_t>(newestWord & 0xff);
    layout.twoReceivers = (newestWord & 0x100) != 0;
    return true;
}

// --- EngineAudioBridge -------------------------------------------------------------------------

EngineConfig EngineAudioBridge::defaultConfig()
{
    EngineConfig config;
    config.sampleRate = 48000.0;
    config.maxBlockSize = 512;
    config.numSources = kNumSources;
    config.numReceivers = kNumReceivers;
    config.activeInputs = kMainInputs; // prepare() adds the sidechains whose bus has channels
    config.crossfadeSeconds = kCrossfadeSeconds; // the routing switches along with it (P5-06d)
    // maxIrSeconds, memoryBudgetBytes, normalization and cpuThreads keep the defaults of
    // decisions E2 (10 s, 1 GiB), E1 (per receiver, per source group P3-Q2) and E5 (half of the
    // cores).
    config.log = [](LogLevel, std::string_view message)
    { juce::Logger::writeToLog(juce::String::fromUTF8(message.data(), static_cast<int>(message.size()))); };
    return config;
}

EngineAudioBridge::RoutingLayout EngineAudioBridge::routingOf(const ImpulseResponseSet& irs) noexcept
{
    RoutingLayout layout;
    const int receivers = std::min(irs.numReceivers, kNumReceivers);
    const int sources = std::min(irs.numSources, kNumSources);
    if (irs.length <= 0 || irs.data.size() < static_cast<std::size_t>(irs.numPaths()) * static_cast<std::size_t>(irs.length))
        return layout;
    for (int r = 0; r < receivers; ++r)
        for (int s = 0; s < sources; ++s)
            if (carriesSignal(irs.path(r, s), irs.length))
            {
                layout.slotMask = static_cast<std::uint8_t>(layout.slotMask | (1u << s));
                if (r >= 1)
                    layout.twoReceivers = true;
            }
    return layout;
}

EngineAudioBridge::EngineAudioBridge(EngineConfig config)
{
    config.numSources = kNumSources;
    config.numReceivers = kNumReceivers;
    // Until prepare() names the buses only the main input (no delay lines for 6 sidechain slots at
    // construction, e.g. while a host loads a project with many instances).
    config.activeInputs = kMainInputs;
    config.crossfadeSeconds = kCrossfadeSeconds; // routeInputs()/routeOutputs() switch along with it
    for (auto& g : gain)
        g.jump(1.0f);
    for (auto& g : requestedGain)
        g.store(1.0f, std::memory_order_relaxed);
    engine_ = std::make_unique<Engine>(std::move(config));
    // Simulation thread: the serial of the IR passed in is publishedIrSerial() (P3-05); once
    // audibleIrSerial() reports it, this pair is already stored (the release follows the callback).
    // The status callback ends every pass that was not skipped or cancelled (passCount()).
    engine_->setCallbacks(
        [this](const EngineStatus&)
        {
            {
                const std::lock_guard<std::mutex> lock(passMutex);
                passes.fetch_add(1, std::memory_order_acq_rel);
            }
            passEnded.notify_all();
        },
        [this](std::shared_ptr<const ImpulseResponseSet> irs)
        {
            if (irs != nullptr)
                layouts.push(engine_->publishedIrSerial(), routingOf(*irs));
        });
}

EngineAudioBridge::~EngineAudioBridge()
{
    // Stops the simulation thread before the members its IR callback touches go away.
    engine_.reset();
}

bool EngineAudioBridge::prepare(double sampleRate, int maxBlockSize, int numInputs, int numOutputs)
{
    BusChannels in;
    in.main = numInputs;
    return prepare(sampleRate, maxBlockSize, in, numOutputs);
}

bool EngineAudioBridge::prepare(double sampleRate, int maxBlockSize, BusChannels in, int numOutputs)
{
    if (!in.valid() || numOutputs < 1 || numOutputs > routing::kMaxHostChannels || maxBlockSize < kMinBlockSize
        || maxBlockSize > kMaxBlockSize)
        return false;
    // Delay lines only for the buses with channels (F9 B); at the same rate the IR keeps playing.
    if (!engine_->prepare(sampleRate, maxBlockSize, activeInputsOf(in)))
        return false;
    if (maxBlockSize != blockSize)
    {
        constexpr int rows = kNumSources + 2 * kNumReceivers + 1 + routing::kMaxHostChannels;
        scratch.assign(static_cast<std::size_t>(rows) * static_cast<std::size_t>(maxBlockSize), 0.0f);
        const auto row = [&](int index) { return scratch.data() + static_cast<std::size_t>(index) * static_cast<std::size_t>(maxBlockSize); };
        int next = 0;
        for (auto*& r : sourceRows)
            r = row(next++);
        for (auto*& r : receiverRows)
            r = row(next++);
        for (auto*& r : incomingRows)
            r = row(next++);
        weightRow = row(next++);
        for (auto*& r : incomingHostRows)
            r = row(next++);
        blockSize = maxBlockSize;
    }
    for (auto& downmix : sourceDownmix)
        downmix.prepare(sampleRate);
    receiverDownmix.prepare(sampleRate);
    incomingDownmix.prepare(sampleRate);
    fadeLength = std::max(1, static_cast<int>(std::lround(kCrossfadeSeconds * sampleRate)));
    gainRampLength = std::max(1, static_cast<int>(std::lround(Convolver::kCrossfadeSeconds * sampleRate)));
    buses = in;
    outputs = numOutputs;

    // Routing state: blends finish; the routing of the IR that plays now stays (a new sample rate
    // plays silence until the resynthesised IR fades in, which then switches at once). New inputs
    // end a running kernel switch at once (as reset()): then the routing of the new set applies.
    for (auto& ramp : split)
        ramp.jump(ramp.target);
    for (std::size_t g = 0; g < gain.size(); ++g)
        gain[g].jump(requestedGain[g].load(std::memory_order_relaxed));
    endCrossfade();
    crossfadeLeft = 0;
    routingPending = 0;
    followAtOnce();

    prepared = true;
    engine_->start();
    return true;
}

void EngineAudioBridge::release()
{
    engine_->stop();
}

bool EngineAudioBridge::waitForPass(std::uint64_t after, std::chrono::milliseconds timeout,
                                    const std::atomic<bool>* cancel) const
{
    using Clock = std::chrono::steady_clock;
    const auto deadline = Clock::now() + std::max(timeout, std::chrono::milliseconds { 0 });
    std::unique_lock<std::mutex> lock(passMutex);
    while (passes.load(std::memory_order_acquire) <= after)
    {
        if (cancel != nullptr && cancel->load(std::memory_order_acquire))
            return false;
        const auto now = Clock::now();
        if (now >= deadline)
            return false;
        const auto until = cancel != nullptr ? std::min(deadline, now + std::chrono::milliseconds { kCancelPollMs })
                                             : deadline;
        passEnded.wait_until(lock, until);
    }
    return true;
}

bool EngineAudioBridge::setSourceGain(int group, float value) noexcept
{
    if (group < 1 || group >= routing::kMaxBuses || !std::isfinite(value) || value < 0.0f)
        return false;
    requestedGain[static_cast<std::size_t>(group)].store(value, std::memory_order_relaxed);
    return true;
}

void EngineAudioBridge::adopt(RoutingLayout layout, bool atOnce) noexcept
{
    // Inputs: blend over the rest of the kernel crossfade, so both end together (P5-06d); a routing
    // that arrives after its crossfade blends over a whole crossfade length.
    const int blend = crossfadeLeft > 0 ? crossfadeLeft : fadeLength;
    for (int g = 0; g < routing::kMaxBuses; ++g)
    {
        const unsigned slots = (layout.slotMask >> (kSlotsPerGroup * g)) & 0x3u;
        if (slots == 0)
            continue; // the group is silent in this IR: its routing does not matter, keep it
        const float target = slots == 0x1u ? 0.0f : 1.0f; // only the first slot: one emitter
        Ramp& ramp = split[static_cast<std::size_t>(g)];
        if (atOnce)
            ramp.jump(target);
        else if (target != ramp.target)
        {
            // Level-compensated (routeInputs): both routings feed the slot with the same mean
            // power, but their linear mix would dip (correlated, not identical signals).
            ramp.moveTo(target, blend);
            splitLaw[static_cast<std::size_t>(g)].reset();
        }
    }

    // Outputs: routeOutputs() maps the incoming IR's receivers with this routing from the start of
    // its crossfade (it started in the piece just processed or starts with the next one).
    audibleTwo = layout.twoReceivers;
    if (atOnce)
    {
        playingTwo = audibleTwo;
        incomingTwo = audibleTwo;
        routingPending = 0;
    }
    else
        routingPending = 2; // this piece and the next one (routeOutputs())
}

// Audio thread: takes the routing over when the kernel crossfade to its IR starts.
void EngineAudioBridge::followIrSerial() noexcept
{
    const std::uint64_t audible = engine_->audibleIrSerial();
    if (audible == lastAudible)
        return;
    const bool fromSilence = lastAudible == 0; // nothing played: nothing to blend from
    lastAudible = audible;
    if (audible == 0)
        return; // silence plays (new sample rate, failed pass): the routing does not matter
    takeRouting(audible, fromSilence);
}

// Audio thread: the set that plays from now on took over without a crossfade (reset(), new
// inputs in prepare()): its routing applies at once.
void EngineAudioBridge::followAtOnce() noexcept
{
    const std::uint64_t audible = engine_->audibleIrSerial();
    if (audible == lastAudible)
        return;
    lastAudible = audible;
    if (audible != 0)
        takeRouting(audible, true);
}

// The routing of the IR `audible`. Its pair can be gone (review R4a-M2): passes follow each other
// at debounce plus trace time, and while a set warms up (up to Convolver::kMaxWarmUpSamples) the
// IR callback may store kPlaces newer pairs. Then the newest pair applies: its IR is the one that
// waits and plays next, so the routing is right at the latest when it becomes audible and never
// stays on a layout older than every stored one.
void EngineAudioBridge::takeRouting(std::uint64_t audible, bool atOnce) noexcept
{
    RoutingLayout layout;
    std::uint64_t serial = audible;
    if (!layouts.find(audible, layout) && !layouts.newest(serial, layout))
        return; // nothing stored yet: keep
    adopt(layout, atOnce);
    routedSerial.store(serial, std::memory_order_relaxed);
}

bool EngineAudioBridge::blending() const noexcept
{
    for (const auto& ramp : split)
        if (ramp.active())
            return true;
    for (const auto& ramp : gain)
        if (ramp.active())
            return true;
    const std::uint64_t latest = layouts.latest();
    return latest != 0 && latest != lastAudible; // a newer IR may start its crossfade any moment
}

void EngineAudioBridge::routeInputs(const float* const* const* busIn, int pos, int n) noexcept
{
    const float* host[routing::kMaxHostChannels] {};
    for (int g = 0; g < routing::kMaxBuses; ++g)
    {
        float* slots[routing::kMaxEmitters] { sourceRows[kSlotsPerGroup * g], sourceRows[kSlotsPerGroup * g + 1] };
        const int channels = busIn[g] != nullptr ? buses.of(g) : 0;
        for (int ch = 0; ch < channels; ++ch)
            host[ch] = busIn[g][ch] + pos;
        Ramp& mode = split[static_cast<std::size_t>(g)];
        PowerPreservingDownmix& downmix = sourceDownmix[static_cast<std::size_t>(g)];
        if (!mode.active())
        {
            routing::toSources(host, channels, slots, mode.value >= 0.5f ? routing::GroupRouting::Split
                                                                          : routing::GroupRouting::Mono,
                               n, downmix);
        }
        else
        {
            // Blend of the first slot: the power-preserving sum -> L (or back), level-compensated
            // with the law of the kernel crossfade (sums since adopt() started the blend). Mono
            // buses and the second slot are the same in both modes.
            routing::toSources(host, channels, slots, routing::GroupRouting::Mono, n, downmix);
            if (channels >= 2)
            {
                CrossfadeLaw& law = splitLaw[static_cast<std::size_t>(g)];
                for (int i = 0; i < n; ++i)
                    slots[0][i] = law.next(mode.next(), slots[0][i], host[0][i]);
            }
            else
                mode.advance(n);
        }

        Ramp& level = gain[static_cast<std::size_t>(g)];
        const float wanted = g == 0 ? 1.0f : requestedGain[static_cast<std::size_t>(g)].load(std::memory_order_relaxed);
        if (wanted != level.target)
            level.moveTo(wanted, gainRampLength);
        if (level.active())
            for (int i = 0; i < n; ++i)
            {
                const float v = level.next();
                slots[0][i] *= v;
                slots[1][i] *= v;
            }
        else if (level.value != 1.0f)
            for (float* slot : slots)
                for (int i = 0; i < n; ++i)
                    slot[i] *= level.value;
    }
}

// After the engine call: the samples of the kernel crossfade still to come after this piece (0 if
// none runs at its end). The weight of the piece's last sample tells how far the crossfade is.
void EngineAudioBridge::noteCrossfade(int n) noexcept
{
    const float w = weightRow[n - 1];
    if (w < 0.0f)
    {
        crossfadeLeft = 0;
        return;
    }
    const int done = static_cast<int>(std::lround(static_cast<double>(w) * fadeLength)) + 1;
    crossfadeLeft = std::max(1, fadeLength - done);
}

// The kernel switch ends (crossfade over, or ended at once by reset()/prepare()): the incoming IR
// plays, with its routing.
void EngineAudioBridge::endCrossfade() noexcept
{
    if (crossfading && incomingTwo)
        receiverDownmix = incomingDownmix; // continues where the incoming IR's downmix stands
    crossfading = false;
    playingTwo = incomingTwo;
}

// Receivers -> host channels. Outside a kernel crossfade the routing of the IR that plays. During
// one (weightRow >= 0) the old IR (receiverRows) and the new IR (incomingRows) are mapped each with
// its own routing and crossfaded per host channel with the kernel crossfade's law and weight, so a
// changed receiver routing switches inside the crossfade instead of after it (P5-06d).
void EngineAudioBridge::routeOutputs(float* const* out, int pos, int n) noexcept
{
    if (routingPending > 0)
    {
        // adopt() took a routing after an engine call. A crossfade that starts in this piece takes
        // it at its start (below), one that already runs at once (its routing came late). The
        // engine may also have started the crossfade at the very end of its last call, before any
        // of its samples: so only when the next piece starts none either does the IR count as
        // playing without one (reset, first IR) and take the routing.
        bool starts = false;
        bool before = crossfading;
        for (int i = 0; i < n && !starts; ++i)
        {
            const bool now = weightRow[i] >= 0.0f;
            starts = now && !before;
            before = now;
        }
        if (starts)
            routingPending = 0;
        else if (crossfading)
        {
            incomingTwo = audibleTwo;
            routingPending = 0;
        }
        else if (--routingPending == 0)
        {
            playingTwo = audibleTwo;
            incomingTwo = audibleTwo;
        }
    }

    for (int i = 0; i < n;)
    {
        const bool fading = weightRow[i] >= 0.0f;
        int end = i + 1;
        while (end < n && (weightRow[end] >= 0.0f) == fading)
            ++end;
        const int length = end - i;
        float* host[routing::kMaxHostChannels] {};
        for (int ch = 0; ch < outputs; ++ch)
            host[ch] = out[ch] + pos + i;
        const float* playing[kNumReceivers] { receiverRows[0] + i, receiverRows[1] + i };
        if (!fading)
        {
            if (crossfading)
                endCrossfade();
            routing::toHost(playing, playingTwo ? 2 : 1, host, outputs, length, receiverDownmix);
        }
        else
        {
            if (!crossfading)
            {
                crossfading = true;
                incomingTwo = audibleTwo;
                incomingDownmix = receiverDownmix; // the same smoothed powers as a start
                for (auto& law : outputLaw)
                    law.reset();
            }
            const float* next[kNumReceivers] { incomingRows[0] + i, incomingRows[1] + i };
            routing::toHost(playing, playingTwo ? 2 : 1, host, outputs, length, receiverDownmix);
            routing::toHost(next, incomingTwo ? 2 : 1, incomingHostRows, outputs, length, incomingDownmix);
            const float* weight = weightRow + i;
            for (int ch = 0; ch < outputs; ++ch)
            {
                CrossfadeLaw law = outputLaw[static_cast<std::size_t>(ch)];
                float* o = host[ch];
                const float* fresh = incomingHostRows[ch];
                for (int k = 0; k < length; ++k)
                    o[k] = law.next(weight[k], o[k], fresh[k]);
                outputLaw[static_cast<std::size_t>(ch)] = law;
            }
        }
        i = end;
    }
}

void EngineAudioBridge::process(const float* const* in, float* const* out, int numSamples) noexcept
{
    const float* const* busIn[routing::kMaxBuses] { in, nullptr, nullptr, nullptr };
    process(busIn, out, numSamples);
}

void EngineAudioBridge::process(const float* const* const* busIn, float* const* out, int numSamples) noexcept
{
    if (numSamples <= 0)
        return;
    if (!prepared)
    {
        for (int ch = 0; ch < outputs; ++ch)
            clear(out[ch], numSamples);
        return;
    }
    const ConvolverSwitchOutput switchOutput { incomingRows, weightRow };
    for (int pos = 0; pos < numSamples;)
    {
        const int limit = blending() ? kRoutingTickSamples : blockSize;
        const int n = std::min(limit, numSamples - pos);
        // The piece of the input is read completely before the same piece of the output is
        // written, so out may alias input channels.
        routeInputs(busIn, pos, n);
        engine_->process(sourceRows, receiverRows, n, switchOutput);
        noteCrossfade(n);
        followIrSerial(); // a crossfade that started in this piece brings its IR's routing
        routeOutputs(out, pos, n);
        pos += n;
    }
}

void EngineAudioBridge::reset() noexcept
{
    engine_->reset();
    for (auto& downmix : sourceDownmix)
        downmix.reset();
    receiverDownmix.reset();
    // The convolver finished a running crossfade at once: so do the blends.
    for (auto& ramp : split)
        ramp.jump(ramp.target);
    for (auto& ramp : gain)
        ramp.jump(ramp.target);
    endCrossfade();
    crossfadeLeft = 0;
    routingPending = 0;
    // The set that plays from now on (it may have taken over without a crossfade).
    followAtOnce();
}
} // namespace nowave::juce_adapter
