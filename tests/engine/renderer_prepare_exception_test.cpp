#include "test_framework.hpp"

#include "allocation_hook.hpp"

#include "daw/core/document.hpp"
#include "daw/engine/render_snapshot.hpp"
#include "daw/engine/renderer.hpp"
#include "daw/engine/synth_preset.hpp"

#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <new>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace daw::core;
using namespace daw::engine;
using namespace daw::test;

constexpr int kSampleRate = 48000;

// A single allocation the compiler cannot elide: a paired new/delete of a constant-size
// object is optimized away under -O2, which would hide the injected failure in Release
// builds. The volatile size keeps the allocation unpredictable at compile time.
void* allocateOne() {
    volatile std::size_t size = 1;
    return ::operator new(static_cast<std::size_t>(size));
}

// Clears any active allocation-failure injection when leaving scope, so a failing CHECK
// (which throws) cannot leak an enabled hook into later test cases.
struct AllocationFailureGuard {
    AllocationFailureGuard() noexcept { clearAllocationFailure(); }
    ~AllocationFailureGuard() { clearAllocationFailure(); }
    AllocationFailureGuard(const AllocationFailureGuard&) = delete;
    AllocationFailureGuard& operator=(const AllocationFailureGuard&) = delete;
};

template <typename Fn>
std::string invalidMessage(Fn&& fn) {
    try {
        fn();
    } catch (const std::invalid_argument& error) {
        return error.what();
    }
    throw Failure("expected std::invalid_argument");
}

// True only for a plain std::logic_error: std::invalid_argument derives from it, so it
// is caught and rejected first (frameForTick must report "called before prepare").
template <typename Fn>
bool throwsPureLogicError(Fn&& fn) {
    try {
        fn();
    } catch (const std::invalid_argument&) {
        return false;
    } catch (const std::logic_error&) {
        return true;
    } catch (...) {
        return false;
    }
    return false;
}

std::vector<float> sliceOf(const std::vector<float>& interleaved, std::size_t startFrame,
                           std::size_t frames) {
    return std::vector<float>(
        interleaved.begin() + static_cast<std::ptrdiff_t>(startFrame * 2),
        interleaved.begin() + static_cast<std::ptrdiff_t>((startFrame + frames) * 2));
}

std::vector<float> drainRenderer(Renderer& renderer, std::size_t blockSize) {
    std::vector<float> joined;
    std::vector<float> block(blockSize * 2);
    while (true) {
        const std::size_t produced = renderer.renderBlock(std::span<float>(block), blockSize);
        if (produced == 0) break;
        joined.insert(joined.end(), block.begin(),
                      block.begin() + static_cast<std::ptrdiff_t>(produced * 2));
    }
    return joined;
}

RenderAudioSource makeSource(std::string id, std::size_t frames, int sampleRate = kSampleRate) {
    std::vector<float> samples;
    samples.reserve(frames * 2);
    for (std::size_t i = 0; i < frames; ++i) {
        samples.push_back(static_cast<float>(0.1 * static_cast<double>((i % 7) + 1)));
        samples.push_back(-static_cast<float>(0.1 * static_cast<double>((i % 5) + 1)));
    }
    RenderAudioSource source;
    source.id = std::move(id);
    source.sampleRate = sampleRate;
    source.frameCount = frames;
    source.interleaved = std::make_shared<const std::vector<float>>(std::move(samples));
    return source;
}

RenderAudioClip makeClip(std::size_t trackIndex, Tick startTick, Tick lengthTicks,
                         std::size_t sourceIndex = 0) {
    RenderAudioClip clip;
    clip.trackIndex = trackIndex;
    clip.startTick = startTick;
    clip.lengthTicks = lengthTicks;
    clip.sourceIndex = sourceIndex;
    return clip;
}

RenderEvent noteEvent(Tick tick, RenderEventKind kind, std::size_t trackIndex, int pitch,
                      int velocity, std::uint32_t noteInstance, int channel = 0) {
    RenderEvent event;
    event.tick = tick;
    event.kind = kind;
    event.trackIndex = trackIndex;
    event.pitch = pitch;
    event.velocity = velocity;
    event.noteInstance = noteInstance;
    event.channel = channel;
    return event;
}

