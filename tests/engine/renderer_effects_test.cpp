#include "test_framework.hpp"

#include "allocation_hook.hpp"

#include "daw/core/document.hpp"
#include "daw/engine/effects.hpp"
#include "daw/engine/playback.hpp"
#include "daw/engine/render_snapshot.hpp"
#include "daw/engine/renderer.hpp"
#include "daw/engine/synth_preset.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <numbers>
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
constexpr int kBlockSize = 512;

// Flat preset: no attack/decay/release tail, so note output is the bare sine.
const SynthPreset kFlatPreset{Waveform::Sine, 0.0, 0.0, 1.0, 0.0, 0.0};

template <typename Fn>
std::string invalidMessage(Fn&& fn) {
    try {
        fn();
    } catch (const std::invalid_argument& error) {
        return error.what();
    }
    throw Failure("expected std::invalid_argument");
}

template <typename Fn>
bool throwsInvalidArgument(Fn&& fn) {
    try {
        fn();
    } catch (const std::invalid_argument&) {
        return true;
    } catch (...) {
        return false;
    }
    return false;
}

void checkClose(double actual, double expected, double tolerance, const char* what = "") {
    if (!(std::fabs(actual - expected) <= tolerance * (1.0 + std::fabs(expected)))) {
        throw Failure(std::string(what) + " expected " + std::to_string(expected) + ", got " +
                      std::to_string(actual) + " (tolerance " + std::to_string(tolerance) + ")");
    }
}

void checkEquals(const std::vector<float>& actual, const std::vector<float>& expected,
                 const std::string& what = "") {
    if (actual.size() != expected.size()) {
        throw Failure(what + " size: expected " + std::to_string(expected.size()) + ", got " +
                      std::to_string(actual.size()));
    }
    for (std::size_t i = 0; i < actual.size(); ++i) {
        if (actual[i] != expected[i]) {
            throw Failure(what + " i=" + std::to_string(i) + " (frame " +
                          std::to_string(i / 2) + "): expected " + std::to_string(expected[i]) +
                          ", got " + std::to_string(actual[i]));
        }
    }
}

bool allZero(const std::vector<float>& interleaved) {
    return std::all_of(interleaved.begin(), interleaved.end(),
                       [](float sample) { return sample == 0.0f; });
}

bool hasNonZero(const std::vector<float>& interleaved) {
    return std::any_of(interleaved.begin(), interleaved.end(),
                       [](float sample) { return sample != 0.0f; });
}

std::vector<float> sliceOf(const std::vector<float>& interleaved, std::size_t startFrame,
                           std::size_t frames) {
    return std::vector<float>(
        interleaved.begin() + static_cast<std::ptrdiff_t>(startFrame * 2),
        interleaved.begin() + static_cast<std::ptrdiff_t>((startFrame + frames) * 2));
}

double leftAt(const std::vector<float>& interleaved, std::size_t frame) {
    return static_cast<double>(interleaved[frame * 2]);
}

