#include "test_framework.hpp"

#include "daw/core/document.hpp"
#include "daw/core/tempo_map.hpp"
#include "daw/engine/playback.hpp"
#include "daw/engine/render_snapshot.hpp"
#include "daw/engine/renderer.hpp"
#include "daw/engine/synth_preset.hpp"
#include "platform/fake_audio_device.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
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

// Constant 1.0 envelope with no release tail: the voice output is the bare sine scaled by
// velocity, so gain expectations stay independent of the envelope.
const SynthPreset kFlatPreset{Waveform::Sine, 0.0, 0.0, 1.0, 0.0, 0.0};
const SynthPreset kDefaultPreset{Waveform::Sine, 0.005, 0.080, 0.70, 0.050, 0.0};

// docs/data-models.md 14.7 example buffer: [1, 1, 0.5, 0.5, -0.5, -0.5, -1, -1].
const std::vector<float> kFourFramePcm{1.0f, 1.0f, 0.5f, 0.5f, -0.5f, -0.5f, -1.0f, -1.0f};
// Asymmetric buffers so left/right confusion shows up.
const std::vector<float> kStereoPcm{1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f, 7.0f, 8.0f};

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

template <typename Fn>
std::string invalidMessage(Fn&& fn) {
    try {
        fn();
    } catch (const std::invalid_argument& error) {
        return error.what();
    }
    throw Failure("expected std::invalid_argument");
}