RenderEvent controlEvent(Tick tick, std::size_t trackIndex, int channel, int controller,
                         int value) {
    RenderEvent event;
    event.tick = tick;
    event.kind = RenderEventKind::ControlChange;
    event.trackIndex = trackIndex;
    event.channel = channel;
    event.controller = controller;
    event.value = value;
    return event;
}

RenderEvent bendEvent(Tick tick, std::size_t trackIndex, int channel, int value) {
    RenderEvent event;
    event.tick = tick;
    event.kind = RenderEventKind::PitchBend;
    event.trackIndex = trackIndex;
    event.channel = channel;
    event.value = value;
    return event;
}

Effect makeEffect(std::string id, EffectKind kind, bool enabled = true) {
    Effect effect;
    effect.id = std::move(id);
    effect.kind = kind;
    effect.enabled = enabled;
    for (const EffectParameterSpec& spec : effectParameterSpecs(kind)) {
        effect.parameters.push_back(EffectParameter{std::string(spec.name), spec.defaultValue});
    }
    return effect;
}

void setParam(Effect& effect, const std::string& name, double value) {
    for (EffectParameter& parameter : effect.parameters) {
        if (parameter.name == name) {
            parameter.value = value;
            return;
        }
    }
    throw Failure("unknown test parameter " + name);
}

Effect makeDelay(double delayMs, double feedback, double mix, bool enabled = true) {
    Effect effect = makeEffect("f1", EffectKind::Delay, enabled);
    setParam(effect, "delayMs", delayMs);
    setParam(effect, "feedback", feedback);
    setParam(effect, "mix", mix);
    return effect;
}

Effect makeCompressor(double thresholdDb, double ratio, double makeupDb, double attackMs,
                      double releaseMs, bool enabled = true) {
    Effect effect = makeEffect("f2", EffectKind::Compressor, enabled);
    setParam(effect, "thresholdDb", thresholdDb);
    setParam(effect, "ratio", ratio);
    setParam(effect, "makeupGainDb", makeupDb);
    setParam(effect, "attackMs", attackMs);
    setParam(effect, "releaseMs", releaseMs);
    return effect;
}

Effect makeEq(double lowGainDb, bool enabled = true) {
    Effect effect = makeEffect("f4", EffectKind::Eq, enabled);
    setParam(effect, "lowGainDb", lowGainDb);
    return effect;
}

Effect makeReverb(double roomSize, double damping, double mix, double width, bool enabled = true) {
    Effect effect = makeEffect("f3", EffectKind::Reverb, enabled);
    setParam(effect, "roomSize", roomSize);
    setParam(effect, "damping", damping);
    setParam(effect, "mix", mix);
    setParam(effect, "width", width);
    return effect;
}

// Minimal valid snapshot used as a base for single-field mutations in the validation test.
RenderSnapshot validBaseSnapshot() {
    RenderSnapshot snapshot;
    snapshot.tempoMap = {{0, 500000}};
    snapshot.tracks = {RenderTrack{}};
    snapshot.events = {noteEvent(0, RenderEventKind::NoteOn, 0, 60, 100, 1),
                       noteEvent(4, RenderEventKind::NoteOff, 0, 60, 100, 1)};
    return snapshot;
}

RenderSnapshot audioBaseSnapshot(RenderAudioSource source, RenderAudioClip clip,
                                 std::size_t trackCount = 1) {
    RenderSnapshot snapshot;
    snapshot.tempoMap = {{0, 500000}};
    snapshot.tracks.assign(trackCount, RenderTrack{});
    snapshot.audioSources = {std::move(source)};
    snapshot.audioClips = {clip};
    return snapshot;
}