double rightAt(const std::vector<float>& interleaved, std::size_t frame) {
    return static_cast<double>(interleaved[frame * 2 + 1]);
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

Effect makeReverb(double roomSize, double damping, double mix, double width, bool enabled = true) {
    Effect effect = makeEffect("f3", EffectKind::Reverb, enabled);
    setParam(effect, "roomSize", roomSize);
    setParam(effect, "damping", damping);
    setParam(effect, "mix", mix);
    setParam(effect, "width", width);
    return effect;
}

Effect makeEq(double lowGainDb, bool enabled = true) {
    Effect effect = makeEffect("f4", EffectKind::Eq, enabled);
    setParam(effect, "lowGainDb", lowGainDb);
    return effect;
}

RenderTrack makeTrack(double gain = 1.0, double pan = 0.0, bool audible = true,
                      SynthPreset preset = kFlatPreset) {
    RenderTrack track;
    track.gain = gain;
    track.pan = pan;
    track.audible = audible;
    track.preset = preset;
    return track;
}

RenderEvent noteEvent(Tick tick, RenderEventKind kind, std::size_t trackIndex, int pitch,
                      int velocity, std::uint32_t noteInstance) {
    RenderEvent event;
    event.tick = tick;
    event.kind = kind;
    event.trackIndex = trackIndex;
    event.pitch = pitch;
    event.velocity = velocity;
    event.noteInstance = noteInstance;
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

RenderAudioSource makeSource(std::string id, std::vector<float> samples) {
    RenderAudioSource source;
    source.id = std::move(id);
    source.sampleRate = kSampleRate;
    source.frameCount = samples.size() / 2;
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

RenderSnapshot makeSnapshot(std::vector<RenderTrack> tracks, std::vector<RenderEvent> events = {},
                            std::vector<TempoEvent> tempoMap = {{0, 500000}}) {
    RenderSnapshot snapshot;
    snapshot.tempoMap = std::move(tempoMap);
    snapshot.tracks = std::move(tracks);
    snapshot.events = std::move(events);
    return snapshot;
}

// Audio-clip snapshot: one stereo source (clip 0 on track 0, startTick 0) so the dry
// track signal is an exact double image of the float source and reference chains can be
// compared byte for byte.
RenderSnapshot clipSnapshot(std::vector<float> samples, Tick lengthTicks, RenderTrack track) {
    RenderSnapshot snapshot = makeSnapshot({std::move(track)});
    snapshot.audioSources = {makeSource("s1", std::move(samples))};
    snapshot.audioClips = {makeClip(0, 0, lengthTicks)};
    return snapshot;
}

std::vector<float> constantStereo(std::size_t frames, float left, float right) {
    std::vector<float> samples;
    samples.reserve(frames * 2);
    for (std::size_t i = 0; i < frames; ++i) {
        samples.push_back(left);
        samples.push_back(right);
    }
    return samples;
}

std::vector<float> testRamp(std::size_t frames) {
    std::vector<float> samples;
    samples.reserve(frames * 2);
    for (std::size_t i = 0; i < frames; ++i) {
        samples.push_back(static_cast<float>(0.7 * std::sin(0.031 * static_cast<double>(i))));
        samples.push_back(static_cast<float>(0.5 * std::cos(0.017 * static_cast<double>(i))));
    }
    return samples;
}

std::vector<float> impulseStereo(std::size_t frames, float amplitude = 1.0f) {
    std::vector<float> samples(frames * 2, 0.0f);
    samples[0] = amplitude;
    samples[1] = amplitude;
    return samples;
}

// Independent chain built from the R-3 EffectProcessor (its DSP is pinned to 15.3 by
// render_snapshot_effects_test) to check how the Renderer wires, orders and resets effects.
struct ChainReference {
    std::vector<EffectProcessor> processors;

    explicit ChainReference(const std::vector<Effect>& effects) {
        processors.reserve(effects.size());
        for (const Effect& effect : effects) {
            EffectProcessor processor;
            processor.prepare(effect, kSampleRate, "RenderSnapshot: ");
            processors.push_back(std::move(processor));
        }
    }

    void process(double& left, double& right) {
        for (EffectProcessor& processor : processors) {
            processor.process(left, right);
        }
    }
};

std::vector<float> referenceThrough(const std::vector<float>& dry,
                                    const std::vector<Effect>& effects) {
    ChainReference chain(effects);
    std::vector<float> out(dry.size(), 0.0f);
    for (std::size_t frame = 0; frame < dry.size() / 2; ++frame) {
        double left = static_cast<double>(dry[frame * 2]);
        double right = static_cast<double>(dry[frame * 2 + 1]);
        chain.process(left, right);
        out[frame * 2] = static_cast<float>(left);
        out[frame * 2 + 1] = static_cast<float>(right);
    }
    return out;
}

std::vector<float> bitExactOffline(const RenderSnapshot& snapshot) {
    return renderOffline(snapshot, {kSampleRate, kBlockSize}).interleaved;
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

std::vector<float> renderOnce(PlaybackSession& session, std::size_t frames) {
    std::vector<float> buffer(frames * 2, 0.0f);
    session.render(buffer.data(), frames);
    return buffer;
}

std::vector<float> streamCallbacks(PlaybackSession& session, std::size_t callbackFrames,
                                   std::size_t callbacks) {
    std::vector<float> joined;
    joined.reserve(callbackFrames * callbacks * 2);
    for (std::size_t i = 0; i < callbacks; ++i) {
        const std::vector<float> one = renderOnce(session, callbackFrames);
        joined.insert(joined.end(), one.begin(), one.end());
    }
    return joined;
}

// Renders `snapshot` with an extra effect chain (or none) on track 0 for error checks.
RenderSnapshot withEffectOnTrack0(RenderTrack track, std::vector<Effect> effects) {
    track.effects = std::move(effects);
    return makeSnapshot({std::move(track)});
}

}  // namespace

// --- Chain order and bypass (docs/data-models.md 15.3/15.5, requirements FR-3) -----------

TEST_CASE(rendererEffectChainOrderMatchesReferenceAndReverses) {
    // 160 ticks = 4000 frames of stereo ramp through an audio clip: the dry track signal is
    // the exact float source, so both chain orders compare byte for byte with the reference.
    const RenderSnapshot drySnapshot = clipSnapshot(testRamp(4000), 160, makeTrack());
    const std::vector<float> dry = bitExactOffline(drySnapshot);

    const Effect delay = makeDelay(10.0, 0.5, 1.0);
    const Effect compressor = makeCompressor(-60.0, 20.0, 0.0, 0.1, 1.0);

    RenderSnapshot forward = drySnapshot;
    forward.tracks[0].effects = {delay, compressor};
    RenderSnapshot reverse = drySnapshot;
    reverse.tracks[0].effects = {compressor, delay};

    const std::vector<float> forwardOut = bitExactOffline(forward);
    const std::vector<float> reverseOut = bitExactOffline(reverse);
    checkEquals(forwardOut, referenceThrough(dry, {delay, compressor}), "delay->compressor");
    checkEquals(reverseOut, referenceThrough(dry, {compressor, delay}), "compressor->delay");

    bool differs = false;
    for (std::size_t i = 0; i < forwardOut.size(); ++i) {
        if (forwardOut[i] != reverseOut[i]) differs = true;
    }
    CHECK(differs);
    CHECK(hasNonZero(forwardOut));
}

TEST_CASE(rendererEffectDisabledIsSkippedAndStateStaysClean) {
    const RenderSnapshot drySnapshot = clipSnapshot(testRamp(4000), 160, makeTrack());
    const std::vector<float> dry = bitExactOffline(drySnapshot);

    const Effect enabledDelay = makeDelay(10.0, 0.5, 1.0, true);
    const Effect disabledDelay = makeDelay(10.0, 0.5, 1.0, false);
    const Effect compressor = makeCompressor(-60.0, 20.0, 0.0, 0.1, 1.0);

    // A disabled effect in the middle of the chain is identical to the chain without it.
    RenderSnapshot withDisabled = drySnapshot;
    withDisabled.tracks[0].effects = {enabledDelay, disabledDelay, compressor};
    RenderSnapshot withoutDisabled = drySnapshot;
    withoutDisabled.tracks[0].effects = {enabledDelay, compressor};
    const std::vector<float> disabledOut = bitExactOffline(withDisabled);
    checkEquals(disabledOut, bitExactOffline(withoutDisabled), "disabled effect skipped");
    checkEquals(disabledOut, referenceThrough(dry, {enabledDelay, compressor}),
                "disabled effect reference");

    // A lone disabled delay passes the dry signal through untouched.
    RenderSnapshot loneDisabled = drySnapshot;
    loneDisabled.tracks[0].effects = {disabledDelay};
    checkEquals(bitExactOffline(loneDisabled), dry, "lone disabled delay");

    // A disabled stateful effect keeps its initial state: a chain of [disabled delay,
    // compressor] behaves like a freshly prepared compressor from frame 0 rather than a
    // delay-line-advanced one.
    RenderSnapshot bypassedThenCompressor = drySnapshot;
    bypassedThenCompressor.tracks[0].effects = {disabledDelay, compressor};
    checkEquals(bitExactOffline(bypassedThenCompressor),
                referenceThrough(dry, {compressor}), "disabled delay leaves no residue");
}

// --- Post-fader position and track isolation -------------------------------------------------

TEST_CASE(rendererEffectsArePostFaderAndTrackGainScalesCompressorInput) {
    // Constant 0.5 input (peak -6.02 dB) with threshold -18 dB ratio 4: gain 1.0 compresses
    // at full level, gain 0.5 feeds 0.25 (-12.04 dB) and must compress less.
    const Effect compressor = makeCompressor(-18.0, 4.0, 0.0, 10.0, 100.0);
    const std::vector<float> source = constantStereo(4800, 0.5f, 0.5f);

    RenderSnapshot unity = clipSnapshot(source, 192, makeTrack(1.0));
    unity.tracks[0].effects = {compressor};
    RenderSnapshot half = clipSnapshot(source, 192, makeTrack(0.5));
    half.tracks[0].effects = {compressor};

    const std::vector<float> unityDry = bitExactOffline(clipSnapshot(source, 192, makeTrack(1.0)));
    const std::vector<float> halfDry = bitExactOffline(clipSnapshot(source, 192, makeTrack(0.5)));
    const std::vector<float> unityOut = bitExactOffline(unity);
    const std::vector<float> halfOut = bitExactOffline(half);

    // The dry signal is exact (0.5 and 0.25), so the post-fader output equals the reference
    // chain driven by the fader output.
    checkEquals(unityOut, referenceThrough(unityDry, {compressor}), "unity post-fader");
    checkEquals(halfOut, referenceThrough(halfDry, {compressor}), "half post-fader");

    CHECK(halfOut[4799 * 2] != unityOut[4799 * 2]);
    // Relative to the dry signal, gain 0.5 feeds a smaller peak into the compressor, so it
    // attenuates less: halfOut/dry > unityOut/dry. Pre-fader (compress at unity then scale
    // by 0.5) would instead give unityOut * 0.5.
    const double unityRatio = leftAt(unityOut, 4799) / leftAt(unityDry, 4799);
    const double halfRatio = leftAt(halfOut, 4799) / leftAt(halfDry, 4799);
    CHECK(halfRatio > unityRatio + 0.1);
    CHECK(std::fabs(unityOut[4799 * 2] * 0.5f - halfOut[4799 * 2]) > 1e-3f);
}

TEST_CASE(rendererEffectsSitAfterAutomationAndChannelGain) {
    // Track gain automation 0.5 -> 1.0 over the clip: dry output carries the automation and
    // the compressor must act on that post-automation signal.
    const Effect compressor = makeCompressor(-18.0, 4.0, 0.0, 10.0, 100.0);
    const std::vector<float> source = constantStereo(12000, 0.5f, 0.5f);
    RenderTrack track = makeTrack(1.0);
    track.automation = {RenderAutomationLane{
        "gain", {AutomationPoint{0, 0.5}, AutomationPoint{480, 1.0}}}};
    RenderSnapshot drySnapshot = clipSnapshot(source, 480, track);
    RenderSnapshot wetSnapshot = drySnapshot;
    wetSnapshot.tracks[0].effects = {compressor};

    const std::vector<float> dry = bitExactOffline(drySnapshot);
    const std::vector<float> wet = bitExactOffline(wetSnapshot);
    const std::vector<float> expected = referenceThrough(dry, {compressor});
    CHECK(wet.size() == expected.size());
    for (std::size_t i = 0; i < wet.size(); ++i) {
        checkClose(wet[i], expected[i], 1e-5, "automation post-fader");
    }
    // Early frames (low gain) compress less than late frames (full gain) relative to dry.
    checkClose(leftAt(wet, 10) / leftAt(dry, 10), 1.0, 1e-2, "early low gain");
    CHECK(leftAt(wet, 11999) / leftAt(dry, 11999) < 0.7);

    // Channel gain (CC7) applies before the effect: a flat note with CC7 = 64 carries half
    // the amplitude into the compressor.
    auto noteSnapshot = [](int cc7) {
        RenderTrack noteTrack = makeTrack();
        noteTrack.effects = {makeCompressor(-30.0, 10.0, 0.0, 1.0, 50.0)};
        RenderSnapshot snapshot =
            makeSnapshot({noteTrack},
                         {noteEvent(0, RenderEventKind::NoteOn, 0, 69, 127, 1),
                          noteEvent(480, RenderEventKind::NoteOff, 0, 69, 127, 1)});
        if (cc7 >= 0) {
            snapshot.events.push_back(controlEvent(0, 0, 0, 7, cc7));
        }
        return snapshot;
    };
    RenderSnapshot fullChannel = noteSnapshot(-1);
    RenderSnapshot halfChannel = noteSnapshot(64);
    RenderSnapshot fullDry = fullChannel;
    fullDry.tracks[0].effects.clear();
    RenderSnapshot halfDry = halfChannel;
    halfDry.tracks[0].effects.clear();
    const std::vector<float> fullOut = bitExactOffline(fullChannel);
    const std::vector<float> halfOut = bitExactOffline(halfChannel);
    const std::vector<float> fullExpected =
        referenceThrough(bitExactOffline(fullDry), fullChannel.tracks[0].effects);
    const std::vector<float> halfExpected =
        referenceThrough(bitExactOffline(halfDry), halfChannel.tracks[0].effects);
    for (std::size_t i = 0; i < fullOut.size(); ++i) {
        checkClose(fullOut[i], fullExpected[i], 1e-5, "channel gain full");
        checkClose(halfOut[i], halfExpected[i], 1e-5, "channel gain half");
    }
    bool differs = false;
    for (std::size_t i = 0; i < fullOut.size(); ++i) {
        if (std::fabs(fullOut[i] - halfOut[i]) > 1e-4) differs = true;
    }
    CHECK(differs);
}

TEST_CASE(rendererMutedTrackEffectsOutputZeroAndDoNotTouchOtherTracks) {
    const Effect delay = makeDelay(10.0, 0.5, 1.0);
    const Effect reverb = makeReverb(0.5, 0.0, 1.0, 1.0);
    const Effect compressor = makeCompressor(-18.0, 4.0, 0.0, 10.0, 100.0);
    const std::vector<float> impulse = impulseStereo(4000);

    // Muted track with delay/reverb/compressor driven by an impulse: input is 0, so the
    // linear delay/reverb and the zero-input compressor all output 0.
    RenderSnapshot muted = clipSnapshot(impulse, 160, makeTrack(1.0, 0.0, false));
    muted.tracks[0].effects = {delay, reverb, compressor};
    const std::vector<float> mutedOut = bitExactOffline(muted);
    CHECK(mutedOut.size() == 4000 * 2);
    CHECK(allZero(mutedOut));

    // A muted track whose effects consume a silent input does not leak into another track,
    // and its output equals the same snapshot without effects.
    RenderTrack other = makeTrack();
    RenderSnapshot mixed = makeSnapshot({makeTrack(1.0, 0.0, false), other});
    mixed.audioSources = {makeSource("s1", impulse)};
    mixed.audioClips = {makeClip(0, 0, 160), makeClip(1, 0, 160, 0)};
    mixed.tracks[0].effects = {delay, reverb};
    RenderSnapshot mixedNoEffects = mixed;
    mixedNoEffects.tracks[0].effects.clear();
    checkEquals(bitExactOffline(mixed), bitExactOffline(mixedNoEffects), "muted track isolation");

    // Effect on track 0 leaves track 1 unaffected: output equals track0-with-effects plus
    // track1-dry.
    const std::vector<float> dryCopy(impulse.begin(), impulse.end());
    RenderSnapshot track0 = clipSnapshot(dryCopy, 160, makeTrack());
    track0.tracks[0].effects = {makeEq(6.0), delay};
    const std::vector<float> track0Out = bitExactOffline(track0);

    RenderSnapshot track1 = clipSnapshot(testRamp(4000), 160, makeTrack());
    const std::vector<float> track1Out = bitExactOffline(track1);

    RenderSnapshot both = makeSnapshot({makeTrack(), makeTrack()});
    both.audioSources = {makeSource("s1", dryCopy), makeSource("s2", testRamp(4000))};
    both.audioClips = {makeClip(0, 0, 160, 0), makeClip(1, 0, 160, 1)};
    both.tracks[0].effects = {makeEq(6.0), delay};
    const std::vector<float> bothOut = bitExactOffline(both);
    CHECK(bothOut.size() == track0Out.size());
    for (std::size_t i = 0; i < bothOut.size(); ++i) {
        const double expected = static_cast<double>(track0Out[i]) +
                                static_cast<double>(track1Out[i]);
        checkClose(bothOut[i], expected, 1e-6, "other track unaffected");
        // Master has no effect chain: the master sum is the plain sum of track outputs.
    }
}

// --- Each effect applied through the Renderer -------------------------------------------------

TEST_CASE(rendererAppliesEqAndCompressorToTrackSignal) {
    // EQ low shelf +6 dB: output differs from dry and matches the reference chain.
    {
        const std::vector<float> source = testRamp(4000);
        RenderSnapshot drySnapshot = clipSnapshot(source, 160, makeTrack());
        RenderSnapshot eqSnapshot = drySnapshot;
        eqSnapshot.tracks[0].effects = {makeEq(6.0)};
        const std::vector<float> dry = bitExactOffline(drySnapshot);
        const std::vector<float> eqOut = bitExactOffline(eqSnapshot);
        checkEquals(eqOut, referenceThrough(dry, eqSnapshot.tracks[0].effects), "eq reference");
        bool differs = false;
        for (std::size_t i = 0; i < dry.size(); ++i) {
            if (eqOut[i] != dry[i]) differs = true;
        }
        CHECK(differs);

        // Zero-gain EQ is the exact identity chain.
        RenderSnapshot flatEq = drySnapshot;
        flatEq.tracks[0].effects = {makeEq(0.0)};
        checkEquals(bitExactOffline(flatEq), dry, "eq zero gain identity");
    }

    // Compressor steady state: 0.5 input (peakDb -6.02 dB), threshold -18, ratio 4 gives
    // -8.98455 dB gain and 0.17772 output (docs/data-models.md 15.7).
    {
        const std::vector<float> source = constantStereo(4800, 0.5f, 0.5f);
        RenderSnapshot drySnapshot = clipSnapshot(source, 192, makeTrack());
        RenderSnapshot compSnapshot = drySnapshot;
        compSnapshot.tracks[0].effects = {makeCompressor(-18.0, 4.0, 0.0, 10.0, 100.0)};
        const std::vector<float> dry = bitExactOffline(drySnapshot);
        const std::vector<float> compOut = bitExactOffline(compSnapshot);
        checkEquals(compOut, referenceThrough(dry, compSnapshot.tracks[0].effects),
                    "compressor reference");
        checkClose(leftAt(compOut, 4799), 0.17772, 2e-4, "compressor steady state L");
        checkClose(rightAt(compOut, 4799), 0.17772, 2e-4, "compressor steady state R");
        checkClose(leftAt(compOut, 4799), rightAt(compOut, 4799), 1e-12, "compressor stereo");
        CHECK(leftAt(compOut, 0) < 0.5);
        CHECK(leftAt(compOut, 0) > leftAt(compOut, 4799));
    }
}

TEST_CASE(rendererAppliesDelayAndReverbToTrackSignal) {
    // Delay impulse (delayMs 10 -> 480 frames, feedback 0.5, mix 1): echoes at 480 (1.0)
    // and 960 (0.5), with the dry frame 0 removed.
    {
        RenderSnapshot snapshot = clipSnapshot(impulseStereo(1000), 40, makeTrack());
        snapshot.tracks[0].effects = {makeDelay(10.0, 0.5, 1.0)};
        const std::vector<float> out = bitExactOffline(snapshot);
        CHECK(out.size() == 1000 * 2);
        CHECK(leftAt(out, 0) == 0.0);
        CHECK(leftAt(out, 480) == 1.0);
        CHECK(leftAt(out, 960) == 0.5);
        CHECK(rightAt(out, 480) == 1.0);
        for (std::size_t frame = 0; frame < 1000; ++frame) {
            if (frame == 480 || frame == 960) continue;
            CHECK(leftAt(out, frame) == 0.0);
        }
    }

    // Reverb impulse (roomSize 0.5, damping 0, mix 1, width 1): left first nonzero at the
    // shortest comb length 1214, right at 1239, and the whole run matches the reference.
    {
        const std::vector<float> source = impulseStereo(2500);
        RenderSnapshot drySnapshot = clipSnapshot(source, 100, makeTrack());
        RenderSnapshot reverbSnapshot = drySnapshot;
        reverbSnapshot.tracks[0].effects = {makeReverb(0.5, 0.0, 1.0, 1.0)};
        const std::vector<float> dry = bitExactOffline(drySnapshot);
        const std::vector<float> out = bitExactOffline(reverbSnapshot);
        checkEquals(out, referenceThrough(dry, reverbSnapshot.tracks[0].effects),
                    "reverb reference");
        int firstLeft = -1;
        int firstRight = -1;
        for (std::size_t frame = 0; frame < 2500; ++frame) {
            if (firstLeft < 0 && leftAt(out, frame) != 0.0) firstLeft = static_cast<int>(frame);
            if (firstRight < 0 && rightAt(out, frame) != 0.0) firstRight = static_cast<int>(frame);
            if (frame < 1214) CHECK(leftAt(out, frame) == 0.0);
            if (frame < 1239) CHECK(rightAt(out, frame) == 0.0);
        }
        CHECK(firstLeft == 1214);
        CHECK(firstRight == 1239);
    }
}

// --- locate resets effect state ---------------------------------------------------------------

TEST_CASE(rendererLocateZeroReplaysEffectsBitExact) {
    std::vector<float> source = testRamp(4000);
    RenderTrack track = makeTrack();
    track.effects = {makeEq(6.0), makeCompressor(-24.0, 6.0, 2.0, 5.0, 50.0),
                     makeDelay(10.0, 0.4, 0.6), makeReverb(0.6, 0.3, 0.5, 0.8)};
    const RenderSnapshot snapshot = clipSnapshot(source, 160, track);
    const std::vector<float> offline = bitExactOffline(snapshot);

    Renderer renderer(snapshot);
    renderer.prepare({kSampleRate, kBlockSize});
    (void)drainRenderer(renderer, kBlockSize);  // full pass leaves all effect state dirty
    renderer.locate(0);
    CHECK(renderer.positionFrames() == 0);
    checkEquals(drainRenderer(renderer, 512), offline, "locate(0) after full pass");
}

TEST_CASE(rendererLocateResetsStatefulEffectsAndMatchesFreshStart) {
    // A flat note starting at tick 200 (frame 5000) and ending at tick 640 (frame 16000):
    // nothing feeds the effects before frame 4000, so their from-start state at 4000 is
    // still the prepared initial state. locate(4000) then matches the offline slice.
    RenderTrack track = makeTrack();
    track.automation = {RenderAutomationLane{
        "gain", {AutomationPoint{0, 1.0}, AutomationPoint{640, 1.0}}}};
    track.effects = {makeDelay(10.0, 0.5, 0.5), makeReverb(0.5, 0.0, 0.5, 1.0),
                     makeEq(6.0), makeCompressor(-24.0, 4.0, 0.0, 5.0, 50.0)};
    const RenderSnapshot snapshot =
        makeSnapshot({track},
                     {noteEvent(200, RenderEventKind::NoteOn, 0, 69, 127, 1),
                      noteEvent(640, RenderEventKind::NoteOff, 0, 69, 127, 1)});
    const std::vector<float> offline = bitExactOffline(snapshot);
    CHECK(offline.size() == 16000 * 2);

    Renderer renderer(snapshot);
    renderer.prepare({kSampleRate, kBlockSize});
    (void)drainRenderer(renderer, kBlockSize);  // dirty every effect state
    renderer.locate(4000);
    CHECK(renderer.positionFrames() == 4000);
    checkEquals(drainRenderer(renderer, 512), sliceOf(offline, 4000, 16000 - 4000),
                "locate(4000) equals from-start stale state");

    // At frame 12000 the from-start render is mid-note with delay/reverb tails. locate()
    // clears voices and resets effects, so the remaining frames are silent (no chase, no
    // echo carried over from before the locate point).
    CHECK(hasNonZero(sliceOf(offline, 12000, 4000)));
    renderer.locate(12000);
    CHECK(renderer.positionFrames() == 12000);
    const std::vector<float> afterMid = drainRenderer(renderer, 512);
    CHECK(afterMid.size() == 4000 * 2);
    CHECK(allZero(afterMid));

    // Also compare locate(f) against a freshly prepared renderer located at f.
    Renderer fresh(snapshot);
    fresh.prepare({kSampleRate, kBlockSize});
    fresh.locate(12000);
    checkEquals(afterMid, drainRenderer(fresh, 512), "locate matches fresh located renderer");
}

// --- block size, determinism, no-effect parity, totalFrames -----------------------------------

TEST_CASE(rendererEffectsBlockSizeIndependentAndDeterministic) {
    RenderTrack track0 = makeTrack(0.8, -0.2);
    track0.effects = {makeEq(4.0), makeDelay(10.0, 0.3, 0.5),
                      makeCompressor(-18.0, 4.0, 0.0, 5.0, 80.0)};
    RenderTrack track1 = makeTrack(0.5, 0.3);
    track1.effects = {makeReverb(0.5, 0.2, 0.33, 1.0), makeEq(-3.0)};
    RenderSnapshot snapshot = makeSnapshot(
        {track0, track1},
        {noteEvent(0, RenderEventKind::NoteOn, 1, 69, 127, 1),
         noteEvent(160, RenderEventKind::NoteOff, 1, 69, 127, 1)});
    snapshot.audioSources = {makeSource("s1", testRamp(4000))};
    snapshot.audioClips = {makeClip(0, 0, 160)};

    const OfflineRenderResult offline = renderOffline(snapshot, {kSampleRate, kBlockSize});
    CHECK(offline.frameCount == 4000);
    for (const std::size_t block : {std::size_t{32}, std::size_t{64}, std::size_t{512}}) {
        Renderer renderer(snapshot);
        renderer.prepare({kSampleRate, static_cast<int>(block)});
        checkEquals(drainRenderer(renderer, block), offline.interleaved, "effect block size");
    }
    const OfflineRenderResult again = renderOffline(snapshot, {kSampleRate, kBlockSize});
    checkEquals(again.interleaved, offline.interleaved, "effect render twice");
}

TEST_CASE(rendererNoEffectProjectMatchesV08AndEffectsDoNotExtendTotalFrames) {
    // The note fixture matches the v0.8.0 sine closed form (1e-6 tolerance for the
    // per-sample phase accumulation), the audio clip fixture is bit exact; the same
    // snapshot with effects defined does not change totalFrames.
    const RenderSnapshot plain =
        makeSnapshot({makeTrack()},
                     {noteEvent(0, RenderEventKind::NoteOn, 0, 69, 127, 1),
                      noteEvent(480, RenderEventKind::NoteOff, 0, 69, 127, 1)});
    const OfflineRenderResult plainOffline = renderOffline(plain, {kSampleRate, kBlockSize});
    CHECK(plainOffline.frameCount == 12000);
    // The renderer accumulates phase sample by sample, so compare against the closed form
    // with float tolerance rather than bit equality.
    const double phaseInc = 2.0 * std::numbers::pi * 440.0 /
                            static_cast<double>(kSampleRate);
    const double amplitude = 127.0 / 127.0 * 0.1;
    for (std::size_t frame = 0; frame < 12000; ++frame) {
        const double expected =
            std::sin(static_cast<double>(frame) * phaseInc) * amplitude;
        checkClose(plainOffline.interleaved[frame * 2], expected, 1e-6, "plain left");
        checkClose(plainOffline.interleaved[frame * 2 + 1], expected, 1e-6, "plain right");
    }

    // Adding effects (including long delay/reverb) must not extend totalFrames.
    RenderSnapshot withEffects = plain;
    withEffects.tracks[0].effects = {makeDelay(2000.0, 0.5, 0.5),
                                     makeReverb(0.9, 0.1, 0.5, 1.0)};
    Renderer renderer(withEffects);
    renderer.prepare({kSampleRate, kBlockSize});
    CHECK(renderer.totalFrames() == 12000);
    const OfflineRenderResult effectsOffline =
        renderOffline(withEffects, {kSampleRate, kBlockSize});
    CHECK(effectsOffline.frameCount == 12000);

    // Audio-clip fixture: every rendered sample of the no-effect snapshot is exactly the
    // source sample scaled by track gain and the balance law.
    std::vector<float> samples = testRamp(4000);
    RenderSnapshot clip = clipSnapshot(samples, 160, makeTrack(0.5, 0.25));
    const std::vector<float> clipOut = bitExactOffline(clip);
    CHECK(clipOut.size() == 4000 * 2);
    for (std::size_t frame = 0; frame < 4000; ++frame) {
        CHECK(clipOut[frame * 2] == static_cast<float>(samples[frame * 2] * 0.5 * 0.75));
        CHECK(clipOut[frame * 2 + 1] == static_cast<float>(samples[frame * 2 + 1] * 0.5));
    }
}

// --- prepare validation -------------------------------------------------------------------------

TEST_CASE(rendererPrepareValidatesEffectsWithExactMessages) {
    const auto messageFor = [](const RenderSnapshot& snapshot) {
        Renderer renderer(snapshot);
        return invalidMessage([&] { renderer.prepare({kSampleRate, kBlockSize}); });
    };

    // Unknown kind (only reachable from a hand-built snapshot).
    {
        Effect unknown = makeEffect("f9", EffectKind::Delay);
        unknown.kind = static_cast<EffectKind>(9);
        const RenderSnapshot snapshot = withEffectOnTrack0(makeTrack(), {unknown});
        CHECK(messageFor(snapshot) == "RenderSnapshot: effect 'f9' has unknown kind");
    }
    // Invalid parameter table: unknown name, duplicate, unsorted, missing.
    {
        Effect badName = makeDelay(10.0, 0.5, 1.0);
        badName.parameters[1].name = "bogus";
        CHECK(messageFor(withEffectOnTrack0(makeTrack(), {badName})) ==
              "RenderSnapshot: effect 'f1' has invalid parameters");

        Effect duplicate = makeDelay(10.0, 0.5, 1.0);
        duplicate.parameters = {{"feedback", 0.3}, {"feedback", 0.2}, {"mix", 0.5}};
        CHECK(messageFor(withEffectOnTrack0(makeTrack(), {duplicate})) ==
              "RenderSnapshot: effect 'f1' has invalid parameters");

        Effect unsorted = makeDelay(10.0, 0.5, 1.0);
        unsorted.parameters = {{"mix", 0.5}, {"delayMs", 250.0}, {"feedback", 0.3}};
        CHECK(messageFor(withEffectOnTrack0(makeTrack(), {unsorted})) ==
              "RenderSnapshot: effect 'f1' has invalid parameters");

        Effect missing = makeDelay(10.0, 0.5, 1.0);
        missing.parameters.pop_back();
        CHECK(messageFor(withEffectOnTrack0(makeTrack(), {missing})) ==
              "RenderSnapshot: effect 'f1' has invalid parameters");
    }
    // Out of range: above/below bounds, NaN and infinity report the same message.
    for (double bad : {std::numeric_limits<double>::quiet_NaN(),
                       std::numeric_limits<double>::infinity(),
                       -std::numeric_limits<double>::infinity(), -0.1, 1.5}) {
        Effect effect = makeDelay(10.0, 0.5, bad);
        CHECK(messageFor(withEffectOnTrack0(makeTrack(), {effect})) ==
              "RenderSnapshot: effect 'f1' parameter 'mix' is out of range");
    }
    // Valid snapshot prepares cleanly.
    {
        const RenderSnapshot valid = withEffectOnTrack0(makeTrack(), {makeEq(3.0)});
        Renderer renderer(valid);
        CHECK(!throwsInvalidArgument([&] { renderer.prepare({kSampleRate, kBlockSize}); }));
    }
    // Tracks and chains are validated in snapshot order.
    {
        Effect badFirst = makeDelay(10.0, 0.5, 5.0);  // mix out of range
        Effect badSecond = makeEffect("f8", EffectKind::Reverb);
        badSecond.kind = static_cast<EffectKind>(9);
        RenderSnapshot snapshot = makeSnapshot({makeTrack(), makeTrack()});
        snapshot.tracks[0].effects = {makeEq(0.0), badFirst};
        snapshot.tracks[1].effects = {badSecond};
        CHECK(messageFor(snapshot) ==
              "RenderSnapshot: effect 'f1' parameter 'mix' is out of range");
    }
}

TEST_CASE(rendererPrepareEffectErrorsComeAfterAudioErrorsAndKeepPriorState) {
    // Audio errors win over effect errors even when both are present.
    {
        RenderSnapshot snapshot = withEffectOnTrack0(makeTrack(), {makeDelay(10.0, 0.5, 5.0)});
        snapshot.audioSources = {makeSource("s1", impulseStereo(10))};
        RenderAudioClip clip = makeClip(0, 0, 1);
        clip.gain = -1.0;
        snapshot.audioClips = {clip};
        Renderer renderer(snapshot);
        CHECK(invalidMessage([&] { renderer.prepare({kSampleRate, kBlockSize}); }) ==
              "RenderSnapshot: audio clip gain out of range");
    }

    // Failed effect validation keeps the previous prepared state and the old effect chain.
    RenderSnapshot valid = clipSnapshot(testRamp(4000), 160, makeTrack());
    valid.tracks[0].effects = {makeDelay(10.0, 0.4, 0.5)};
    const std::vector<float> reference = bitExactOffline(valid);
    // Copy the snapshot so the offline reference is untouched by the mutation below (the
    // Renderer holds a reference to `valid`, so mutating it after prepare affects prepare).
    Renderer renderer(valid);
    renderer.prepare({kSampleRate, kBlockSize});
    std::vector<float> block(100 * 2, 0.0f);
    CHECK(renderer.renderBlock(std::span<float>(block), 100) == 100);
    CHECK(renderer.positionFrames() == 100);

    Effect invalid = makeDelay(10.0, 0.4, 0.5);
    setParam(invalid, "mix", 2.0);
    valid.tracks[0].effects = {invalid};
    CHECK(throwsInvalidArgument([&] { renderer.prepare({kSampleRate, kBlockSize}); }));
    CHECK(renderer.positionFrames() == 100);
    CHECK(renderer.totalFrames() == 4000);
    checkEquals(drainRenderer(renderer, kBlockSize), sliceOf(reference, 100, 3900),
                "prior effect chain survives failed prepare");

    // A plain invalid parameter fails validateEffect before EffectProcessor::prepare too;
    // the snapshot stays usable for the report check.
    CHECK(invalidMessage([&] { renderer.prepare({kSampleRate, kBlockSize}); }) ==
          "RenderSnapshot: effect 'f1' parameter 'mix' is out of range");
}

// --- zero allocations on the audio thread --------------------------------------------------------

TEST_CASE(rendererRenderBlockWithEffectsAndLocateDoNotAllocate) {
    RenderTrack track = makeTrack();
    track.effects = {makeEq(6.0), makeCompressor(-24.0, 6.0, 2.0, 5.0, 50.0),
                     makeDelay(10.0, 0.4, 0.6), makeReverb(0.6, 0.3, 0.5, 0.8)};
    const RenderSnapshot snapshot = clipSnapshot(testRamp(4000), 160, track);
    Renderer renderer(snapshot);
    renderer.prepare({kSampleRate, kBlockSize});
    std::vector<float> block(kBlockSize * 2, 0.0f);

    // Self-check: the shared hook must observe a deliberate allocation.
    resetAllocationCount();
    setCountAllocations(true);
    {
        std::vector<int> probe(16, 0);
        probe.push_back(1);
    }
    setCountAllocations(false);
    CHECK(allocationCount() > 0);

    resetAllocationCount();
    setCountAllocations(true);
    while (renderer.renderBlock(std::span<float>(block), kBlockSize) > 0) {
    }
    renderer.locate(0);
    while (renderer.renderBlock(std::span<float>(block), kBlockSize) > 0) {
    }
    renderer.locate(1000);
    while (renderer.renderBlock(std::span<float>(block), kBlockSize) > 0) {
    }
    renderer.locate(4000);
    CHECK(renderer.renderBlock(std::span<float>(block), kBlockSize) == 0);
    setCountAllocations(false);
    CHECK(allocationCount() == 0);
}

// --- PlaybackSession integration -----------------------------------------------------------------

TEST_CASE(playbackSessionEffectsStreamMatchesOfflineAndResetsOnLoopWrap) {
    // Streaming with effects matches offline sample for sample.
    {
        RenderTrack track = makeTrack();
        track.effects = {makeDelay(10.0, 0.4, 0.5), makeReverb(0.5, 0.2, 0.33, 1.0)};
        const RenderSnapshot snapshot = clipSnapshot(testRamp(4000), 160, track);
        const OfflineRenderResult offline = renderOffline(snapshot, {kSampleRate, kBlockSize});
        PlaybackSession session(snapshot, {kSampleRate, kBlockSize});
        session.play();
        const std::vector<float> streamed = streamCallbacks(session, 1056, 4);
        checkEquals(sliceOf(streamed, 0, 4000), offline.interleaved, "effects stream offline");
        CHECK(session.finished());
    }

    // Loop wrap: once playback wraps to the loop start, the effect state is reset, so the
    // wrapped frames equal the offline render from frame 0 with fresh state.
    {
        RenderTrack track = makeTrack();
        track.effects = {makeDelay(10.0, 0.5, 0.5), makeReverb(0.5, 0.3, 0.4, 1.0)};
        const RenderSnapshot snapshot =
            makeSnapshot({track},
                         {noteEvent(0, RenderEventKind::NoteOn, 0, 69, 127, 1),
                          noteEvent(1920, RenderEventKind::NoteOff, 0, 69, 127, 1)});
        const OfflineRenderResult offline = renderOffline(snapshot, {kSampleRate, kBlockSize});
        CHECK(offline.frameCount == 48000);

        // Loop [0, 480) ticks = [0, 12000) frames.
        PlaybackSession session(snapshot, {kSampleRate, kBlockSize});
        CHECK(session.setLoop(0, 480));
        session.play();
        const std::vector<float> before = streamCallbacks(session, 1056, 11);  // 11616 frames
        checkEquals(before, sliceOf(offline.interleaved, 0, 11616), "before loop wrap");
        CHECK(session.positionFrames() == 11616);
        const std::vector<float> crossing = renderOnce(session, 1056);
        CHECK(session.playing());
        CHECK(!session.finished());
        // 12000 - 11616 = 384 frames to the loop end, then 672 frames after the wrap.
        CHECK(session.positionFrames() == 672);
        checkEquals(sliceOf(crossing, 0, 384), sliceOf(offline.interleaved, 11616, 384),
                    "tail before wrap");
        checkEquals(sliceOf(crossing, 384, 672), sliceOf(offline.interleaved, 0, 672),
                    "wrapped frames use reset effect state");
    }
}

TEST_CASE(playbackSessionUpdateSnapshotToEffectsResetsStateAndDoesNotLeak) {
    const RenderSnapshot original = clipSnapshot(testRamp(4000), 160, makeTrack());
    RenderSnapshot next = original;
    next.tracks[0].effects = {makeDelay(10.0, 0.4, 0.5), makeCompressor(-18.0, 4.0, 0.0, 5.0, 80.0)};

    const int baseline = detail::liveRenderProgramCount();
    {
        PlaybackSession session(original, {kSampleRate, kBlockSize});
        CHECK(detail::liveRenderProgramCount() == baseline + 1);
        session.play();
        const std::vector<float> head = streamCallbacks(session, 512, 2);  // 1024 frames
        const std::vector<float> originalOffline = bitExactOffline(original);
        checkEquals(head, sliceOf(originalOffline, 0, 1024), "before switch");

        session.updateSnapshot(next);
        CHECK(detail::liveRenderProgramCount() == baseline + 2);  // pending queued
        const std::vector<float> after = renderOnce(session, 512);
        CHECK(session.positionFrames() == 1024 + 512);

        // The new program is located at the kept position; locate() resets effect state, so
        // the next block matches a fresh renderer of the new snapshot located at 1024.
        Renderer expected(next);
        expected.prepare({kSampleRate, kBlockSize});
        expected.locate(1024);
        const std::vector<float> expectedAfter = drainRenderer(expected, kBlockSize);
        checkEquals(after, sliceOf(expectedAfter, 0, 512), "after switch to effects snapshot");

        session.collectRetired();
        CHECK(detail::liveRenderProgramCount() == baseline + 1);
    }
    CHECK(detail::liveRenderProgramCount() == baseline);

    // A failed effect-snapshot update keeps the active program and leaks no program.
    {
        PlaybackSession session(original, {kSampleRate, kBlockSize});
        session.play();
        (void)streamCallbacks(session, 512, 2);
        RenderSnapshot bad = next;
        setParam(bad.tracks[0].effects[0], "mix", 2.0);
        const int before = detail::liveRenderProgramCount();
        CHECK(throwsInvalidArgument([&] { session.updateSnapshot(bad); }));
        CHECK(detail::liveRenderProgramCount() == before);
        const std::vector<float> still = streamCallbacks(session, 512, 1);
        checkEquals(still, sliceOf(bitExactOffline(original), 1024, 512), "after failed update");
    }
}

// --- v0.9.2 FR-7: eq sample-rate validation through Renderer::prepare ----------------------------

TEST_CASE(rendererPrepareRejectsEqBandsAtNyquistAndKeepsPriorState) {
    // 16 kHz with an active high shelf at 12000 Hz: the static table accepts it, the
    // sample-rate check rejects it with the RenderSnapshot prefix and the exact message.
    auto sampleRateEq = [](double highFreqHz, double highGainDb) {
        Effect effect = makeEffect("f2", EffectKind::Eq);
        setParam(effect, "highFreqHz", highFreqHz);
        setParam(effect, "highGainDb", highGainDb);
        return effect;
    };
    {
        const RenderSnapshot bad =
            withEffectOnTrack0(makeTrack(), {sampleRateEq(12000.0, 6.0)});
        Renderer renderer(bad);
        CHECK(invalidMessage([&] { renderer.prepare({16000, kBlockSize}); }) ==
              "RenderSnapshot: effect 'f2' parameter 'highFreqHz' is out of range for sampleRate");
        // 48 kHz accepts the same snapshot.
        CHECK(!throwsInvalidArgument([&] { renderer.prepare({kSampleRate, kBlockSize}); }));
    }
    // The static 15.2 table still reports first: 20000 Hz is out of the static range and
    // reports the existing message, not the sample-rate one.
    {
        const RenderSnapshot staticError =
            withEffectOnTrack0(makeTrack(), {sampleRateEq(20000.0, 6.0)});
        Renderer renderer(staticError);
        CHECK(invalidMessage([&] { renderer.prepare({16000, kBlockSize}); }) ==
              "RenderSnapshot: effect 'f2' parameter 'highFreqHz' is out of range");
    }
    // Identity band (gain 0) passes at 16 kHz even though 12000 >= Fs/2.
    {
        const RenderSnapshot identity =
            withEffectOnTrack0(makeTrack(), {sampleRateEq(12000.0, 0.0)});
        Renderer renderer(identity);
        CHECK(!throwsInvalidArgument([&] { renderer.prepare({16000, kBlockSize}); }));
    }

    // A failed sample-rate prepare keeps the prior prepared state and old effect chain.
    // A note snapshot (no audio sources) is sample-rate independent, so the prepare at
    // 16 kHz reaches the effect checks instead of failing on source sample rates.
    RenderTrack track = makeTrack();
    track.effects = {makeDelay(10.0, 0.4, 0.5)};
    RenderSnapshot valid = makeSnapshot(
        {track}, {noteEvent(0, RenderEventKind::NoteOn, 0, 69, 127, 1),
                  noteEvent(480, RenderEventKind::NoteOff, 0, 69, 127, 1)});
    const std::vector<float> reference = bitExactOffline(valid);
    Renderer renderer(valid);
    renderer.prepare({kSampleRate, kBlockSize});
    std::vector<float> block(100 * 2, 0.0f);
    CHECK(renderer.renderBlock(std::span<float>(block), 100) == 100);
    CHECK(renderer.positionFrames() == 100);

    valid.tracks[0].effects = {sampleRateEq(12000.0, 6.0)};
    CHECK(invalidMessage([&] { renderer.prepare({16000, kBlockSize}); }) ==
          "RenderSnapshot: effect 'f2' parameter 'highFreqHz' is out of range for sampleRate");
    CHECK(renderer.positionFrames() == 100);
    CHECK(renderer.totalFrames() == 12000);
    checkEquals(drainRenderer(renderer, kBlockSize), sliceOf(reference, 100, 12000 - 100),
                "prior effect chain survives failed sample-rate prepare");
}

// --- v0.9.2 FR-11: bypassed effects skip reset() on locate ----------------------------------------

TEST_CASE(rendererLocateBypassedEffectsMatchEmptyChain) {
    const RenderSnapshot emptySnapshot = clipSnapshot(testRamp(4000), 160, makeTrack());
    const std::vector<float> dry = bitExactOffline(emptySnapshot);

    const Effect bypassedDelay = makeDelay(10.0, 0.5, 1.0, false);
    const Effect bypassedReverb = makeReverb(0.6, 0.3, 0.5, 0.8, false);
    RenderSnapshot delaySnapshot = emptySnapshot;
    delaySnapshot.tracks[0].effects = {bypassedDelay};
    RenderSnapshot comboSnapshot = emptySnapshot;
    comboSnapshot.tracks[0].effects = {bypassedDelay, bypassedReverb};

    Renderer empty(emptySnapshot);
    empty.prepare({kSampleRate, kBlockSize});
    Renderer delay(delaySnapshot);
    delay.prepare({kSampleRate, kBlockSize});
    Renderer combo(comboSnapshot);
    combo.prepare({kSampleRate, kBlockSize});

    for (Renderer* renderer : {&delay, &combo}) {
        // renderBlock from 0, then locate(0) and locate(f) sequences match the empty chain
        // byte for byte at every step.
        renderer->locate(0);
        empty.locate(0);
        checkEquals(drainRenderer(*renderer, kBlockSize), dry, "bypassed chain from start");
        checkEquals(drainRenderer(empty, kBlockSize), dry, "empty chain from start");

        renderer->locate(0);
        empty.locate(0);
        std::vector<float> head(512 * 2, 0.0f);
        CHECK(renderer->renderBlock(std::span<float>(head), 512) == 512);
        CHECK(empty.renderBlock(std::span<float>(head), 512) == 512);
        checkEquals(head, sliceOf(dry, 0, 512), "bypassed chain renderBlock first 512");

        renderer->locate(0);
        empty.locate(0);
        checkEquals(drainRenderer(*renderer, kBlockSize), dry, "bypassed chain after locate(0)");
        checkEquals(drainRenderer(empty, kBlockSize), dry, "empty chain after locate(0)");

        renderer->locate(1700);
        empty.locate(1700);
        checkEquals(drainRenderer(*renderer, kBlockSize), sliceOf(dry, 1700, 4000 - 1700),
                    "bypassed chain after locate(1700)");
        checkEquals(drainRenderer(empty, kBlockSize), sliceOf(dry, 1700, 4000 - 1700),
                    "empty chain after locate(1700)");

        renderer->locate(4000);  // clamps to totalFrames
        renderer->locate(1700);
        checkEquals(drainRenderer(*renderer, kBlockSize), sliceOf(dry, 1700, 4000 - 1700),
                    "bypassed chain after locate(past end) then locate(1700)");
    }
}

TEST_CASE(rendererLocateBypassedChainDoesNotAllocate) {
    RenderSnapshot snapshot = clipSnapshot(testRamp(4000), 160, makeTrack());
    const Effect bypassedDelay = makeDelay(10.0, 0.5, 1.0, false);
    const Effect bypassedReverb = makeReverb(0.6, 0.3, 0.5, 0.8, false);
    snapshot.tracks[0].effects = {bypassedDelay, bypassedReverb,
                                  makeDelay(20.0, 0.4, 0.6, false)};
    Renderer renderer(snapshot);
    renderer.prepare({kSampleRate, kBlockSize});
    std::vector<float> block(kBlockSize * 2, 0.0f);

    // Self-check: the shared hook must observe a deliberate allocation.
    resetAllocationCount();
    setCountAllocations(true);
    {
        std::vector<int> probe(16, 0);
        probe.push_back(1);
    }
    setCountAllocations(false);
    CHECK(allocationCount() > 0);

    resetAllocationCount();
    setCountAllocations(true);
    while (renderer.renderBlock(std::span<float>(block), kBlockSize) > 0) {
    }
    for (int i = 0; i < 1000; ++i) {
        renderer.locate(static_cast<std::uint64_t>((i * 37) % 4001));
    }
    renderer.locate(0);
    setCountAllocations(false);
    CHECK(allocationCount() == 0);
}

TEST_CASE(rendererLocateBypassedDelayChainStaysWithinBudget) {
    // 8 bypassed delays at 48 kHz: each delay buffer is 2 * 48000 doubles per channel, so
    // zeroing them on every locate() is ~12 MB per call. With reset() skipping bypassed
    // processors, 1000 locates stay far below this generous Debug bound.
    RenderSnapshot snapshot = clipSnapshot(testRamp(4000), 160, makeTrack());
    for (int i = 0; i < 8; ++i) {
        Effect effect = makeEffect("f" + std::to_string(i + 1), EffectKind::Delay, false);
        setParam(effect, "delayMs", 500.0);
        setParam(effect, "feedback", 0.5);
        setParam(effect, "mix", 1.0);
        snapshot.tracks[0].effects.push_back(effect);
    }
    Renderer renderer(snapshot);
    renderer.prepare({kSampleRate, kBlockSize});

    const auto started = std::chrono::steady_clock::now();
    for (int i = 0; i < 1000; ++i) {
        renderer.locate(static_cast<std::uint64_t>((i * 53) % 4001));
    }
    const auto elapsed =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() -
                                                              started)
            .count();
    CHECK(elapsed < 200);

    // Two identical locate(0) calls leave the renderer in the same deterministic state.
    renderer.locate(0);
    const std::vector<float> first = drainRenderer(renderer, kBlockSize);
    renderer.locate(0);
    const std::vector<float> second = drainRenderer(renderer, kBlockSize);
    checkEquals(first, second, "repeat locate(0) on bypassed chain");
    checkEquals(first, bitExactOffline(clipSnapshot(testRamp(4000), 160, makeTrack())),
                "bypassed chain matches empty chain after repeated locate(0)");
}

TEST_CASE(rendererLocateStillResetsEnabledDelay) {
    RenderTrack track = makeTrack();
    track.effects = {makeDelay(10.0, 0.5, 0.5, true)};
    const RenderSnapshot snapshot = clipSnapshot(testRamp(4000), 160, track);
    const std::vector<float> offline = bitExactOffline(snapshot);

    Renderer renderer(snapshot);
    renderer.prepare({kSampleRate, kBlockSize});
    (void)drainRenderer(renderer, kBlockSize);  // fill the delay line
    renderer.locate(0);
    checkEquals(drainRenderer(renderer, kBlockSize), offline,
                "enabled delay resets on locate(0)");

    // locate(f) on an enabled delay also leaves it at its prepared initial state: the
    // slice from f equals a fresh renderer located at f.
    Renderer fresh(snapshot);
    fresh.prepare({kSampleRate, kBlockSize});
    fresh.locate(1700);
    renderer.locate(1700);
    const std::vector<float> located = drainRenderer(renderer, kBlockSize);
    checkEquals(located, drainRenderer(fresh, kBlockSize),
                "enabled delay locate(f) equals fresh located renderer");
    // The located output differs from the offline continuation because the delay state
    // was cleared; this confirms the reset is observable for enabled effects.
    bool differs = false;
    const std::vector<float> continuation = sliceOf(offline, 1700, 4000 - 1700);
    CHECK(located.size() == continuation.size());
    for (std::size_t i = 0; i < located.size(); ++i) {
        if (located[i] != continuation[i]) differs = true;
    }
    CHECK(differs);
}