void checkClose(double actual, double expected, double tolerance, const char* what = "") {
    if (!(std::fabs(actual - expected) <= tolerance)) {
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

double leftAt(const OfflineRenderResult& result, std::size_t frame) {
    return leftAt(result.interleaved, frame);
}

double rightAt(const OfflineRenderResult& result, std::size_t frame) {
    return rightAt(result.interleaved, frame);
}

double gainSmoothing(int sampleRate) {
    return 1.0 - std::exp(-1.0 / (0.005 * static_cast<double>(sampleRate)));
}

// Channel gain after n smoothing steps from `start` toward `target` (docs/data-models.md 12.3).
double gainAfter(double start, double target, std::size_t steps, int sampleRate) {
    const double oneMinusA = 1.0 - gainSmoothing(sampleRate);
    return target + std::pow(oneMinusA, static_cast<double>(steps)) * (start - target);
}

std::shared_ptr<const std::vector<float>> pcm(std::vector<float> samples) {
    return std::make_shared<const std::vector<float>>(std::move(samples));
}

RenderAudioSource makeSource(std::string id, std::vector<float> samples,
                             int sampleRate = kSampleRate) {
    RenderAudioSource source;
    source.id = std::move(id);
    source.sampleRate = sampleRate;
    source.frameCount = samples.size() / 2;
    source.interleaved = pcm(std::move(samples));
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

RenderTrack makeTrack(double gain = 1.0, double pan = 0.0, bool audible = true,
                      SynthPreset preset = kFlatPreset) {
    RenderTrack track;
    track.gain = gain;
    track.pan = pan;
    track.audible = audible;
    track.preset = preset;
    return track;
}

RenderTrack makeSamplerTrack(int sourceIndex, double gain = 1.0, double pan = 0.0,
                             bool audible = true, SynthPreset preset = kFlatPreset) {
    RenderTrack track = makeTrack(gain, pan, audible, preset);
    track.samplerSourceIndex = sourceIndex;
    return track;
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

RenderSnapshot makeSnapshot(std::vector<RenderTrack> tracks, std::vector<RenderEvent> events = {},
                            std::vector<TempoEvent> tempoMap = {{0, 500000}}) {
    RenderSnapshot snapshot;
    snapshot.tempoMap = std::move(tempoMap);
    snapshot.tracks = std::move(tracks);
    snapshot.events = std::move(events);
    return snapshot;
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

double samplerAmplitude(int velocity) {
    return static_cast<double>(velocity) / 127.0 * 0.1;
}

double samplerStep(int pitch) {
    return std::exp2(static_cast<double>(pitch - 60) / 12.0);
}

// docs/data-models.md 13.3: fixed +/-2 semitone bend around 8192.
double bendRatio(int value) {
    return std::exp2(((static_cast<double>(value) - 8192.0) / 8192.0) * 2.0 / 12.0);
}

// Linear-interpolated stereo frame of `buffer` at fractional position `position`.
void sampleAt(const std::vector<float>& buffer, double position, double& left, double& right) {
    const std::size_t frameCount = buffer.size() / 2;
    const std::size_t i = static_cast<std::size_t>(std::floor(position));
    const std::size_t j = std::min(i + 1, frameCount - 1);
    const double frac = position - static_cast<double>(i);
    left = static_cast<double>(buffer[2 * i]) +
           (static_cast<double>(buffer[2 * j]) - static_cast<double>(buffer[2 * i])) * frac;
    right = static_cast<double>(buffer[2 * i + 1]) +
            (static_cast<double>(buffer[2 * j + 1]) - static_cast<double>(buffer[2 * i + 1])) *
                frac;
}

// One sampler note on track 0 at 120 BPM / 48 kHz (1 tick = 25 frames).
RenderSnapshot singleSamplerNote(Tick noteOffTick, int pitch = 60, int velocity = 127,
                                 RenderTrack track = makeSamplerTrack(0)) {
    return makeSnapshot({std::move(track)},
                        {noteEvent(0, RenderEventKind::NoteOn, 0, pitch, velocity, 1),
                         noteEvent(noteOffTick, RenderEventKind::NoteOff, 0, pitch, velocity, 1)});
}

Project makeCoreTrackProject() {
    Project project;
    project.tempoMap = {{0, 500000}};
    project.timeSignatures = {{0, 4, 4}};
    return project;
}

Track makeCoreTrack(std::string id, std::string name) {
    Track track;
    track.id = std::move(id);
    track.name = std::move(name);
    return track;
}

Clip makeAudioCoreClip(std::string id, Tick startTick, Tick lengthTicks, std::string sourceId) {
    Clip clip;
    clip.id = std::move(id);
    clip.startTick = startTick;
    clip.lengthTicks = lengthTicks;
    clip.kind = ClipKind::Audio;
    clip.sourceId = std::move(sourceId);
    return clip;
}

AudioSourceBuffer makeTableBuffer(int sampleRate, std::vector<float> samples) {
    AudioSourceBuffer buffer;
    buffer.sampleRate = sampleRate;
    buffer.frameCount = samples.size() / 2;
    buffer.interleaved = pcm(std::move(samples));
    return buffer;
}

// Project with two audio sources (`s1`: asymmetric stereo ramp, `s2`: 14.7 tone), a MIDI
// synth track, a sampler track and an audio clip, built through buildRenderSnapshot.
RenderSnapshot makeMixedBuiltSnapshot() {
    std::vector<float> ramp;
    for (int i = 0; i < 400; ++i) {
        ramp.push_back(static_cast<float>(i % 7) / 10.0f);
        ramp.push_back(-static_cast<float>(i % 5) / 8.0f);
    }
    Project project = makeCoreTrackProject();
    project.audioSources = {
        AudioSource{"s1", "ramp.wav", kSampleRate, 2, ramp.size() / 2},
        AudioSource{"s2", "tone.wav", kSampleRate, 2, 4},
    };
    Track synth = makeCoreTrack("t1", "Synth");
    synth.instrument = Instrument{"builtin.synth", "default"};
    Clip midi;
    midi.id = "c6";
    midi.startTick = 0;
    midi.lengthTicks = 960;
    midi.notes = {Note{"n7", 60, 100, 0, 10, 480}};
    midi.controlEvents = {ControlEvent{"e8", 20, ControlEventType::ControlChange, 0, 7, 100, 0}};
    synth.clips = {midi};
    Track sampler = makeCoreTrack("t2", "Sampler");
    sampler.instrument = Instrument{"builtin.sampler", "s2"};
    Clip sampleClip;
    sampleClip.id = "c9";
    sampleClip.startTick = 0;
    sampleClip.lengthTicks = 1920;
    sampleClip.notes = {Note{"n10", 61, 90, 0, 30, 700},
                        Note{"n11", 48, 127, 0, 200, 300}};
    sampler.clips = {sampleClip};
    Track audio = makeCoreTrack("t3", "Audio");
    audio.instrument = Instrument{"builtin.synth", "default"};
    audio.gain = 0.8;
    Clip audioClip = makeAudioCoreClip("c12", 100, 300, "s1");
    audioClip.gain = 0.5;
    audioClip.fadeInTicks = 40;
    audioClip.fadeOutTicks = 60;
    audioClip.loopEnabled = true;
    audioClip.loopTicks = 120;
    audioClip.sourceOffsetTicks = 8;
    audio.clips = {audioClip};
    project.tracks = {synth, sampler, audio};
    AudioSourceTable table;
    table["s1"] = makeTableBuffer(kSampleRate, ramp);
    table["s2"] = makeTableBuffer(kSampleRate, kFourFramePcm);
    return buildRenderSnapshot(project, table);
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

}  // namespace

// --- Audio clips (docs/data-models.md 14.3, 14.6, 14.7) ---------------------------------

TEST_CASE(audioClipPlaysSourceFramesThenSilence) {
    // 14.7: 4-frame source, lengthTicks 1 = 25 frames at 120 BPM / 48 kHz. Track gain 2.0
    // scales both channels; frames 4..24 are past the source end and contribute 0.
    RenderSnapshot snapshot = makeSnapshot({makeTrack(2.0)});
    snapshot.audioSources = {makeSource("s3", kFourFramePcm)};
    snapshot.audioClips = {makeClip(0, 0, 1)};
    const OfflineRenderResult result = renderOffline(snapshot, {kSampleRate, kBlockSize});
    CHECK(result.frameCount == 25);
    for (std::size_t frame = 0; frame < 4; ++frame) {
        const double expected = static_cast<double>(kFourFramePcm[frame * 2]) * 2.0;
        checkClose(leftAt(result, frame), expected, 1e-7);
        checkClose(rightAt(result, frame), expected, 1e-7);
    }
    for (std::size_t frame = 4; frame < 25; ++frame) {
        CHECK(leftAt(result, frame) == 0.0);
        CHECK(rightAt(result, frame) == 0.0);
    }

    // Stereo source keeps left/right separate: L = buf[2i] * gain, R = buf[2i+1] * gain.
    RenderSnapshot stereo = makeSnapshot({makeTrack(0.5)});
    stereo.audioSources = {makeSource("s3", kStereoPcm)};
    stereo.audioClips = {makeClip(0, 0, 1)};
    const OfflineRenderResult stereoResult = renderOffline(stereo, {kSampleRate, kBlockSize});
    CHECK(stereoResult.frameCount == 25);
    for (std::size_t frame = 0; frame < 4; ++frame) {
        checkClose(leftAt(stereoResult, frame), kStereoPcm[frame * 2] * 0.5, 1e-7);
        checkClose(rightAt(stereoResult, frame), kStereoPcm[frame * 2 + 1] * 0.5, 1e-7);
    }

    // Pan follows the balance law like every track: pan -1 puts everything on the left.
    RenderSnapshot panned = makeSnapshot({makeTrack(1.0, -1.0)});
    panned.audioSources = {makeSource("s3", kStereoPcm)};
    panned.audioClips = {makeClip(0, 0, 1)};
    const OfflineRenderResult pannedResult = renderOffline(panned, {kSampleRate, kBlockSize});
    for (std::size_t frame = 0; frame < 4; ++frame) {
        checkClose(leftAt(pannedResult, frame), kStereoPcm[frame * 2], 1e-7);
        CHECK(rightAt(pannedResult, frame) == 0.0);
    }
}

TEST_CASE(audioClipSourceOffsetAndGainAndStartTick) {
    // 100-frame stereo source with distinguishable left/right values.
    std::vector<float> ramp;
    for (int i = 0; i < 100; ++i) {
        ramp.push_back(static_cast<float>(i) * 0.01f);
        ramp.push_back(-static_cast<float>(i) * 0.02f);
    }
    RenderSnapshot snapshot = makeSnapshot({makeTrack(1.5)});
    snapshot.audioSources = {makeSource("s3", ramp)};
    RenderAudioClip clip = makeClip(0, 2, 1);  // starts at frame 50, 25 frames long
    clip.sourceOffsetTicks = 1;                // skip source frame 0 -> 25 frames
    clip.gain = 0.25;
    snapshot.audioClips = {clip};
    const OfflineRenderResult result = renderOffline(snapshot, {kSampleRate, kBlockSize});
    CHECK(result.frameCount == 75);
    for (std::size_t frame = 0; frame < 50; ++frame) {
        CHECK(leftAt(result, frame) == 0.0);
        CHECK(rightAt(result, frame) == 0.0);
    }
    const double factor = 1.5 * 0.25;
    for (std::size_t offset = 0; offset < 25; ++offset) {
        const std::size_t src = offset + 25;
        checkClose(leftAt(result, 50 + offset), ramp[src * 2] * factor, 1e-6);
        checkClose(rightAt(result, 50 + offset), ramp[src * 2 + 1] * factor, 1e-6);
    }
}

TEST_CASE(audioClipFadesFollowFormulaPerFrame) {
    // A buffer of ones so the output equals gain * fadeIn(t) * fadeOut(t) exactly.
    const std::vector<float> ones(100 * 2, 1.0f);

    // Fade-in only: fadeInTicks 2 -> 50 frames over a 100-frame window.
    {
        RenderSnapshot snapshot = makeSnapshot({makeTrack()});
        snapshot.audioSources = {makeSource("s1", ones)};
        RenderAudioClip clip = makeClip(0, 0, 4);
        clip.fadeInTicks = 2;
        snapshot.audioClips = {clip};
        const OfflineRenderResult result = renderOffline(snapshot, {kSampleRate, kBlockSize});
        CHECK(result.frameCount == 100);
        for (std::size_t t = 0; t < 100; ++t) {
            const double expected = t < 50 ? static_cast<double>(t) / 50.0 : 1.0;
            checkClose(leftAt(result, t), expected, 1e-7);
            checkClose(rightAt(result, t), expected, 1e-7);
        }
        CHECK(leftAt(result, 0) == 0.0);
        checkClose(leftAt(result, 49), 49.0 / 50.0, 1e-7);
        CHECK(leftAt(result, 50) == 1.0);
    }

    // Fade-out only: fadeOutTicks 2 -> 50 frames. t = L - 1 gives 1/50, t = L - 50 gives 1.
    {
        RenderSnapshot snapshot = makeSnapshot({makeTrack()});
        snapshot.audioSources = {makeSource("s1", ones)};
        RenderAudioClip clip = makeClip(0, 0, 4);
        clip.fadeOutTicks = 2;
        snapshot.audioClips = {clip};
        const OfflineRenderResult result = renderOffline(snapshot, {kSampleRate, kBlockSize});
        for (std::size_t t = 0; t < 100; ++t) {
            const double expected =
                (99 - t) >= 50 ? 1.0 : static_cast<double>(100 - t) / 50.0;
            checkClose(leftAt(result, t), expected, 1e-7);
            CHECK(leftAt(result, t) <= 1.0 + 1e-12);
        }
        CHECK(leftAt(result, 49) == 1.0);
        checkClose(leftAt(result, 50), 1.0, 1e-12);
        checkClose(leftAt(result, 51), 49.0 / 50.0, 1e-7);
        checkClose(leftAt(result, 99), 1.0 / 50.0, 1e-7);
    }

    // fadeOutFrames 150 > L 100: the factor at t = 0 is L / fadeOutFrames = 100/150 < 1 and
    // decreases linearly; it never exceeds 1.
    {
        RenderSnapshot snapshot = makeSnapshot({makeTrack()});
        snapshot.audioSources = {makeSource("s1", ones)};
        RenderAudioClip clip = makeClip(0, 0, 4);
        clip.fadeOutTicks = 6;  // 150 frames
        snapshot.audioClips = {clip};
        const OfflineRenderResult result = renderOffline(snapshot, {kSampleRate, kBlockSize});
        for (std::size_t t = 0; t < 100; ++t) {
            const double expected = static_cast<double>(100 - t) / 150.0;
            checkClose(leftAt(result, t), expected, 1e-7);
            CHECK(leftAt(result, t) < 1.0);
        }
        checkClose(leftAt(result, 0), 100.0 / 150.0, 1e-7);
    }

    // Overlapping fades multiply without rescaling: L = 50 frames (lengthTicks 2),
    // fadeIn 25 frames, fadeOut 75 frames (> L), so both fades overlap over the window.
    {
        RenderSnapshot snapshot = makeSnapshot({makeTrack()});
        snapshot.audioSources = {makeSource("s1", std::vector<float>(100, 0.5f))};
        RenderAudioClip clip = makeClip(0, 1, 2);  // window 25..75 (50 frames)
        clip.gain = 2.0;
        clip.fadeInTicks = 1;   // 25 frames
        clip.fadeOutTicks = 3;  // 75 frames
        snapshot.audioClips = {clip};
        const OfflineRenderResult result = renderOffline(snapshot, {kSampleRate, kBlockSize});
        const std::size_t L = 50;
        CHECK(result.frameCount == 75);
        for (std::size_t t = 0; t < L; ++t) {
            const double fadeIn = t >= 25 ? 1.0 : static_cast<double>(t) / 25.0;
            const double fadeOut = static_cast<double>(L - t) / 75.0;
            const double expected = 2.0 * 0.5 * fadeIn * fadeOut;
            checkClose(leftAt(result, 25 + t), expected, 1e-6);
            CHECK(leftAt(result, 25 + t) < 1.0);
        }
        CHECK(leftAt(result, 25) == 0.0);  // fadeIn(0) = 0
        for (std::size_t frame = 0; frame < 25; ++frame) {
            CHECK(leftAt(result, frame) == 0.0);
        }
    }
}

TEST_CASE(audioClipLoopWrapsSourcePosition) {
    // 14.7: lengthTicks 2 (50 frames), loopTicks 1 (25 frames), gain 0.5, loopEnabled.
    RenderSnapshot snapshot = makeSnapshot({makeTrack()});
    snapshot.audioSources = {makeSource("s3", kFourFramePcm)};
    RenderAudioClip clip = makeClip(0, 0, 2);
    clip.gain = 0.5;
    clip.loopEnabled = true;
    clip.loopTicks = 1;
    snapshot.audioClips = {clip};
    Renderer renderer(snapshot);
    renderer.prepare({kSampleRate, kBlockSize});
    CHECK(renderer.totalFrames() == 50);
    const OfflineRenderResult result = renderOffline(snapshot, {kSampleRate, kBlockSize});
    CHECK(result.frameCount == 50);
    const double expected[4] = {0.5, 0.25, -0.25, -0.5};
    for (const std::size_t pass : {std::size_t{0}, std::size_t{25}}) {
        for (std::size_t t = 0; t < 4; ++t) {
            checkClose(leftAt(result, pass + t), expected[t], 1e-7);
            checkClose(rightAt(result, pass + t), expected[t], 1e-7);
        }
        for (std::size_t t = 4; t < 25; ++t) {
            CHECK(leftAt(result, pass + t) == 0.0);
            CHECK(rightAt(result, pass + t) == 0.0);
        }
    }

    // A hand-built clip with loopEnabled && loopTicks == 0 plays non-looping: frame 0..3
    // and then srcPos >= frameCount -> 0 (the 25-frame window holds no wrap).
    RenderAudioClip degenerate = clip;
    degenerate.loopEnabled = true;
    degenerate.loopTicks = 0;
    degenerate.lengthTicks = 2;
    snapshot.audioClips = {degenerate};
    const OfflineRenderResult nonLoop = renderOffline(snapshot, {kSampleRate, kBlockSize});
    CHECK(nonLoop.frameCount == 50);
    for (std::size_t t = 0; t < 4; ++t) {
        checkClose(leftAt(nonLoop, t), expected[t], 1e-7);
    }
    for (std::size_t t = 4; t < 50; ++t) {
        CHECK(leftAt(nonLoop, t) == 0.0);
    }
}

TEST_CASE(audioClipZeroLengthAndTotalFramesRules) {
    // A length-0 clip never contributes and does not extend totalFrames.
    RenderSnapshot zero = makeSnapshot({makeTrack()});
    zero.audioSources = {makeSource("s3", kFourFramePcm)};
    RenderAudioClip clip = makeClip(0, 0, 0);
    zero.audioClips = {clip};
    {
        Renderer renderer(zero);
        renderer.prepare({kSampleRate, kBlockSize});
        CHECK(renderer.totalFrames() == 0);
    }
    const OfflineRenderResult zeroResult = renderOffline(zero, {kSampleRate, kBlockSize});
    CHECK(zeroResult.frameCount == 0);
    CHECK(zeroResult.interleaved.empty());

    // Zero-length clip later in the timeline does not extend totalFrames either.
    RenderSnapshot late = makeSnapshot({makeTrack()});
    late.audioSources = {makeSource("s3", kFourFramePcm)};
    late.audioClips = {makeClip(0, 0, 1), makeClip(0, 1000, 0)};
    const OfflineRenderResult lateResult = renderOffline(late, {kSampleRate, kBlockSize});
    CHECK(lateResult.frameCount == 25);

    // An inaudible (muted/solo-excluded) track's clip still extends totalFrames but is silent.
    RenderSnapshot muted = makeSnapshot({makeTrack(1.0, 0.0, false)});
    muted.audioSources = {makeSource("s3", kFourFramePcm)};
    muted.audioClips = {makeClip(0, 0, 1)};
    const OfflineRenderResult mutedResult = renderOffline(muted, {kSampleRate, kBlockSize});
    CHECK(mutedResult.frameCount == 25);
    CHECK(allZero(mutedResult.interleaved));

    // totalFrames is the max of the MIDI release rule and every audio clip endFrame.
    RenderSnapshot both = makeSnapshot({makeTrack()});
    both.audioSources = {makeSource("s3", kFourFramePcm)};
    both.audioClips = {makeClip(0, 0, 2)};  // 50 frames
    both.events = {noteEvent(0, RenderEventKind::NoteOn, 0, 60, 127, 1),
                   noteEvent(960, RenderEventKind::NoteOff, 0, 60, 127, 1)};  // 24000 frames
    Renderer bothRenderer(both);
    bothRenderer.prepare({kSampleRate, kBlockSize});
    CHECK(bothRenderer.totalFrames() == 24000);
    RenderSnapshot audioLonger = both;
    audioLonger.audioClips = {makeClip(0, 0, 40)};  // 1000 frames
    Renderer audioLongerRenderer(audioLonger);
    audioLongerRenderer.prepare({kSampleRate, kBlockSize});
    CHECK(audioLongerRenderer.totalFrames() == 24000);
    RenderSnapshot shortNote = both;
    shortNote.events = {noteEvent(0, RenderEventKind::NoteOn, 0, 60, 127, 1),
                        noteEvent(4, RenderEventKind::NoteOff, 0, 60, 127, 1)};  // 100 frames
    shortNote.audioClips = {makeClip(0, 0, 6)};                               // 150 frames
    std::vector<float> block(kBlockSize * 2);
    Renderer shortRenderer(shortNote);
    shortRenderer.prepare({kSampleRate, kBlockSize});
    CHECK(shortRenderer.totalFrames() == 150);
    CHECK(shortRenderer.renderBlock(std::span<float>(block), kBlockSize) == 150);
}

TEST_CASE(audioClipAccumulatesWithinAndAcrossTracks) {
    // Same track, two clips: one at 0..25 and one at tick 1..25..50, so frames 25..49 sum
    // both clips of track 0; track 1 adds its own clip at the same time.
    RenderSnapshot snapshot = makeSnapshot({makeTrack(1.0), makeTrack(0.5)});
    snapshot.audioSources = {makeSource("s1", kFourFramePcm), makeSource("s2", kStereoPcm)};
    RenderAudioClip first = makeClip(0, 0, 1, 0);
    first.gain = 0.5;
    RenderAudioClip second = makeClip(0, 1, 1, 0);
    second.gain = 1.0;
    RenderAudioClip other = makeClip(1, 1, 1, 1);
    snapshot.audioClips = {first, second, other};
    const OfflineRenderResult result = renderOffline(snapshot, {kSampleRate, kBlockSize});
    CHECK(result.frameCount == 50);
    for (std::size_t frame = 0; frame < 25; ++frame) {
        const double expected =
            frame < 4 ? kFourFramePcm[frame * 2] * 0.5 : 0.0;
        checkClose(leftAt(result, frame), expected, 1e-7);
        checkClose(rightAt(result, frame), expected, 1e-7);
    }
    for (std::size_t frame = 25; frame < 50; ++frame) {
        const std::size_t t = frame - 25;
        double expectedLeft = 0.0;
        double expectedRight = 0.0;
        if (t < 4) {
            expectedLeft += kFourFramePcm[t * 2] * 1.0;             // second clip
            expectedRight += kFourFramePcm[t * 2 + 1] * 1.0;
            expectedLeft += kStereoPcm[t * 2] * 0.5;                // track 1
            expectedRight += kStereoPcm[t * 2 + 1] * 0.5;
        }
        checkClose(leftAt(result, frame), expectedLeft, 1e-7);
        checkClose(rightAt(result, frame), expectedRight, 1e-7);
    }
}

TEST_CASE(audioClipIgnoresChannelGain) {
    // CC7 = 0 on the clip's track channel (track 0, channel 0): the synth voice on that
    // channel is silenced but the audio clip keeps its full level (14.6 step 5).
    RenderSnapshot snapshot = makeSnapshot({makeTrack(1.0), makeTrack(1.0)},
                                           {controlEvent(0, 0, 0, 7, 0),
                                            controlEvent(0, 0, 0, 11, 0)});
    snapshot.audioSources = {makeSource("s3", kFourFramePcm)};
    snapshot.audioClips = {makeClip(0, 0, 1)};
    const OfflineRenderResult result = renderOffline(snapshot, {kSampleRate, kBlockSize});
    CHECK(result.frameCount == 25);
    for (std::size_t frame = 0; frame < 4; ++frame) {
        checkClose(leftAt(result, frame), kFourFramePcm[frame * 2], 1e-7);
    }

    // Contrast: a sampler voice on the same channel is silenced by CC7 = 0 (through the
    // channel-gain smoothing, which is exactly why audio clips skip it).
    RenderSnapshot sampler = singleSamplerNote(1, 60, 127, makeSamplerTrack(0));
    sampler.audioSources = {makeSource("s3", kFourFramePcm)};
    sampler.events.push_back(controlEvent(0, 0, 0, 7, 0));
    const OfflineRenderResult samplerResult = renderOffline(sampler, {kSampleRate, kBlockSize});
    for (std::size_t frame = 0; frame < 4; ++frame) {
        checkClose(leftAt(samplerResult, frame),
                   kFourFramePcm[frame * 2] * samplerAmplitude(127) *
                       gainAfter(1.0, 0.0, frame + 1, kSampleRate),
                   1e-6);
    }
}

TEST_CASE(audioClipMutedAndSoloExclusion) {
    Project project = makeCoreTrackProject();
    project.audioSources = {AudioSource{"s1", "a.wav", kSampleRate, 2, 4},
                            AudioSource{"s2", "b.wav", kSampleRate, 2, 4}};
    Track a = makeCoreTrack("t1", "A");
    a.clips = {makeAudioCoreClip("c4", 0, 1, "s1")};
    Track b = makeCoreTrack("t2", "B");
    b.mute = true;
    b.clips = {makeAudioCoreClip("c5", 0, 1, "s2")};
    project.tracks = {a, b};
    AudioSourceTable table;
    table["s1"] = makeTableBuffer(kSampleRate, kStereoPcm);
    table["s2"] = makeTableBuffer(kSampleRate, kFourFramePcm);
    const RenderSnapshot snapshot = buildRenderSnapshot(project, table);
    CHECK(snapshot.tracks[1].audible == false);
    const OfflineRenderResult muted = renderOffline(snapshot, {kSampleRate, kBlockSize});
    CHECK(muted.frameCount == 25);
    for (std::size_t frame = 0; frame < 4; ++frame) {
        checkClose(leftAt(muted, frame), kStereoPcm[frame * 2], 1e-7);
    }

    // Solo on the muted track: only the muted track is "soloed", and mute still wins, so
    // nothing is audible while totalFrames stays 25.
    Project soloed = project;
    soloed.tracks[1].solo = true;
    const RenderSnapshot soloSnapshot = buildRenderSnapshot(soloed, table);
    CHECK(soloSnapshot.tracks[0].audible == false);
    CHECK(soloSnapshot.tracks[1].audible == false);
    const OfflineRenderResult soloResult = renderOffline(soloSnapshot, {kSampleRate, kBlockSize});
    CHECK(soloResult.frameCount == 25);
    CHECK(allZero(soloResult.interleaved));

    // Solo on track A excludes track B.
    Project soloA = project;
    soloA.tracks[1].mute = false;
    soloA.tracks[0].solo = true;
    const RenderSnapshot soloASnapshot = buildRenderSnapshot(soloA, table);
    const OfflineRenderResult soloAResult = renderOffline(soloASnapshot, {kSampleRate, kBlockSize});
    for (std::size_t frame = 0; frame < 4; ++frame) {
        checkClose(leftAt(soloAResult, frame), kStereoPcm[frame * 2], 1e-7);
    }
}

TEST_CASE(audioClipMultiTempoUsesFramesForTickFromZero) {
    // 120 BPM (20.8333 frames/tick) until tick 480, then 240 BPM (10.4167 frames/tick).
    const std::vector<TempoEvent> tempoMap = {{0, 500000}, {480, 250000}};
    const TempoMap tempo(tempoMap);
    CHECK(tempo.framesForTick(480, kSampleRate) == 12000);
    CHECK(tempo.framesForTick(560, kSampleRate) == 13000);
    // Duration conversions are relative to tick 0: 80 ticks = 2000 frames (not 1000).
    CHECK(tempo.framesForTick(80, kSampleRate) == 2000);

    const std::vector<float> ones(4000 * 2, 1.0f);
    RenderSnapshot snapshot = makeSnapshot({makeTrack()}, {}, tempoMap);
    snapshot.audioSources = {makeSource("s1", ones)};
    RenderAudioClip clip = makeClip(0, 480, 80);
    clip.sourceOffsetTicks = 2;  // 50 frames
    clip.fadeInTicks = 3;        // 75 frames
    clip.fadeOutTicks = 1;       // 25 frames
    snapshot.audioClips = {clip};
    Renderer renderer(snapshot);
    renderer.prepare({kSampleRate, kBlockSize});
    const std::uint64_t startFrame = tempo.framesForTick(480, kSampleRate);
    const std::uint64_t endFrame = tempo.framesForTick(560, kSampleRate);
    CHECK(renderer.totalFrames() == endFrame);
    const OfflineRenderResult result = renderOffline(snapshot, {kSampleRate, kBlockSize});
    CHECK(result.frameCount == endFrame);
    const std::uint64_t L = endFrame - startFrame;
    for (std::uint64_t s = startFrame - 2; s < endFrame + 2 && s < result.frameCount; ++s) {
        double expected = 0.0;
        if (s >= startFrame) {
            const std::uint64_t t = s - startFrame;
            const std::size_t srcPos = 50 + static_cast<std::size_t>(t);
            if (srcPos < 4000) {
                const double fadeIn = t >= 75 ? 1.0 : static_cast<double>(t) / 75.0;
                const double fadeOut = (L - 1 - t) >= 25 ? 1.0 : static_cast<double>(L - t) / 25.0;
                expected = fadeIn * fadeOut;
            }
        }
        checkClose(leftAt(result, s), expected, 1e-7);
    }
    // Sanity: the clip is audible in the middle of its window.
    checkClose(leftAt(result, startFrame + 300), 1.0, 1e-7);
}

TEST_CASE(audioClipLocateReplayAndBlockSizeAndDeterminism) {
    RenderSnapshot snapshot = makeMixedBuiltSnapshot();
    const OfflineRenderResult offline = renderOffline(snapshot, {kSampleRate, kBlockSize});
    CHECK(offline.frameCount > 10000);
    for (const std::size_t block : {std::size_t{32}, std::size_t{64}, std::size_t{512}}) {
        Renderer blockRenderer(snapshot);
        blockRenderer.prepare({kSampleRate, static_cast<int>(block)});
        checkEquals(drainRenderer(blockRenderer, block), offline.interleaved, "block size");
    }
    const OfflineRenderResult again = renderOffline(snapshot, {kSampleRate, kBlockSize});
    checkEquals(again.interleaved, offline.interleaved, "render twice");

    // Audio-only snapshot: locate past the first clip to where the looped clip is sounding.
    RenderSnapshot audioOnly = makeSnapshot({makeTrack()});
    audioOnly.audioSources = {makeSource("s1", kStereoPcm)};
    RenderAudioClip clip = makeClip(0, 0, 1);
    RenderAudioClip looped = makeClip(0, 1, 2);
    looped.loopEnabled = true;
    looped.loopTicks = 1;
    looped.fadeInTicks = 1;
    looped.fadeOutTicks = 1;
    audioOnly.audioClips = {clip, looped};
    const OfflineRenderResult audioOffline = renderOffline(audioOnly, {kSampleRate, kBlockSize});
    CHECK(audioOffline.frameCount == 75);
    Renderer renderer(audioOnly);
    renderer.prepare({kSampleRate, 128});
    for (const std::uint64_t target : {std::uint64_t{30}, std::uint64_t{25}, std::uint64_t{0}}) {
        renderer.locate(target);
        CHECK(renderer.positionFrames() == target);
        const std::vector<float> replay = drainRenderer(renderer, 128);
        checkEquals(replay, sliceOf(audioOffline.interleaved, static_cast<std::size_t>(target),
                                    audioOffline.frameCount - static_cast<std::size_t>(target)),
                    "audio locate replay");
    }
    // Past the end clamps to totalFrames.
    renderer.locate(1000);
    CHECK(renderer.positionFrames() == 75);
    CHECK(drainRenderer(renderer, 128).empty());

    // Mixed snapshot: locating inside the looped audio window clears earlier voices (no
    // chase) and replays the audio clips (stateless) plus any event at or after the locate
    // point; compare against the offline render of a snapshot that drops earlier events.
    const TempoMap mixedTempo(snapshot.tempoMap);
    for (const std::uint64_t target : {std::uint64_t{2600}, std::uint64_t{3600}}) {
        Renderer locateRenderer(snapshot);
        locateRenderer.prepare({kSampleRate, kBlockSize});
        locateRenderer.locate(target);
        const std::vector<float> replay = drainRenderer(locateRenderer, kBlockSize);
        // NoteOn/NoteOff before the locate point are not chased; control events are kept
        // because locate() restores each channel's CC7/CC11/CC64/bend state from the last
        // point strictly before the position (docs/data-models.md 12.5).
        RenderSnapshot expected = snapshot;
        expected.events.erase(
            std::remove_if(expected.events.begin(), expected.events.end(),
                           [&](const RenderEvent& event) {
                               const bool isNote = event.kind == RenderEventKind::NoteOn ||
                                                   event.kind == RenderEventKind::NoteOff;
                               return isNote &&
                                      mixedTempo.framesForTick(event.tick, kSampleRate) < target;
                           }),
            expected.events.end());
        const OfflineRenderResult expectedOffline =
            renderOffline(expected, {kSampleRate, kBlockSize});
        CHECK(replay.size() == (expectedOffline.frameCount - target) * 2);
        checkEquals(replay, sliceOf(expectedOffline.interleaved, static_cast<std::size_t>(target),
                                    expectedOffline.frameCount - static_cast<std::size_t>(target)),
                    "mixed locate replay");
    }
}

// --- Sampler voices (docs/decisions/0007 decision 5, 14.6, 14.7) -------------------------

TEST_CASE(samplerRootPitchPlaysSourceOneToOne) {
    // 14.7: pitch 60, velocity 127, 4-frame source, duration 4 ticks (100 frames). The voice
    // plays frames 0..3 then deactivates at position 4.0; totalFrames = NoteOff 100 + 0.
    const RenderSnapshot snapshot = singleSamplerNote(4, 60, 127);
    RenderSnapshot withSource = snapshot;
    withSource.audioSources = {makeSource("s3", kFourFramePcm)};
    Renderer renderer(withSource);
    renderer.prepare({kSampleRate, kBlockSize});
    CHECK(renderer.totalFrames() == 100);
    const OfflineRenderResult result = renderOffline(withSource, {kSampleRate, kBlockSize});
    CHECK(result.frameCount == 100);
    const double amplitude = samplerAmplitude(127);
    for (std::size_t frame = 0; frame < 4; ++frame) {
        checkClose(leftAt(result, frame), kFourFramePcm[frame * 2] * amplitude, 1e-6);
        checkClose(rightAt(result, frame), kFourFramePcm[frame * 2 + 1] * amplitude, 1e-6);
    }
    for (std::size_t frame = 4; frame < 100; ++frame) {
        CHECK(leftAt(result, frame) == 0.0);
        CHECK(rightAt(result, frame) == 0.0);
    }

    // Velocity scales the amplitude; track gain, pan and channel gain apply.
    RenderSnapshot scaled = singleSamplerNote(4, 60, 64, makeSamplerTrack(0, 0.5, 0.25));
    scaled.audioSources = {makeSource("s3", kStereoPcm)};
    const OfflineRenderResult scaledResult = renderOffline(scaled, {kSampleRate, kBlockSize});
    // Track gain 0.5, pan +0.25: balance law L = 0.75, R = 1.0.
    const double scale = samplerAmplitude(64) * 0.5;
    for (std::size_t frame = 0; frame < 4; ++frame) {
        checkClose(leftAt(scaledResult, frame), kStereoPcm[frame * 2] * scale * 0.75, 1e-6);
        checkClose(rightAt(scaledResult, frame), kStereoPcm[frame * 2 + 1] * scale, 1e-6);
    }
}

TEST_CASE(samplerOctaveUpStepsTwoAndInterpolates) {
    // Pitch 72: step 2.0 -> frame 0, frame 2, frame 4 (beyond 4-frame source -> deactivate).
    RenderSnapshot snapshot = singleSamplerNote(4, 72, 127);
    snapshot.audioSources = {makeSource("s3", kFourFramePcm)};
    const OfflineRenderResult result = renderOffline(snapshot, {kSampleRate, kBlockSize});
    const double amplitude = samplerAmplitude(127);
    checkClose(leftAt(result, 0), kFourFramePcm[0] * amplitude, 1e-6);
    checkClose(leftAt(result, 1), kFourFramePcm[4] * amplitude, 1e-6);
    checkClose(leftAt(result, 2), 0.0, 1e-12);
    CHECK(leftAt(result, 3) == 0.0);

    // Non-integer step exercises interpolation: pitch 62 -> step 2^(2/12) = 1.122462...
    RenderSnapshot interpolated = singleSamplerNote(4, 62, 127);
    interpolated.audioSources = {makeSource("s3", kStereoPcm)};
    const OfflineRenderResult interp = renderOffline(interpolated, {kSampleRate, kBlockSize});
    const double step = samplerStep(62);
    CHECK(step > 1.12 && step < 1.13);
    for (std::size_t frame = 0; frame < 4; ++frame) {
        const double position = static_cast<double>(frame) * step;
        if (position < 4.0) {
            double left = 0.0;
            double right = 0.0;
            sampleAt(kStereoPcm, position, left, right);
            checkClose(leftAt(interp, frame), left * amplitude, 1e-6);
            checkClose(rightAt(interp, frame), right * amplitude, 1e-6);
        } else {
            CHECK(leftAt(interp, frame) == 0.0);
        }
    }
    // Position at frame 3 is 3.367 < 4: the last source frame is still interpolated between
    // frames 3 and 4 (clamped to frame 3, j = min(i + 1, frameCount - 1)).
    CHECK(3.0 * step < 4.0);
    checkClose(leftAt(interp, 3), kStereoPcm[3 * 2] * amplitude, 1e-6);
}

TEST_CASE(samplerOctaveDownHalfStepUsesInterpolation) {
    // Pitch 48: step 0.5 -> positions 0, 0.5, 1.0, 1.5, ...; frame 1 is frac 0.5 between
    // source frames 0 and 1.
    RenderSnapshot snapshot = singleSamplerNote(1, 48, 127);  // NoteOff at frame 25
    snapshot.audioSources = {makeSource("s3", kStereoPcm)};
    const OfflineRenderResult result = renderOffline(snapshot, {kSampleRate, kBlockSize});
    CHECK(result.frameCount == 25);
    const double amplitude = samplerAmplitude(127);
    for (std::size_t frame = 0; frame < 8; ++frame) {
        const double position = static_cast<double>(frame) * 0.5;
        double left = 0.0;
        double right = 0.0;
        sampleAt(kStereoPcm, position, left, right);
        checkClose(leftAt(result, frame), left * amplitude, 1e-6);
        checkClose(rightAt(result, frame), right * amplitude, 1e-6);
    }
    double left1 = 0.0;
    double right1 = 0.0;
    sampleAt(kStereoPcm, 0.5, left1, right1);
    checkClose(leftAt(result, 1), left1 * amplitude, 1e-6);
    checkClose(rightAt(result, 1), right1 * amplitude, 1e-6);
    checkClose(left1, (kStereoPcm[0] + kStereoPcm[2]) / 2.0, 1e-6);
    checkClose(right1, (kStereoPcm[1] + kStereoPcm[3]) / 2.0, 1e-6);
    // Position 4.0 at frame 8 -> past frameCount 4 -> deactivated.
    CHECK(leftAt(result, 8) == 0.0);
}

TEST_CASE(samplerPitch61MatchesSpecNumbers) {
    // 14.7: pitch 61, step 2^(1/12) = 1.059463. s = 1 -> position 1.059463, i = 1,
    // frac 0.059463, left = 0.5 + (-0.5 - 0.5) * 0.059463 = 0.440537.
    RenderSnapshot snapshot = singleSamplerNote(4, 61, 127);
    snapshot.audioSources = {makeSource("s3", kFourFramePcm)};
    const OfflineRenderResult result = renderOffline(snapshot, {kSampleRate, kBlockSize});
    const double amplitude = samplerAmplitude(127);
    const double step = std::exp2(1.0 / 12.0);
    checkClose(step, 1.059463, 1e-6);
    checkClose(leftAt(result, 0), 1.0 * amplitude, 1e-6);
    const double frac = step - 1.0;
    const double expectedOne = 0.5 + (-0.5 - 0.5) * frac;
    checkClose(expectedOne, 0.440537, 1e-6);
    checkClose(leftAt(result, 1), expectedOne * amplitude, 1e-6);
    checkClose(rightAt(result, 1), expectedOne * amplitude, 1e-6);
}

TEST_CASE(samplerPitchBendChangesAdvance) {
    // Bend to the maximum 16383 applies from the bend's sample: position advances by
    // step * bendRatio instead of step. Bend at tick 0 -> frame 0.
    std::vector<float> values;
    for (std::size_t i = 0; i < 200; ++i) {
        values.push_back(static_cast<float>(i) * 0.01f);
        values.push_back(static_cast<float>(i) * 0.01f);
    }
    RenderSnapshot snapshot = singleSamplerNote(1, 60, 127);
    snapshot.audioSources = {makeSource("s3", values)};
    snapshot.events.push_back(bendEvent(0, 0, 0, 16383));
    const OfflineRenderResult result = renderOffline(snapshot, {kSampleRate, kBlockSize});
    const double amplitude = samplerAmplitude(127);
    const double ratio = bendRatio(16383);
    CHECK(ratio > 1.12);
    double position = 0.0;
    for (std::size_t frame = 0; frame < 25; ++frame) {
        double left = 0.0;
        double right = 0.0;
        sampleAt(values, position, left, right);
        checkClose(leftAt(result, frame), left * amplitude, 1e-6);
        checkClose(rightAt(result, frame), right * amplitude, 1e-6);
        position += samplerStep(60) * ratio;
    }
    // Without the bend the frame-10 value would be 10 * 0.01 * amplitude; the bend makes
    // the advance faster (position ~ 11.23 at frame 10).
    CHECK(leftAt(result, 10) > 10.0 * 0.01 * amplitude);

    // Center bend (8192) is a no-op; down bend slows the advance.
    RenderSnapshot center = singleSamplerNote(1, 60, 127);
    center.audioSources = {makeSource("s3", values)};
    center.events.push_back(bendEvent(0, 0, 0, 8192));
    const OfflineRenderResult centerResult = renderOffline(center, {kSampleRate, kBlockSize});
    RenderSnapshot plain = singleSamplerNote(1, 60, 127);
    plain.audioSources = {makeSource("s3", values)};
    const OfflineRenderResult plainResult = renderOffline(plain, {kSampleRate, kBlockSize});
    checkEquals(centerResult.interleaved, plainResult.interleaved, "center bend");

    RenderSnapshot down = singleSamplerNote(1, 60, 127);
    down.audioSources = {makeSource("s3", values)};
    down.events.push_back(bendEvent(0, 0, 0, 0));
    const OfflineRenderResult downResult = renderOffline(down, {kSampleRate, kBlockSize});
    double downPosition = 0.0;
    for (std::size_t frame = 0; frame < 25; ++frame) {
        double left = 0.0;
        double right = 0.0;
        sampleAt(values, downPosition, left, right);
        checkClose(leftAt(downResult, frame), left * amplitude, 1e-6);
        downPosition += samplerStep(60) * bendRatio(0);
    }
    CHECK(leftAt(downResult, 10) < 10.0 * 0.01 * amplitude);
}

TEST_CASE(samplerNoteOffDeactivatesImmediately) {
    // Long enough source: without NoteOff the voice keeps playing; NoteOff at tick 1
    // (frame 25) silences frame 25 onwards; totalFrames = 25 + 0 release.
    std::vector<float> values(1000 * 2, 0.8f);
    RenderSnapshot snapshot = singleSamplerNote(1, 60, 127);
    snapshot.audioSources = {makeSource("s3", values)};
    Renderer renderer(snapshot);
    renderer.prepare({kSampleRate, kBlockSize});
    CHECK(renderer.totalFrames() == 25);
    const OfflineRenderResult result = renderOffline(snapshot, {kSampleRate, kBlockSize});
    CHECK(result.frameCount == 25);
    for (std::size_t frame = 0; frame < 25; ++frame) {
        checkClose(leftAt(result, frame), 0.8 * samplerAmplitude(127), 1e-6);
    }

    // NoteOff a few samples after NoteOn: voice fades out with zero release tail even if the
    // hand-built track carries a preset with a long release.
    RenderSnapshot shortNote = singleSamplerNote(1, 60, 127,
                                                 makeSamplerTrack(0, 1.0, 0.0, true, kDefaultPreset));
    shortNote.audioSources = {makeSource("s3", values)};
    shortNote.events = {noteEvent(0, RenderEventKind::NoteOn, 0, 60, 127, 1),
                        noteEvent(1, RenderEventKind::NoteOff, 0, 60, 127, 1)};
    Renderer shortRenderer(shortNote);
    shortRenderer.prepare({kSampleRate, kBlockSize});
    CHECK(shortRenderer.totalFrames() == 25);
    const OfflineRenderResult shortResult = renderOffline(shortNote, {kSampleRate, kBlockSize});
    for (std::size_t frame = 0; frame < 25; ++frame) {
        checkClose(leftAt(shortResult, frame), 0.8 * samplerAmplitude(127), 1e-6);
    }
}

TEST_CASE(samplerNoEnvelopeAndNoFilter) {
    // Preset ADSR + low-pass are ignored: two sampler snapshots differing only by preset
    // render byte-identically, and the output matches the bare source samples.
    std::vector<float> values(2000 * 2, 0.75f);
    RenderSnapshot flat = singleSamplerNote(40, 60, 100, makeSamplerTrack(0, 1.0, 0.0, true,
                                                                          kFlatPreset));
    RenderSnapshot shaped = singleSamplerNote(
        40, 60, 100, makeSamplerTrack(0, 1.0, 0.0, true, SynthPreset{Waveform::Square, 0.01,
                                                                      0.0, 0.2, 0.05, 500.0}));
    flat.audioSources = {makeSource("s3", values)};
    shaped.audioSources = {makeSource("s3", values)};
    const OfflineRenderResult flatResult = renderOffline(flat, {kSampleRate, kBlockSize});
    const OfflineRenderResult shapedResult = renderOffline(shaped, {kSampleRate, kBlockSize});
    CHECK(shapedResult.frameCount == flatResult.frameCount);
    checkEquals(shapedResult.interleaved, flatResult.interleaved, "preset ignored");
    // No attack ramp: frame 0 is already the full sample.
    checkClose(leftAt(flatResult, 0), 0.75 * samplerAmplitude(100), 1e-6);
    CHECK(shapedResult.frameCount == 1000);
}

TEST_CASE(samplerPedalSustainsAndLiftDeactivates) {
    std::vector<float> values(1000 * 2, 0.8f);
    // Pedal down at frame 25, NoteOff at frame 50, lift at frame 100: the NoteOff is held
    // by the pedal until the lift, which deactivates the voice instantly. totalFrames is
    // the lift sample (100) + 0 release.
    RenderSnapshot snapshot = singleSamplerNote(2, 60, 127);
    snapshot.audioSources = {makeSource("s3", values)};
    snapshot.events.push_back(controlEvent(1, 0, 0, 64, 127));  // down at frame 25
    snapshot.events.push_back(controlEvent(4, 0, 0, 64, 0));    // lift at frame 100
    Renderer renderer(snapshot);
    renderer.prepare({kSampleRate, kBlockSize});
    CHECK(renderer.totalFrames() == 100);
    const OfflineRenderResult result = renderOffline(snapshot, {kSampleRate, kBlockSize});
    CHECK(result.frameCount == 100);
    for (std::size_t frame = 0; frame < 100; ++frame) {
        checkClose(leftAt(result, frame), 0.8 * samplerAmplitude(127), 1e-6);
    }

    // Lift before the NoteOff: nothing is sustained, the voice deactivates at the NoteOff
    // (frame 100) as usual.
    RenderSnapshot liftedEarly = singleSamplerNote(4, 60, 127);
    liftedEarly.audioSources = {makeSource("s3", values)};
    liftedEarly.events.push_back(controlEvent(1, 0, 0, 64, 127));
    liftedEarly.events.push_back(controlEvent(2, 0, 0, 64, 0));
    Renderer earlyRenderer(liftedEarly);
    earlyRenderer.prepare({kSampleRate, kBlockSize});
    CHECK(earlyRenderer.totalFrames() == 100);
    const OfflineRenderResult earlyResult = renderOffline(liftedEarly, {kSampleRate, kBlockSize});
    CHECK(earlyResult.frameCount == 100);
    for (std::size_t frame = 0; frame < 100; ++frame) {
        checkClose(leftAt(earlyResult, frame), 0.8 * samplerAmplitude(127), 1e-6);
    }

    // Pedal never lifted: the fallback lift at the last NoteOff (frame 100) deactivates the
    // voice there; totalFrames = 100 + 0.
    RenderSnapshot stuck = snapshot;
    stuck.events = {noteEvent(0, RenderEventKind::NoteOn, 0, 60, 127, 1),
                    noteEvent(4, RenderEventKind::NoteOff, 0, 60, 127, 1),
                    controlEvent(0, 0, 0, 64, 127)};
    Renderer stuckRenderer(stuck);
    stuckRenderer.prepare({kSampleRate, kBlockSize});
    CHECK(stuckRenderer.totalFrames() == 100);
    const OfflineRenderResult stuckResult = renderOffline(stuck, {kSampleRate, kBlockSize});
    for (std::size_t frame = 0; frame < 100; ++frame) {
        checkClose(leftAt(stuckResult, frame), 0.8 * samplerAmplitude(127), 1e-6);
    }
}

TEST_CASE(samplerChannelGainSmoothingApplies) {
    // CC7 = 64 at tick 0 (frame 0): the sampler voice is scaled by the smoothed channel gain.
    std::vector<float> values(1000 * 2, 1.0f);
    RenderSnapshot snapshot = singleSamplerNote(1, 60, 127);
    snapshot.audioSources = {makeSource("s3", values)};
    snapshot.events.push_back(controlEvent(0, 0, 0, 7, 64));
    snapshot.events.push_back(controlEvent(0, 0, 0, 11, 100));
    const OfflineRenderResult result = renderOffline(snapshot, {kSampleRate, kBlockSize});
    const double target = (64.0 / 127.0) * (100.0 / 127.0);
    const double amplitude = samplerAmplitude(127);
    for (std::size_t frame = 0; frame < 25; ++frame) {
        checkClose(leftAt(result, frame), amplitude * gainAfter(1.0, target, frame + 1, kSampleRate),
                   1e-6);
    }

    // Frames before the event keep the pre-event gain; the event sample takes one step.
    RenderSnapshot later = singleSamplerNote(2, 60, 127);
    later.audioSources = {makeSource("s3", values)};
    later.events.push_back(controlEvent(1, 0, 0, 7, 0));  // CC7 = 0 at frame 25
    const OfflineRenderResult laterResult = renderOffline(later, {kSampleRate, kBlockSize});
    for (std::size_t frame = 0; frame < 25; ++frame) {
        checkClose(leftAt(laterResult, frame), amplitude, 1e-6);
    }
    checkClose(leftAt(laterResult, 25), amplitude * gainAfter(1.0, 0.0, 1, kSampleRate), 1e-6);
    checkClose(leftAt(laterResult, 40), amplitude * gainAfter(1.0, 0.0, 16, kSampleRate), 1e-6);
}

TEST_CASE(samplerSharesVoicePoolWithSynth) {
    // 32 synth + 32 sampler notes fill the pool; the 65th note is ignored.
    std::vector<float> values(1000 * 2, 0.5f);
    std::vector<RenderTrack> tracks = {makeTrack(), makeSamplerTrack(0)};
    std::vector<RenderEvent> events;
    for (int i = 0; i < 32; ++i) {
        events.push_back(noteEvent(0, RenderEventKind::NoteOn, 0, 60 + i, 100,
                                   static_cast<std::uint32_t>(i + 1)));
        events.push_back(noteEvent(960, RenderEventKind::NoteOff, 0, 60 + i, 100,
                                   static_cast<std::uint32_t>(i + 1)));
    }
    for (int i = 0; i < 33; ++i) {
        events.push_back(noteEvent(0, RenderEventKind::NoteOn, 1, 60 + i, 100,
                                   static_cast<std::uint32_t>(33 + i)));
        events.push_back(noteEvent(960, RenderEventKind::NoteOff, 1, 60 + i, 100,
                                   static_cast<std::uint32_t>(33 + i)));
    }
    RenderSnapshot snapshot = makeSnapshot(tracks, events);
    snapshot.audioSources = {makeSource("s3", values)};
    Renderer renderer(snapshot);
    renderer.prepare({kSampleRate, kBlockSize});
    std::vector<float> block(kBlockSize * 2);
    CHECK(renderer.renderBlock(std::span<float>(block), kBlockSize) == kBlockSize);
    CHECK(renderer.ignoredNoteOns() == 1);

    // Sampler voices free instantly on NoteOff (flat preset = no release): a NoteOn at the
    // same sample as the NoteOffs finds the freed slots.
    std::vector<RenderEvent> reuse;
    for (int i = 0; i < 64; ++i) {
        reuse.push_back(noteEvent(0, RenderEventKind::NoteOn, 0, 60 + i, 100,
                                  static_cast<std::uint32_t>(i + 1)));
        reuse.push_back(noteEvent(240, RenderEventKind::NoteOff, 0, 60 + i, 100,
                                  static_cast<std::uint32_t>(i + 1)));
    }
    for (int i = 0; i < 64; ++i) {
        reuse.push_back(noteEvent(240, RenderEventKind::NoteOn, 1, 60 + i, 100,
                                  static_cast<std::uint32_t>(65 + i)));
        reuse.push_back(noteEvent(480, RenderEventKind::NoteOff, 1, 60 + i, 100,
                                  static_cast<std::uint32_t>(65 + i)));
    }
    RenderSnapshot reuseSnapshot = makeSnapshot(tracks, reuse);
    reuseSnapshot.audioSources = {makeSource("s3", values)};
    Renderer reuseRenderer(reuseSnapshot);
    reuseRenderer.prepare({kSampleRate, kBlockSize});
    while (reuseRenderer.renderBlock(std::span<float>(block), kBlockSize) > 0) {
    }
    CHECK(reuseRenderer.ignoredNoteOns() == 0);
}

TEST_CASE(samplerEmptySourceAndTotalFrames) {
    // Zero-frame source: NoteOn starts then deactivates on the first sample; output silent.
    RenderSnapshot empty = singleSamplerNote(4, 60, 127);
    empty.audioSources = {makeSource("s3", {})};
    Renderer renderer(empty);
    renderer.prepare({kSampleRate, kBlockSize});
    CHECK(renderer.totalFrames() == 100);
    const OfflineRenderResult result = renderOffline(empty, {kSampleRate, kBlockSize});
    CHECK(result.frameCount == 100);
    CHECK(allZero(result.interleaved));

    // totalFrames: NoteOff sample + 0 release, even with a release-heavy preset.
    std::vector<float> values(4000 * 2, 0.5f);
    RenderSnapshot longNote = singleSamplerNote(40, 60, 100, makeSamplerTrack(0, 1.0, 0.0, true,
                                                                               kDefaultPreset));
    longNote.audioSources = {makeSource("s3", values)};
    Renderer longRenderer(longNote);
    longRenderer.prepare({kSampleRate, kBlockSize});
    CHECK(longRenderer.totalFrames() == 1000);

    // An audio clip extends the sampler project's totalFrames.
    longNote.audioClips = {makeClip(0, 0, 80)};  // 2000 frames
    Renderer extended(longNote);
    extended.prepare({kSampleRate, kBlockSize});
    CHECK(extended.totalFrames() == 2000);
}

TEST_CASE(samplerLocateBlockSizeAndDeterminism) {
    std::vector<float> values;
    for (int i = 0; i < 300; ++i) {
        values.push_back(static_cast<float>(i) * 0.003f);
        values.push_back(-static_cast<float>(i) * 0.002f);
    }
    RenderSnapshot snapshot = makeSnapshot(
        {makeSamplerTrack(0)},
        {noteEvent(0, RenderEventKind::NoteOn, 0, 67, 110, 1),
         noteEvent(200, RenderEventKind::NoteOff, 0, 67, 110, 1),
         noteEvent(200, RenderEventKind::NoteOn, 0, 55, 90, 2),
         noteEvent(700, RenderEventKind::NoteOff, 0, 55, 90, 2)},
        {{0, 500000}, {100, 300000}});
    snapshot.audioSources = {makeSource("s3", values)};
    const OfflineRenderResult offline = renderOffline(snapshot, {kSampleRate, kBlockSize});
    for (const int blockSize : {32, 64, 512}) {
        Renderer renderer(snapshot);
        renderer.prepare({kSampleRate, blockSize});
        checkEquals(drainRenderer(renderer, static_cast<std::size_t>(blockSize)),
                    offline.interleaved, "sampler block size");
    }
    const OfflineRenderResult again = renderOffline(snapshot, {kSampleRate, kBlockSize});
    checkEquals(again.interleaved, offline.interleaved, "sampler deterministic");

    // Locating at the second NoteOn's frame (tick 200) replays that note exactly.
    Renderer renderer(snapshot);
    renderer.prepare({kSampleRate, kBlockSize});
    const std::uint64_t secondOn = renderer.frameForTick(200);
    renderer.locate(secondOn);
    const std::vector<float> replay = drainRenderer(renderer, kBlockSize);
    checkEquals(replay,
                sliceOf(offline.interleaved, static_cast<std::size_t>(secondOn),
                        offline.frameCount - static_cast<std::size_t>(secondOn)),
                "sampler locate replay");
}

// --- Mixing order and v0.7 parity ---------------------------------------------------------

TEST_CASE(mixOrderSynthSamplerAudioClipOnSameAndAcrossTracks) {
    // Track 0: flat synth voice on channel 0 (CC7 = 64 at tick 0) + an audio clip that
    // must ignore the channel gain. Track 1: sampler. Track 2: audio clip.
    const std::vector<float> samplerPcm{0.25f, -0.5f, 0.75f, 0.125f, -0.25f, 0.5f, 0.1f, 0.2f};
    RenderSnapshot snapshot = makeSnapshot(
        {makeTrack(1.0, 0.0), makeSamplerTrack(1, 1.0, -1.0), makeTrack(0.5, 1.0)},
        {noteEvent(0, RenderEventKind::NoteOn, 0, 69, 127, 1),
         noteEvent(1, RenderEventKind::NoteOff, 0, 69, 127, 1),
         controlEvent(0, 0, 0, 7, 64),
         noteEvent(0, RenderEventKind::NoteOn, 1, 60, 100, 2),
         noteEvent(1, RenderEventKind::NoteOff, 1, 60, 100, 2)});
    snapshot.audioSources = {makeSource("s1", kStereoPcm), makeSource("s2", samplerPcm)};
    snapshot.audioClips = {makeClip(0, 0, 1, 0), makeClip(2, 0, 1, 0)};
    const OfflineRenderResult result = renderOffline(snapshot, {kSampleRate, kBlockSize});
    CHECK(result.frameCount == 25);

    const double target = 64.0 / 127.0;
    const double phaseInc = 2.0 * 3.14159265358979323846 * 440.0 * std::exp2(0.0 / 12.0) /
                            static_cast<double>(kSampleRate);
    for (std::size_t frame = 0; frame < 25; ++frame) {
        const double channelGain = gainAfter(1.0, target, frame + 1, kSampleRate);
        double left = 0.0;
        double right = 0.0;
        if (frame < 25) {
            // Track 0 synth voice (phase 0 at frame 0 -> silent there).
            left += std::sin(static_cast<double>(frame) * phaseInc) * 0.1 * channelGain;
            right += std::sin(static_cast<double>(frame) * phaseInc) * 0.1 * channelGain;
            // Track 1 sampler voice, pan -1 (left only), channel gain applies.
            if (frame < 4) {
                left += samplerPcm[frame * 2] * samplerAmplitude(100) * channelGain;
            }
            // Track 0 audio clip, unaffected by channel gain.
            if (frame < 4) {
                left += kStereoPcm[frame * 2];
                right += kStereoPcm[frame * 2 + 1];
            }
            // Track 2 audio clip: track gain 0.5, pan +1 (right only, balance 1.0).
            if (frame < 4) {
                right += kStereoPcm[frame * 2 + 1] * 0.5;
            }
        }
        checkClose(leftAt(result, frame), left, 1e-6, "left");
        checkClose(rightAt(result, frame), right, 1e-6, "right");
    }

    // Output is not clamped: the clip gain pushes values above 1.0.
    RenderSnapshot loud = makeSnapshot({makeTrack()});
    loud.audioSources = {makeSource("s1", kStereoPcm)};
    RenderAudioClip boost = makeClip(0, 0, 1);
    boost.gain = 4.0;
    loud.audioClips = {boost};
    const OfflineRenderResult loudResult = renderOffline(loud, {kSampleRate, kBlockSize});
    checkClose(leftAt(loudResult, 3), 7.0 * 4.0, 1e-6);
    checkClose(rightAt(loudResult, 3), 8.0 * 4.0, 1e-6);
}

TEST_CASE(nonAudioProjectOutputMatchesV07Behavior) {
    // docs/requirements.md v0.8 FR-6: a project without any audio keeps the v0.7.0 output
    // byte for byte. The expected values are computed from the v0.7.0 worked example.
    Project project = makeCoreTrackProject();
    Track track = makeCoreTrack("t1", "Track");
    Clip clip;
    clip.id = "c2";
    clip.startTick = 0;
    clip.lengthTicks = 960;
    clip.notes = {Note{"n3", 60, 100, 0, 0, 480}};
    track.clips = {clip};
    project.tracks = {track};
    const RenderSnapshot snapshot = buildRenderSnapshot(project);
    CHECK(snapshot.audioSources.empty());
    CHECK(snapshot.audioClips.empty());
    CHECK(snapshot.tracks[0].samplerSourceIndex == -1);
    const OfflineRenderResult result = renderOffline(snapshot, {kSampleRate, kBlockSize});
    CHECK(result.frameCount == 14400);
    const double amplitude = 100.0 / 127.0 * 0.1;
    const double phaseInc = 2.0 * 3.14159265358979323846 * 440.0 * std::exp2(-9.0 / 12.0) /
                            static_cast<double>(kSampleRate);
    const auto envelope = [](std::size_t frame) {
        if (frame < 240) return static_cast<double>(frame) / 240.0;
        if (frame < 4080) return 1.0 - 0.3 * static_cast<double>(frame - 240) / 3840.0;
        if (frame < 12000) return 0.7;
        return 0.7 * (2400.0 - static_cast<double>(frame - 12000)) / 2400.0;
    };
    for (std::size_t frame = 0; frame < 14400; ++frame) {
        const double expected =
            std::sin(static_cast<double>(frame) * phaseInc) * amplitude * envelope(frame);
        checkClose(leftAt(result, frame), expected, 1e-7);
        CHECK(leftAt(result, frame) == rightAt(result, frame));
    }
}

// --- prepare validation ------------------------------------------------------------------

TEST_CASE(prepareRejectsEachInvalidAudioFieldWithExactMessage) {
    const auto messageFor = [](const RenderSnapshot& snapshot, int sampleRate = kSampleRate) {
        Renderer renderer(snapshot);
        return invalidMessage([&] { renderer.prepare({sampleRate, kBlockSize}); });
    };
    const auto baseSnapshot = [](std::vector<RenderAudioSource> sources, RenderAudioClip clip) {
        RenderSnapshot snapshot = makeSnapshot({makeTrack(), makeTrack()});
        snapshot.audioSources = std::move(sources);
        snapshot.audioClips = {clip};
        return snapshot;
    };
    const RenderAudioClip good = makeClip(0, 0, 1);

    // Valid baseline prepares.
    {
        RenderSnapshot snapshot = baseSnapshot({makeSource("s3", kFourFramePcm)}, good);
        Renderer renderer(snapshot);
        CHECK(!throwsInvalidArgument([&] { renderer.prepare({kSampleRate, kBlockSize}); }));
    }

    {
        RenderSnapshot snapshot = baseSnapshot({makeSource("s3", kFourFramePcm)}, good);
        snapshot.audioClips[0].trackIndex = 2;  // tracks.size() == 2
        CHECK(messageFor(snapshot) == "RenderSnapshot: audio clip track index out of range");
    }
    {
        RenderSnapshot snapshot = baseSnapshot({makeSource("s3", kFourFramePcm)}, good);
        snapshot.audioClips[0].sourceIndex = 1;  // audioSources.size() == 1
        CHECK(messageFor(snapshot) == "RenderSnapshot: audio clip source index out of range");
    }
    {
        RenderSnapshot snapshot =
            baseSnapshot({makeSource("s3", kFourFramePcm, 44100)}, good);
        CHECK(messageFor(snapshot) ==
              "RenderSnapshot: audio source 's3' sample rate must match the render sample rate");
    }
    {
        // Source matches a non-48k render config: valid at 44100, rejected at 48000.
        RenderSnapshot snapshot =
            baseSnapshot({makeSource("s3", kFourFramePcm, 44100)}, good);
        Renderer renderer(snapshot);
        CHECK(!throwsInvalidArgument([&] { renderer.prepare({44100, kBlockSize}); }));
    }
    {
        RenderSnapshot snapshot = baseSnapshot({makeSource("s3", kFourFramePcm)}, good);
        snapshot.audioSources[0].interleaved = nullptr;
        CHECK(messageFor(snapshot) == "RenderSnapshot: audio source 's3' data size mismatch");
    }
    {
        RenderSnapshot snapshot = baseSnapshot({makeSource("s3", kFourFramePcm)}, good);
        snapshot.audioSources[0].interleaved = pcm(std::vector<float>(7, 0.0f));
        CHECK(messageFor(snapshot) == "RenderSnapshot: audio source 's3' data size mismatch");
    }
    {
        RenderSnapshot snapshot = baseSnapshot({makeSource("s3", kFourFramePcm)}, good);
        snapshot.audioSources[0].interleaved = pcm({});
        CHECK(messageFor(snapshot) == "RenderSnapshot: audio source 's3' data size mismatch");
    }
    {
        // frameCount larger than the buffer (overflow guard: 2 * frameCount would wrap).
        RenderSnapshot snapshot = baseSnapshot({makeSource("s3", kFourFramePcm)}, good);
        snapshot.audioSources[0].frameCount = std::numeric_limits<std::size_t>::max();
        CHECK(messageFor(snapshot) == "RenderSnapshot: audio source 's3' data size mismatch");
    }
    for (const auto& mutate : {0, 1, 2, 3, 4, 5}) {
        RenderSnapshot snapshot = baseSnapshot({makeSource("s3", kFourFramePcm)}, good);
        RenderAudioClip& clip = snapshot.audioClips[0];
        if (mutate == 0) clip.startTick = -1;
        if (mutate == 1) clip.lengthTicks = -1;
        if (mutate == 2) clip.sourceOffsetTicks = -1;
        if (mutate == 3) clip.fadeInTicks = -1;
        if (mutate == 4) clip.fadeOutTicks = -1;
        if (mutate == 5) clip.loopTicks = -1;
        CHECK(messageFor(snapshot) == "RenderSnapshot: audio clip field out of range");
    }
    {
        // startTick + lengthTicks overflows int64.
        RenderSnapshot snapshot = baseSnapshot({makeSource("s3", kFourFramePcm)}, good);
        snapshot.audioClips[0].startTick = std::numeric_limits<Tick>::max();
        snapshot.audioClips[0].lengthTicks = 1;
        CHECK(messageFor(snapshot) == "RenderSnapshot: audio clip field out of range");
    }
    {
        RenderSnapshot snapshot = baseSnapshot({makeSource("s3", kFourFramePcm)}, good);
        snapshot.audioClips[0].gain = -0.1;
        CHECK(messageFor(snapshot) == "RenderSnapshot: audio clip gain out of range");
    }
    {
        RenderSnapshot snapshot = baseSnapshot({makeSource("s3", kFourFramePcm)}, good);
        snapshot.audioClips[0].gain = std::numeric_limits<double>::quiet_NaN();
        CHECK(messageFor(snapshot) == "RenderSnapshot: audio clip gain out of range");
    }
    {
        RenderSnapshot snapshot = baseSnapshot({makeSource("s3", kFourFramePcm)}, good);
        snapshot.audioClips[0].gain = std::numeric_limits<double>::infinity();
        CHECK(messageFor(snapshot) == "RenderSnapshot: audio clip gain out of range");
    }
    {
        // Boundary values are accepted: gain 0 and loopEnabled with loopTicks 0.
        RenderSnapshot snapshot = baseSnapshot({makeSource("s3", kFourFramePcm)}, good);
        snapshot.audioClips[0].gain = 0.0;
        snapshot.audioClips[0].loopEnabled = true;
        snapshot.audioClips[0].loopTicks = 0;
        Renderer renderer(snapshot);
        CHECK(!throwsInvalidArgument([&] { renderer.prepare({kSampleRate, kBlockSize}); }));
    }

    // Sampler source index validation.
    {
        RenderSnapshot snapshot = makeSnapshot({makeSamplerTrack(1)});
        snapshot.audioSources = {makeSource("s3", kFourFramePcm)};
        CHECK(messageFor(snapshot) == "RenderSnapshot: sampler source index out of range");
    }
    {
        RenderSnapshot snapshot = makeSnapshot({makeSamplerTrack(-2)});
        snapshot.audioSources = {makeSource("s3", kFourFramePcm)};
        CHECK(messageFor(snapshot) == "RenderSnapshot: sampler source index out of range");
    }
    {
        RenderSnapshot snapshot = makeSnapshot({makeSamplerTrack(0)});
        snapshot.audioSources = {makeSource("s3", kFourFramePcm, 44100)};
        CHECK(messageFor(snapshot) ==
              "RenderSnapshot: audio source 's3' sample rate must match the render sample rate");
    }
    {
        RenderSnapshot snapshot = makeSnapshot({makeSamplerTrack(0)});
        snapshot.audioSources = {makeSource("s3", kFourFramePcm)};
        snapshot.audioSources[0].interleaved = pcm(std::vector<float>(3, 0.0f));
        CHECK(messageFor(snapshot) == "RenderSnapshot: audio source 's3' data size mismatch");
    }

    // Unreferenced sources are not validated: a bad source with no clip/sampler pointing at
    // it passes prepare().
    {
        RenderSnapshot snapshot = baseSnapshot({makeSource("s1", kFourFramePcm),
                                                makeSource("bad", std::vector<float>{1.0f}, 22050)},
                                               makeClip(0, 0, 1, 0));
        Renderer renderer(snapshot);
        CHECK(!throwsInvalidArgument([&] { renderer.prepare({kSampleRate, kBlockSize}); }));
    }
}

TEST_CASE(prepareAudioFailureKeepsPriorPreparedState) {
    // The renderer keeps a reference to the snapshot, so mutating it after a successful
    // prepare exercises a failing prepare() on an already-prepared renderer.
    RenderSnapshot snapshot = makeSnapshot({makeTrack()});
    snapshot.audioSources = {makeSource("s3", kFourFramePcm)};
    snapshot.audioClips = {makeClip(0, 0, 4)};  // frames 0..99
    snapshot.events = {noteEvent(0, RenderEventKind::NoteOn, 0, 60, 127, 1),
                       noteEvent(2, RenderEventKind::NoteOff, 0, 60, 127, 1)};  // 50 frames
    Renderer renderer(snapshot);
    renderer.prepare({kSampleRate, kBlockSize});
    CHECK(renderer.totalFrames() == 100);
    const OfflineRenderResult reference = renderOffline(snapshot, {kSampleRate, kBlockSize});
    CHECK(reference.frameCount == 100);
    std::vector<float> block(32 * 2);
    CHECK(renderer.renderBlock(std::span<float>(block), 32) == 32);
    CHECK(renderer.positionFrames() == 32);
    const std::uint64_t tickFrameBefore = renderer.frameForTick(480);

    // Corrupt the snapshot after prepare: the gain is invalid.
    snapshot.audioClips[0].gain = -1.0;
    CHECK(throwsInvalidArgument([&] { renderer.prepare({kSampleRate, kBlockSize}); }));
    CHECK(renderer.positionFrames() == 32);
    CHECK(renderer.totalFrames() == 100);
    CHECK(renderer.frameForTick(480) == tickFrameBefore);
    const std::vector<float> rest = drainRenderer(renderer, 512);
    checkEquals(rest, sliceOf(reference.interleaved, 32, 68), "preserved audio state");

    // A failing sampler source change keeps the previously prepared audio clip and
    // sampler source alive: the old clip table and buffer pointer still render.
    RenderSnapshot mixed = makeSnapshot({makeTrack(), makeSamplerTrack(0)},
                                        {noteEvent(0, RenderEventKind::NoteOn, 1, 60, 127, 1),
                                         noteEvent(2, RenderEventKind::NoteOff, 1, 60, 127, 1)});
    mixed.audioSources = {makeSource("s3", kFourFramePcm)};
    mixed.audioClips = {makeClip(0, 0, 4)};
    Renderer mixedRenderer(mixed);
    mixedRenderer.prepare({kSampleRate, kBlockSize});
    const OfflineRenderResult mixedReference = renderOffline(mixed, {kSampleRate, kBlockSize});
    mixedRenderer.locate(40);
    mixed.audioSources[0].sampleRate = 44100;
    CHECK(throwsInvalidArgument([&] { mixedRenderer.prepare({kSampleRate, kBlockSize}); }));
    CHECK(mixedRenderer.positionFrames() == 40);
    checkEquals(drainRenderer(mixedRenderer, 512),
                sliceOf(mixedReference.interleaved, 40, mixedReference.frameCount - 40),
                "preserved mixed state");
}

// --- PlaybackSession streaming equals offline ---------------------------------------------

TEST_CASE(playbackSessionStreamsAudioIdenticalToOffline) {
    const RenderSnapshot snapshot = makeMixedBuiltSnapshot();
    const RenderConfig config{kSampleRate, kBlockSize};
    const OfflineRenderResult offline = renderOffline(snapshot, config);
    CHECK(offline.frameCount > 10000);

    // Direct render(): callbacks of 1056 frames cover block boundaries and the tail.
    {
        PlaybackSession session(snapshot, config);
        CHECK(session.totalFrames() == offline.frameCount);
        session.play();
        const std::size_t callbacks =
            (offline.frameCount + 1056 - 1) / 1056;
        const std::vector<float> streamed = streamCallbacks(session, 1056, callbacks);
        checkEquals(sliceOf(streamed, 0, offline.frameCount), offline.interleaved,
                    "session direct render");
        CHECK(session.finished());
        CHECK(!session.playing());
        CHECK(session.positionFrames() == offline.frameCount);
    }

    // FakeDevice path: the RenderProgram member order keeps the snapshot alive while the
    // renderer holds pointers into it. Pump 256-frame callbacks for the full duration plus
    // one trailing callback to observe finished().
    {
        PlaybackSession session(snapshot, config);
        FakeDevice device(daw::platform::AudioDeviceInfo{kSampleRate, 2, 256});
        session.play();
        device.start(&PlaybackSession::renderCallback, &session);
        std::vector<float> joined;
        const std::size_t callbacks = offline.frameCount / 256;
        for (std::size_t i = 0; i < callbacks; ++i) {
            device.pump();
            joined.insert(joined.end(), device.buffer().begin(), device.buffer().end());
        }
        checkEquals(joined, sliceOf(offline.interleaved, 0, callbacks * 256), "fake device");
        device.pump();
        CHECK(allZero(device.buffer()));
        CHECK(session.finished());
        device.stop();
        session.stop();
    }

    // Audio-only snapshot: stream matches offline exactly over the whole clip window.
    RenderSnapshot audioOnly = makeSnapshot({makeTrack(0.7, 0.2)});
    audioOnly.audioSources = {makeSource("s1", kStereoPcm)};
    RenderAudioClip clip = makeClip(0, 0, 4);
    clip.loopEnabled = true;
    clip.loopTicks = 1;
    clip.fadeInTicks = 1;
    clip.fadeOutTicks = 1;
    audioOnly.audioClips = {clip};
    const OfflineRenderResult audioOffline = renderOffline(audioOnly, config);
    PlaybackSession audioSession(audioOnly, config);
    audioSession.play();
    const std::size_t callbacks = (audioOffline.frameCount + 1056 - 1) / 1056;
    const std::vector<float> audioStream = streamCallbacks(audioSession, 1056, callbacks);
    checkEquals(sliceOf(audioStream, 0, audioOffline.frameCount), audioOffline.interleaved,
                "audio-only stream");
    CHECK(audioSession.finished());
    CHECK(audioSession.positionFrames() == audioOffline.frameCount);
}

TEST_CASE(playbackSessionUpdateSnapshotToAudioAndBackKeepsBuffersAlive) {
    const RenderSnapshot original = makeMixedBuiltSnapshot();
    const OfflineRenderResult firstOffline = renderOffline(original, {kSampleRate, kBlockSize});
    const int baseline = detail::liveRenderProgramCount();

    {
        PlaybackSession session(original, {kSampleRate, kBlockSize});
        CHECK(detail::liveRenderProgramCount() == baseline + 1);
        session.play();
        const std::vector<float> head = streamCallbacks(session, 512, 6);
        checkEquals(head, sliceOf(firstOffline.interleaved, 0, 3072), "before switch");
        CHECK(session.positionFrames() == 3072);

        // Switch to a new audio snapshot (shares the old snapshot's source buffers through
        // shared_ptr; the old program retires, not frees, until collected). The new clip
        // extends the snapshot's totalFrames past the old one's synth release tail. The
        // switch takes effect at the next block boundary and starts from the same position.
        RenderSnapshot next = makeMixedBuiltSnapshot();
        RenderAudioClip extra = makeClip(0, 0, 800);  // 20000 frames, past the 18250 tail
        next.audioClips.push_back(extra);
        const OfflineRenderResult nextOffline = renderOffline(next, {kSampleRate, kBlockSize});
        CHECK(nextOffline.frameCount == 20000);
        CHECK(nextOffline.frameCount > firstOffline.frameCount);
        session.updateSnapshot(next);
        CHECK(detail::liveRenderProgramCount() == baseline + 2);  // pending queued
        // The pending switch is applied at the next block boundary: the new program is
        // located at 3072 (voices cleared, no note chase; audio clips are stateless), so
        // the first block after the switch matches a fresh locate(3072) on the new snapshot.
        Renderer expectedNext(next);
        expectedNext.prepare({kSampleRate, kBlockSize});
        expectedNext.locate(3072);
        const std::vector<float> expectedAfter = drainRenderer(expectedNext, kBlockSize);
        std::vector<float> after;
        for (std::size_t i = 0; i < 4; ++i) {
            const std::vector<float> block = renderOnce(session, 512);
            after.insert(after.end(), block.begin(), block.end());
        }
        CHECK(session.positionFrames() == 3072 + 2048);
        CHECK(session.totalFrames() == nextOffline.frameCount);
        checkEquals(sliceOf(after, 0, 2048), sliceOf(expectedAfter, 0, 2048), "after audio switch");
        // The audio clips are state independent: a clips-only renderer located at the
        // switch position produces exactly the same clip contribution (the rest of `after`
        // is the sampler note starting at tick 200 = frame 5000, i.e. after the switch).
        RenderSnapshot nextAudioOnly = next;
        nextAudioOnly.events.clear();
        Renderer onlyRenderer(nextAudioOnly);
        onlyRenderer.prepare({kSampleRate, kBlockSize});
        onlyRenderer.locate(3072);
        const std::vector<float> onlyAfter = drainRenderer(onlyRenderer, kBlockSize);
        CHECK(onlyAfter.size() == (nextOffline.frameCount - 3072) * 2);
        // Frames before the tick-200 note match the clips-only render exactly.
        checkEquals(sliceOf(after, 0, 1928), sliceOf(onlyAfter, 0, 1928), "clip audio");
        session.collectRetired();
        CHECK(detail::liveRenderProgramCount() == baseline + 1);  // old program freed

        // Switch back to the original snapshot: buffers of the first snapshot are still
        // valid (it was never destroyed); the new program starts at the kept position with
        // the same locate semantics.
        const std::uint64_t position = session.positionFrames();
        CHECK(position + 1024 <= firstOffline.frameCount);
        Renderer expectedOriginal(original);
        expectedOriginal.prepare({kSampleRate, kBlockSize});
        expectedOriginal.locate(position);
        const std::vector<float> expectedBack = drainRenderer(expectedOriginal, kBlockSize);
        session.updateSnapshot(original);
        const std::vector<float> back = streamCallbacks(session, 512, 2);
        checkEquals(back, sliceOf(expectedBack, 0, 1024), "switch back");
        session.collectRetired();
        CHECK(detail::liveRenderProgramCount() == baseline + 1);
    }
    CHECK(detail::liveRenderProgramCount() == baseline);

    // A failing audio update leaves the active program and pending slot untouched and
    // does not leak a program.
    {
        PlaybackSession session(original, {kSampleRate, kBlockSize});
        session.play();
        (void)streamCallbacks(session, 512, 2);
        RenderSnapshot bad = original;
        bad.audioClips[0].sourceIndex = 99;
        const int before = detail::liveRenderProgramCount();
        CHECK(throwsInvalidArgument([&] { session.updateSnapshot(bad); }));
        CHECK(detail::liveRenderProgramCount() == before);
        const std::vector<float> still = streamCallbacks(session, 512, 2);
        checkEquals(still, sliceOf(firstOffline.interleaved, 1024, 1024), "after failed update");
    }
}