// "Old" snapshot used to establish the previously prepared state in the allocation-failure
// test. Its tempo, track count, events and effects differ from the target snapshot so a
// partial commit of totalFrames_/tempoMap_/scheduled_/... is observable.
RenderSnapshot makeOldSnapshot() {
    RenderSnapshot snapshot;
    snapshot.tempoMap = {{0, 400000}};
    snapshot.endTick = 16;
    RenderTrack synth;
    synth.gain = 0.9;
    synth.pan = 0.1;
    synth.preset = SynthPreset{Waveform::Sine, 0.002, 0.02, 0.6, 0.05, 2000.0};
    synth.effects = {makeEq(3.0)};
    RenderTrack audio;
    audio.gain = 0.7;
    snapshot.tracks = {synth, audio};
    snapshot.audioSources = {makeSource("old", 64)};
    snapshot.audioClips = {makeClip(1, 0, 16)};
    snapshot.events = {noteEvent(0, RenderEventKind::NoteOn, 0, 60, 100, 1),
                       noteEvent(8, RenderEventKind::NoteOff, 0, 60, 100, 1),
                       controlEvent(0, 0, 0, 7, 100)};
    return snapshot;
}

// Target snapshot for the allocation-failure sweep: several tempo segments, automation,
// pedal sustain with a fallback synthetic lift, pitch bend, a sampler track, an audio clip
// with fades/loop/offset and all four effect kinds (their processors allocate buffers).
RenderSnapshot makeTargetSnapshot() {
    RenderSnapshot snapshot;
    snapshot.tempoMap = {{0, 500000}, {480, 400000}, {720, 600000}};
    snapshot.timeSignatures = {{0, 4, 4}};
    snapshot.endTick = 960;
    snapshot.audioSources = {makeSource("s1", 64)};

    RenderTrack synth;
    synth.gain = 0.8;
    synth.pan = -0.3;
    synth.preset = SynthPreset{Waveform::Sine, 0.004, 0.03, 0.7, 0.06, 2500.0};
    synth.automation = {
        RenderAutomationLane{"gain", {{0, 0.5}, {480, 1.0}, {480, 0.8}, {720, 0.3}}},
        RenderAutomationLane{"pan", {{0, -0.5}, {960, 0.5}}},
    };
    synth.effects = {makeDelay(10.0, 0.4, 0.5), makeCompressor(-18.0, 4.0, 0.0, 5.0, 50.0)};

    RenderTrack sampler;
    sampler.gain = 1.0;
    sampler.pan = 0.2;
    sampler.samplerSourceIndex = 0;
    sampler.effects = {makeEq(4.0), makeReverb(0.6, 0.3, 0.5, 0.8)};

    RenderTrack audio;
    audio.gain = 0.6;

    snapshot.tracks = {synth, sampler, audio};

    RenderAudioClip clip = makeClip(2, 0, 64, 0);
    clip.gain = 0.5;
    clip.fadeInTicks = 4;
    clip.fadeOutTicks = 8;
    clip.loopEnabled = true;
    clip.loopTicks = 16;
    clip.sourceOffsetTicks = 2;
    snapshot.audioClips = {clip};

    snapshot.events = {
        controlEvent(0, 0, 0, 64, 127),   // pedal down on channel 0
        noteEvent(0, RenderEventKind::NoteOn, 0, 60, 110, 1),
        noteEvent(0, RenderEventKind::NoteOn, 1, 60, 127, 2),
        controlEvent(4, 0, 0, 7, 90),
        controlEvent(8, 0, 0, 11, 80),
        bendEvent(12, 0, 0, 9000),
        noteEvent(48, RenderEventKind::NoteOff, 0, 60, 110, 1),  // held by the pedal
        controlEvent(96, 0, 0, 64, 0),                           // pedal lift
        noteEvent(96, RenderEventKind::NoteOff, 1, 60, 127, 2),
        controlEvent(0, 0, 2, 64, 127),  // channel 2 pedal stays down: synthetic lift
        noteEvent(0, RenderEventKind::NoteOn, 0, 67, 100, 3, 2),
        noteEvent(120, RenderEventKind::NoteOff, 0, 67, 100, 3, 2),
    };
    return snapshot;
}

// A renderer that never prepared reports the unprepared state on every observable method.
void checkUnprepared(Renderer& renderer) {
    CHECK(renderer.totalFrames() == 0);
    CHECK(renderer.positionFrames() == 0);
    CHECK(renderer.ignoredNoteOns() == 0);
    CHECK(throwsPureLogicError([&] { (void)renderer.frameForTick(0); }));
    std::vector<float> buffer(4, 1.0f);
    CHECK(renderer.renderBlock(std::span<float>(buffer), 2) == 0);
    CHECK(buffer[0] == 1.0f && buffer[1] == 1.0f && buffer[2] == 1.0f && buffer[3] == 1.0f);
}

// A fresh Renderer bound to an invalid snapshot must throw the existing message and stay
// unprepared (nothing was committed before the validation failure).
void expectInvalidAndUnprepared(const RenderSnapshot& snapshot, const std::string& expected,
                                RenderConfig config = {kSampleRate, 512}) {
    Renderer renderer(snapshot);
    CHECK(invalidMessage([&] { renderer.prepare(config); }) == expected);
    checkUnprepared(renderer);
}

}  // namespace

// --- allocation-failure hook self-check ---------------------------------------------------

TEST_CASE(allocationHookFailAfterZeroOneAndClear) {
    clearAllocationFailure();
    CHECK(!gFailAllocations.load(std::memory_order_relaxed));

    // allowed = 0: the very first allocation throws and the switch is cleared before the
    // throw so unwinding cannot fail again.
    bool threw = false;
    bool switchClearedBeforeThrow = false;
    {
        AllocationFailureGuard guard;
        failAllocationsAfter(0);
        try {
            ::operator delete(allocateOne());
        } catch (const std::bad_alloc&) {
            switchClearedBeforeThrow = !gFailAllocations.load(std::memory_order_relaxed);
            threw = true;
            clearAllocationFailure();
        }
    }
    CHECK(threw);
    CHECK(switchClearedBeforeThrow);
    CHECK(!gFailAllocations.load(std::memory_order_relaxed));
    {
        // Injection is off again: a plain allocation succeeds.
        ::operator delete(allocateOne());
    }

    // allowed = 1: the first allocation succeeds, the second throws.
    int succeeded = 0;
    bool secondThrew = false;
    {
        AllocationFailureGuard guard;
        failAllocationsAfter(1);
        try {
            ::operator delete(allocateOne());
            ++succeeded;
            ::operator delete(allocateOne());
            ++succeeded;
        } catch (const std::bad_alloc&) {
            secondThrew = true;
            clearAllocationFailure();
        }
    }
    CHECK(succeeded == 1);
    CHECK(secondThrew);

    // clearAllocationFailure disables injection without needing an allocation first.
    failAllocationsAfter(0);
    clearAllocationFailure();
    {
        ::operator delete(allocateOne());
    }
    CHECK(!gFailAllocations.load(std::memory_order_relaxed));
}

// --- validation error paths -----------------------------------------------------------------

TEST_CASE(rendererPrepareInvalidConfigKeepsPreparedState) {
    RenderSnapshot snapshot = makeTargetSnapshot();
    const RenderConfig config{kSampleRate, 512};
    Renderer control(snapshot);
    control.prepare(config);
    const std::size_t total = control.totalFrames();
    CHECK(total > 100);
    const std::uint64_t tickFrame = control.frameForTick(480);
    const std::vector<float> reference = drainRenderer(control, config.blockSize);

    Renderer renderer(snapshot);
    renderer.prepare(config);
    std::vector<float> block(512 * 2, 0.0f);
    CHECK(renderer.renderBlock(std::span<float>(block), 100) == 100);
    const std::size_t positionBefore = renderer.positionFrames();
    const std::size_t ignoredBefore = renderer.ignoredNoteOns();
    CHECK(positionBefore == 100);
    CHECK(renderer.totalFrames() == total);
    CHECK(renderer.frameForTick(480) == tickFrame);

    const auto expectUnchanged = [&]() {
        CHECK(renderer.positionFrames() == positionBefore);
        CHECK(renderer.totalFrames() == total);
        CHECK(renderer.ignoredNoteOns() == ignoredBefore);
        CHECK(renderer.frameForTick(480) == tickFrame);
    };
    const auto expectConfigError = [&](RenderConfig bad, const std::string& message) {
        CHECK(invalidMessage([&] { renderer.prepare(bad); }) == message);
        expectUnchanged();
    };
    expectConfigError({0, 512}, "RenderConfig: sampleRate must be positive");
    expectConfigError({-1, 512}, "RenderConfig: sampleRate must be positive");
    expectConfigError({kSampleRate, 0}, "RenderConfig: blockSize must be positive");
    expectConfigError({kSampleRate, -8}, "RenderConfig: blockSize must be positive");

    // Snapshot validation errors on the same already-prepared renderer: the renderer
    // holds the snapshot by reference, so mutating it after prepare exercises the
    // snapshot-error paths without touching the committed tables.
    const int savedChannel = snapshot.events[0].channel;
    snapshot.events[0].channel = 16;
    CHECK(invalidMessage([&] { renderer.prepare(config); }) ==
          "RenderSnapshot: event channel out of range");
    expectUnchanged();
    snapshot.events[0].channel = savedChannel;

    // The old state renders exactly like the control group continuing from frame 100.
    CHECK(drainRenderer(renderer, config.blockSize) == sliceOf(reference, 100, total - 100));

    // locate() after the failed prepares still restores the old prepared state.
    renderer.locate(0);
    CHECK(renderer.positionFrames() == 0);
    CHECK(renderer.totalFrames() == total);
    CHECK(renderer.frameForTick(480) == tickFrame);
    CHECK(drainRenderer(renderer, config.blockSize) == reference);
}

TEST_CASE(rendererPrepareSnapshotErrorsLeaveRendererUnprepared) {
    // Event field validation.
    {
        RenderSnapshot snapshot = validBaseSnapshot();
        snapshot.events[0].trackIndex = 1;  // tracks.size() == 1
        expectInvalidAndUnprepared(snapshot, "RenderSnapshot: event references an unknown track");
    }
    for (int badChannel : {-1, 16}) {
        RenderSnapshot snapshot = validBaseSnapshot();
        snapshot.events[0].channel = badChannel;
        expectInvalidAndUnprepared(snapshot, "RenderSnapshot: event channel out of range");
    }
    {
        RenderSnapshot snapshot = validBaseSnapshot();
        snapshot.events[0] = controlEvent(0, 0, 0, 8, 0);  // unknown controller
        expectInvalidAndUnprepared(snapshot, "RenderSnapshot: control change out of range");
    }
    for (int badValue : {-1, 128}) {
        RenderSnapshot snapshot = validBaseSnapshot();
        snapshot.events[0] = controlEvent(0, 0, 0, 7, badValue);
        expectInvalidAndUnprepared(snapshot, "RenderSnapshot: control change out of range");
    }
    for (int badValue : {-1, 16384}) {
        RenderSnapshot snapshot = validBaseSnapshot();
        snapshot.events[0] = bendEvent(0, 0, 0, badValue);
        expectInvalidAndUnprepared(snapshot, "RenderSnapshot: pitch bend out of range");
    }

    // Audio validation. Valid baseline first.
    {
        RenderSnapshot snapshot = audioBaseSnapshot(makeSource("s3", 4), makeClip(0, 0, 1));
        Renderer renderer(snapshot);
        renderer.prepare({kSampleRate, 512});
        CHECK(renderer.totalFrames() == 25);
    }
    {
        RenderSnapshot snapshot = audioBaseSnapshot(makeSource("s3", 4), makeClip(2, 0, 1), 2);
        expectInvalidAndUnprepared(snapshot, "RenderSnapshot: audio clip track index out of range");
    }
    {
        RenderSnapshot snapshot = audioBaseSnapshot(makeSource("s3", 4), makeClip(0, 0, 1, 1));
        expectInvalidAndUnprepared(snapshot, "RenderSnapshot: audio clip source index out of range");
    }
    {
        RenderSnapshot snapshot = audioBaseSnapshot(makeSource("s3", 4, 44100), makeClip(0, 0, 1));
        expectInvalidAndUnprepared(
            snapshot, "RenderSnapshot: audio source 's3' sample rate must match the render sample rate");
    }
    {
        RenderSnapshot snapshot = audioBaseSnapshot(makeSource("s3", 4), makeClip(0, 0, 1));
        snapshot.audioSources[0].interleaved = nullptr;
        expectInvalidAndUnprepared(snapshot, "RenderSnapshot: audio source 's3' data size mismatch");
    }
    {
        RenderSnapshot snapshot = audioBaseSnapshot(makeSource("s3", 4), makeClip(0, 0, 1));
        snapshot.audioSources[0].interleaved =
            std::make_shared<const std::vector<float>>(7, 0.0f);
        expectInvalidAndUnprepared(snapshot, "RenderSnapshot: audio source 's3' data size mismatch");
    }
    for (int badIndex : {1, -2}) {
        RenderSnapshot snapshot = validBaseSnapshot();
        snapshot.tracks[0].samplerSourceIndex = badIndex;
        snapshot.audioSources = {makeSource("s3", 4)};
        expectInvalidAndUnprepared(snapshot, "RenderSnapshot: sampler source index out of range");
    }
    {
        RenderSnapshot snapshot = validBaseSnapshot();
        snapshot.tracks[0].samplerSourceIndex = 0;
        snapshot.audioSources = {makeSource("s3", 4, 44100)};
        expectInvalidAndUnprepared(
            snapshot, "RenderSnapshot: audio source 's3' sample rate must match the render sample rate");
    }
    {
        RenderSnapshot snapshot = validBaseSnapshot();
        snapshot.tracks[0].samplerSourceIndex = 0;
        snapshot.audioSources = {makeSource("s3", 4)};
        snapshot.audioSources[0].interleaved =
            std::make_shared<const std::vector<float>>(3, 0.0f);
        expectInvalidAndUnprepared(snapshot, "RenderSnapshot: audio source 's3' data size mismatch");
    }
    for (const auto& mutate : {0, 1, 2, 3, 4, 5, 6}) {
        RenderSnapshot snapshot = audioBaseSnapshot(makeSource("s3", 4), makeClip(0, 0, 1));
        RenderAudioClip& clip = snapshot.audioClips[0];
        if (mutate == 0) clip.startTick = -1;
        if (mutate == 1) clip.lengthTicks = -1;
        if (mutate == 2) clip.sourceOffsetTicks = -1;
        if (mutate == 3) clip.fadeInTicks = -1;
        if (mutate == 4) clip.fadeOutTicks = -1;
        if (mutate == 5) clip.loopTicks = -1;
        if (mutate == 6) {
            clip.startTick = std::numeric_limits<Tick>::max();
            clip.lengthTicks = 1;  // startTick + lengthTicks overflows int64
        }
        expectInvalidAndUnprepared(snapshot, "RenderSnapshot: audio clip field out of range");
    }
    for (double badGain : {-0.1, std::numeric_limits<double>::quiet_NaN(),
                           std::numeric_limits<double>::infinity()}) {
        RenderSnapshot snapshot = audioBaseSnapshot(makeSource("s3", 4), makeClip(0, 0, 1));
        snapshot.audioClips[0].gain = badGain;
        expectInvalidAndUnprepared(snapshot, "RenderSnapshot: audio clip gain out of range");
    }

    // Effect validation (validateEffect; EffectProcessor::prepare's only other failure is
    // std::bad_alloc, which the allocation-failure sweep exercises).
    {
        RenderSnapshot snapshot = validBaseSnapshot();
        Effect unknown = makeDelay(10.0, 0.5, 1.0);
        unknown.kind = static_cast<EffectKind>(9);
        snapshot.tracks[0].effects = {unknown};
        expectInvalidAndUnprepared(snapshot, "RenderSnapshot: effect 'f1' has unknown kind");
    }
    {
        RenderSnapshot snapshot = validBaseSnapshot();
        Effect badName = makeDelay(10.0, 0.5, 1.0);
        badName.parameters[1].name = "bogus";
        snapshot.tracks[0].effects = {badName};
        expectInvalidAndUnprepared(snapshot, "RenderSnapshot: effect 'f1' has invalid parameters");
    }
    {
        RenderSnapshot snapshot = validBaseSnapshot();
        snapshot.tracks[0].effects = {makeDelay(10.0, 0.5, 5.0)};
        expectInvalidAndUnprepared(
            snapshot, "RenderSnapshot: effect 'f1' parameter 'mix' is out of range");
    }

    // TempoMap construction errors (checked first, before events/audio/effects).
    {
        RenderSnapshot snapshot = validBaseSnapshot();
        snapshot.tempoMap = {{480, 500000}};
        expectInvalidAndUnprepared(snapshot, "TempoMap: first tempo event must be at tick 0");
    }
    {
        RenderSnapshot snapshot = validBaseSnapshot();
        snapshot.tempoMap = {{0, 500000}, {-5, 500000}};
        expectInvalidAndUnprepared(snapshot, "TempoMap: tempo event tick must not be negative");
    }
    {
        RenderSnapshot snapshot = validBaseSnapshot();
        snapshot.tempoMap = {{0, 500000}, {0, 400000}};
        expectInvalidAndUnprepared(snapshot,
                                   "TempoMap: tempo events must be strictly ascending by tick");
    }
    {
        RenderSnapshot snapshot = validBaseSnapshot();
        snapshot.tempoMap = {{0, 0}};
        expectInvalidAndUnprepared(snapshot, "TempoMap: microsecondsPerQuarter out of range");
    }

    // Validation order is unchanged: tempoMap -> events -> audio -> effects.
    {
        RenderSnapshot snapshot = validBaseSnapshot();
        snapshot.tempoMap = {{480, 500000}};
        snapshot.events[0].trackIndex = 5;
        expectInvalidAndUnprepared(snapshot, "TempoMap: first tempo event must be at tick 0");
    }
    {
        RenderSnapshot snapshot = validBaseSnapshot();
        snapshot.events[0].channel = 16;
        snapshot.audioSources = {makeSource("s3", 4)};
        RenderAudioClip clip = makeClip(0, 0, 1);
        clip.gain = -1.0;
        snapshot.audioClips = {clip};
        expectInvalidAndUnprepared(snapshot, "RenderSnapshot: event channel out of range");
    }
    {
        RenderSnapshot snapshot = validBaseSnapshot();
        snapshot.tracks[0].effects = {makeDelay(10.0, 0.5, 5.0)};
        snapshot.audioSources = {makeSource("s3", 4)};
        RenderAudioClip clip = makeClip(0, 0, 1);
        clip.gain = -1.0;
        snapshot.audioClips = {clip};
        expectInvalidAndUnprepared(snapshot, "RenderSnapshot: audio clip gain out of range");
    }
}

// --- allocation-failure paths ---------------------------------------------------------------

TEST_CASE(rendererPrepareFirstAllocationFailureStaysUnprepared) {
    const RenderSnapshot snapshot = makeTargetSnapshot();
    const RenderConfig config{kSampleRate, 512};
    Renderer fresh(snapshot);

    bool threwBadAlloc = false;
    bool threwOther = false;
    {
        AllocationFailureGuard guard;
        failAllocationsAfter(0);
        try {
            fresh.prepare(config);
        } catch (const std::bad_alloc&) {
            threwBadAlloc = true;
            clearAllocationFailure();
        } catch (...) {
            threwOther = true;
            clearAllocationFailure();
        }
    }
    CHECK(threwBadAlloc);
    CHECK(!threwOther);
    checkUnprepared(fresh);

    // The same renderer still prepares and renders correctly once memory is available.
    Renderer control(snapshot);
    control.prepare(config);
    const std::vector<float> expected = drainRenderer(control, config.blockSize);
    CHECK(!expected.empty());
    fresh.prepare(config);
    CHECK(fresh.totalFrames() == control.totalFrames());
    CHECK(drainRenderer(fresh, config.blockSize) == expected);
}

TEST_CASE(rendererPrepareAllocationFailureKeepsOldStateUntilSuccess) {
    const RenderSnapshot oldSnapshot = makeOldSnapshot();
    const RenderSnapshot targetSnapshot = makeTargetSnapshot();
    const RenderConfig oldConfig{kSampleRate, 128};
    const RenderConfig targetConfig{kSampleRate, 512};
    constexpr std::size_t kWarmupFrames = 100;

    // Control groups are fully prepared and rendered before injection starts.
    Renderer oldControl(oldSnapshot);
    oldControl.prepare(oldConfig);
    const std::size_t oldTotal = oldControl.totalFrames();
    const std::uint64_t oldTickFrame = oldControl.frameForTick(480);
    const std::size_t oldIgnored = oldControl.ignoredNoteOns();
    const std::vector<float> oldFull = drainRenderer(oldControl, oldConfig.blockSize);
    CHECK(oldTotal > kWarmupFrames);
    CHECK(oldFull.size() == oldTotal * 2);
    const std::vector<float> oldContinuation =
        sliceOf(oldFull, kWarmupFrames, oldTotal - kWarmupFrames);

    Renderer targetControl(targetSnapshot);
    targetControl.prepare(targetConfig);
    const std::size_t targetTotal = targetControl.totalFrames();
    const std::uint64_t targetTickFrame = targetControl.frameForTick(480);
    const std::vector<float> targetFull = drainRenderer(targetControl, targetConfig.blockSize);
    CHECK(targetFull.size() == targetTotal * 2);
    CHECK(targetTotal != oldTotal);
    CHECK(targetTickFrame != oldTickFrame);

    // The renderer under test is bound to a mutable snapshot: it is prepared from the old
    // content first, then switched to the target content for each injected prepare.
    RenderSnapshot liveSnapshot = oldSnapshot;
    Renderer renderer(liveSnapshot);
    renderer.prepare(oldConfig);
    std::vector<float> warmup(kWarmupFrames * 2, 0.0f);
    CHECK(renderer.renderBlock(std::span<float>(warmup), kWarmupFrames) == kWarmupFrames);
    CHECK(renderer.positionFrames() == kWarmupFrames);

    std::size_t failures = 0;
    for (std::size_t allowed = 0;; ++allowed) {
        liveSnapshot = targetSnapshot;  // allocation, injection is off here

        bool threwBadAlloc = false;
        bool threwOther = false;
        bool clearedBeforeThrow = false;
        {
            AllocationFailureGuard guard;
            failAllocationsAfter(allowed);
            // Nothing between failAllocationsAfter and the try may allocate.
            try {
                renderer.prepare(targetConfig);
            } catch (const std::bad_alloc&) {
                // Only scalars and clearAllocationFailure() here: no allocation.
                clearedBeforeThrow = !gFailAllocations.load(std::memory_order_relaxed);
                threwBadAlloc = true;
                clearAllocationFailure();
            } catch (...) {
                threwOther = true;
                clearAllocationFailure();
            }
        }

        CHECK(!threwOther);
        if (threwBadAlloc) {
            ++failures;
            CHECK(clearedBeforeThrow);
            // The old prepared state is intact: position, length, tempo map and output.
            CHECK(renderer.positionFrames() == kWarmupFrames);
            CHECK(renderer.totalFrames() == oldTotal);
            CHECK(renderer.ignoredNoteOns() == oldIgnored);
            CHECK(renderer.frameForTick(480) == oldTickFrame);
            CHECK(drainRenderer(renderer, oldConfig.blockSize) == oldContinuation);

            // locate() also sees the old prepared state after the failed prepare.
            renderer.locate(0);
            CHECK(renderer.positionFrames() == 0);
            CHECK(renderer.totalFrames() == oldTotal);
            CHECK(drainRenderer(renderer, oldConfig.blockSize) == oldFull);

            // Re-establish the old state at the same position for the next injection.
            liveSnapshot = oldSnapshot;
            renderer.prepare(oldConfig);
            CHECK(renderer.positionFrames() == 0);
            CHECK(renderer.renderBlock(std::span<float>(warmup), kWarmupFrames) ==
                  kWarmupFrames);
            CHECK(renderer.positionFrames() == kWarmupFrames);
            continue;
        }

        // No exception: either the injected failure was swallowed by a nothrow allocation
        // (std::stable_sort's temporary buffer) or `allowed` covered every allocation.
        // Either way this prepare committed the new target state in full.
        CHECK(renderer.positionFrames() == 0);
        CHECK(renderer.totalFrames() == targetTotal);
        CHECK(renderer.frameForTick(480) == targetTickFrame);
        CHECK(drainRenderer(renderer, targetConfig.blockSize) == targetFull);
        break;
    }
    CHECK(failures > 0);
}
