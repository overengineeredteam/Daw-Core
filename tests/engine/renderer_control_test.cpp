#include "test_framework.hpp"

#include "daw/core/document.hpp"
#include "daw/engine/playback.hpp"
#include "daw/engine/render_snapshot.hpp"
#include "daw/engine/renderer.hpp"
#include "daw/engine/synth_preset.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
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
constexpr double kPi = 3.14159265358979323846;

// Constant 1.0 envelope with no release tail: the voice output is the bare sine scaled by
// velocity, so channel-gain expectations stay independent of the envelope.
const SynthPreset kFlatPreset{Waveform::Sine, 0.0, 0.0, 1.0, 0.0, 0.0};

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

void checkClose(double actual, double expected, double tolerance) {
    if (!(std::fabs(actual - expected) <= tolerance)) {
        throw Failure("expected " + std::to_string(expected) + ", got " +
                      std::to_string(actual) + " (tolerance " + std::to_string(tolerance) + ")");
    }
}

void checkVectorEquals(const std::vector<float>& actual, const std::vector<float>& expected) {
    CHECK(actual.size() == expected.size());
    for (std::size_t i = 0; i < actual.size(); ++i) {
        if (actual[i] != expected[i]) {
            throw Failure("i=" + std::to_string(i) + ": expected " +
                          std::to_string(expected[i]) + ", got " + std::to_string(actual[i]));
        }
    }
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

RenderEvent bendEvent(Tick tick, std::size_t trackIndex, int channel, int value) {
    RenderEvent event;
    event.tick = tick;
    event.kind = RenderEventKind::PitchBend;
    event.trackIndex = trackIndex;
    event.channel = channel;
    event.value = value;
    return event;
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

RenderSnapshot makeSnapshot(std::vector<RenderTrack> tracks, std::vector<RenderEvent> events,
                            std::vector<TempoEvent> tempoMap = {{0, 500000}}) {
    RenderSnapshot snapshot;
    snapshot.tempoMap = std::move(tempoMap);
    snapshot.tracks = std::move(tracks);
    snapshot.events = std::move(events);
    return snapshot;
}

RenderSnapshot singleTrackSnapshot(std::vector<RenderEvent> events,
                                   SynthPreset preset = kFlatPreset) {
    return makeSnapshot({makeTrack(1.0, 0.0, true, preset)}, std::move(events));
}

// One note on channel `channel` (track 0, pitch 60, velocity 127) from sample 0 to the
// NoteOff at `noteOffTick`, plus any extra control events.
RenderSnapshot notedSnapshot(int channel, std::vector<RenderEvent> controls = {},
                             Tick noteOffTick = 960) {
    std::vector<RenderEvent> events = {
        noteEvent(0, RenderEventKind::NoteOn, 0, 60, 127, 1),
        noteEvent(noteOffTick, RenderEventKind::NoteOff, 0, 60, 127, 1),
    };
    events[0].channel = channel;
    events[1].channel = channel;
    for (RenderEvent& control : controls) {
        events.push_back(control);
    }
    return singleTrackSnapshot(std::move(events));
}

double leftAt(const OfflineRenderResult& result, std::size_t frame) {
    return static_cast<double>(result.interleaved[frame * 2]);
}

double rightAt(const OfflineRenderResult& result, std::size_t frame) {
    return static_cast<double>(result.interleaved[frame * 2 + 1]);
}

double leftAt(const std::vector<float>& interleaved, std::size_t frame) {
    return static_cast<double>(interleaved[frame * 2]);
}

double rightAt(const std::vector<float>& interleaved, std::size_t frame) {
    return static_cast<double>(interleaved[frame * 2 + 1]);
}

double phaseIncrement(int pitch, int sampleRate) {
    return 2.0 * kPi * 440.0 * std::exp2(static_cast<double>(pitch - 69) / 12.0) /
           static_cast<double>(sampleRate);
}

// Output of one flat-preset sine voice: sin(localFrame * phaseIncrement) * velocity / 127 * 0.1.
double flatVoice(std::size_t localFrame, int pitch, int velocity, int sampleRate) {
    return std::sin(static_cast<double>(localFrame) * phaseIncrement(pitch, sampleRate)) *
           (static_cast<double>(velocity) / 127.0 * 0.1);
}

double gainSmoothing(int sampleRate) {
    return 1.0 - std::exp(-1.0 / (0.005 * static_cast<double>(sampleRate)));
}

// Gain after n smoothing steps from `start` toward `target`: g(0) = start + a(target - start),
// g(n) = target + (1 - a)^n (start - target) (docs/data-models.md 12.3).
double gainAfter(double start, double target, std::size_t steps, int sampleRate) {
    const double oneMinusA = 1.0 - gainSmoothing(sampleRate);
    return target + std::pow(oneMinusA, static_cast<double>(steps)) * (start - target);
}

// Frame converted from a tick at 120 BPM, PPQ 960 (one tick = 25 frames at 48 kHz).
std::size_t frameAtTick(Tick tick, int sampleRate = kSampleRate) {
    return static_cast<std::size_t>(tick) * 25 *
           static_cast<std::size_t>(sampleRate) / 48000;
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

std::vector<float> renderSessionBlock(PlaybackSession& session, std::size_t frames) {
    std::vector<float> buffer(frames * 2, 0.0f);
    session.render(buffer.data(), frames);
    return buffer;
}

std::vector<float> streamPlayback(PlaybackSession& session, std::size_t frames,
                                  std::size_t callbackFrames) {
    std::vector<float> joined;
    for (std::size_t done = 0; done < frames;) {
        const std::size_t count = std::min(callbackFrames, frames - done);
        const std::vector<float> block = renderSessionBlock(session, count);
        joined.insert(joined.end(), block.begin(), block.end());
        done += count;
    }
    return joined;
}

Track makeCoreTrack(std::string id, std::string name) {
    Track track;
    track.id = std::move(id);
    track.name = std::move(name);
    track.instrument = Instrument{"builtin.synth", "default"};
    return track;
}

}  // namespace

// --- Regression: no CC7/CC11 -----------------------------------------------------------

TEST_CASE(rendererControlChangeAbsentKeepsOutputByteIdentical) {
    // A snapshot with CC64 and a center PitchBend only (no CC7/CC11) must keep the channel
    // gain at 1.0 and the bend ratio at 1.0: output equals the snapshot without any control
    // events byte for byte, and equals the single flat-preset sine reference.
    const RenderSnapshot withControls = singleTrackSnapshot({
        noteEvent(0, RenderEventKind::NoteOn, 0, 69, 127, 1),
        controlEvent(240, 0, 0, 64, 127),
        bendEvent(480, 0, 0, 8192),
        noteEvent(960, RenderEventKind::NoteOff, 0, 69, 127, 1),
    });
    const RenderSnapshot plain = singleTrackSnapshot({
        noteEvent(0, RenderEventKind::NoteOn, 0, 69, 127, 1),
        noteEvent(960, RenderEventKind::NoteOff, 0, 69, 127, 1),
    });
    const OfflineRenderResult a = renderOffline(withControls, {kSampleRate, kBlockSize});
    const OfflineRenderResult b = renderOffline(plain, {kSampleRate, kBlockSize});
    CHECK(a.frameCount == 24000);
    CHECK(b.frameCount == 24000);
    CHECK(a.interleaved.size() == b.interleaved.size());
    CHECK(std::memcmp(a.interleaved.data(), b.interleaved.data(),
                      a.interleaved.size() * sizeof(float)) == 0);
    for (std::size_t frame = 0; frame < a.frameCount; ++frame) {
        const double expected = flatVoice(frame, 69, 127, kSampleRate);
        checkClose(leftAt(a, frame), expected, 1e-7);
        checkClose(rightAt(a, frame), expected, 1e-7);
    }
}

TEST_CASE(rendererBuiltProjectWithoutControlsMatchesStrippedSnapshot) {
    // Built snapshot of a project whose only control events are CC64 (no NoteOff is held by
    // the press) and a center PitchBend (ratio 1.0) equals the same snapshot stripped of
    // those events, so a project without CC7/CC11 renders identically after stripping.
    Project project;
    project.tempoMap = {{0, 500000}};
    project.timeSignatures = {{0, 4, 4}};
    Track coreTrack = makeCoreTrack("t1", "Track");
    Clip clip;
    clip.id = "c1";
    clip.lengthTicks = 480;
    clip.notes = {Note{"n1", 69, 127, 0, 0, 480}};
    clip.controlEvents = {
        ControlEvent{"e1", 120, ControlEventType::ControlChange, 0, 64, 127, 0},
        ControlEvent{"e2", 240, ControlEventType::PitchBend, 0, 0, 8192, 0},
    };
    coreTrack.clips = {clip};
    project.tracks = {coreTrack};
    const RenderSnapshot built = buildRenderSnapshot(project);
    CHECK(built.events.size() == 4);
    RenderSnapshot stripped = built;
    stripped.events.erase(
        std::remove_if(stripped.events.begin(), stripped.events.end(),
                       [](const RenderEvent& event) {
                           return event.kind == RenderEventKind::ControlChange ||
                                  event.kind == RenderEventKind::PitchBend;
                       }),
        stripped.events.end());
    CHECK(stripped.events.size() == 2);
    const OfflineRenderResult a = renderOffline(built, {kSampleRate, kBlockSize});
    const OfflineRenderResult b = renderOffline(stripped, {kSampleRate, kBlockSize});
    CHECK(a.frameCount == 14400);
    CHECK(a.frameCount == b.frameCount);
    CHECK(std::memcmp(a.interleaved.data(), b.interleaved.data(),
                      a.interleaved.size() * sizeof(float)) == 0);
}

// --- CC7 target and convergence ---------------------------------------------------------

TEST_CASE(rendererCc7TargetConvergesForAllVoicesOnChannel) {
    const double target = 64.0 / 127.0;
    // Two voices on channel 0 (pitches 60 and 67), CC7=64 at tick 240 -> frame 6000.
    const RenderSnapshot snapshot = singleTrackSnapshot({
        noteEvent(0, RenderEventKind::NoteOn, 0, 60, 127, 1),
        noteEvent(0, RenderEventKind::NoteOn, 0, 67, 127, 2),
        controlEvent(240, 0, 0, 7, 64),
        noteEvent(960, RenderEventKind::NoteOff, 0, 60, 127, 1),
        noteEvent(960, RenderEventKind::NoteOff, 0, 67, 127, 2),
    });
    const OfflineRenderResult result = renderOffline(snapshot, {kSampleRate, kBlockSize});
    CHECK(result.frameCount == 24000);
    // Before the event the gain is exactly 1.0 (times 1.0 is bit-exact).
    checkClose(leftAt(result, 5999),
               flatVoice(5999, 60, 127, kSampleRate) + flatVoice(5999, 67, 127, kSampleRate),
               1e-7);
    // 6000 frames after the event (25 time constants) both voices are scaled by target.
    const std::size_t settled = 12000;
    checkClose(leftAt(result, settled),
               (flatVoice(settled, 60, 127, kSampleRate) +
                flatVoice(settled, 67, 127, kSampleRate)) *
                   target,
               1e-6);
    checkClose(rightAt(result, settled), leftAt(result, settled), 1e-9);
}

TEST_CASE(rendererCc7ZeroSilencesChannel) {
    // CC7=0 at frame 6000; the note lasts to frame 36000 so the gain has room to underflow.
    const RenderSnapshot snapshot =
        notedSnapshot(0, {controlEvent(240, 0, 0, 7, 0)}, 1440);
    const OfflineRenderResult result = renderOffline(snapshot, {kSampleRate, kBlockSize});
    CHECK(result.frameCount == 36000);
    const double a = gainSmoothing(kSampleRate);
    // The event sample itself already takes the first smoothing step: 1 - a.
    checkClose(leftAt(result, 6000), flatVoice(6000, 60, 127, kSampleRate) * (1.0 - a), 1e-7);
    checkClose(leftAt(result, 6001),
               flatVoice(6001, 60, 127, kSampleRate) * (1.0 - a) * (1.0 - a), 1e-7);
    // After ~24400 frames the gain underflows and the float output is exactly zero.
    for (std::size_t frame = 30400; frame < result.frameCount; ++frame) {
        CHECK(result.interleaved[frame * 2] == 0.0f);
        CHECK(result.interleaved[frame * 2 + 1] == 0.0f);
    }
}

TEST_CASE(rendererCc7OneTwentySevenRestoresUnityGain) {
    // CC7=64 at frame 6000 then CC7=127 at frame 12000: the gain ramps down toward 64/127
    // and returns to 1.0; by the note's end it is back at unity.
    const RenderSnapshot snapshot = notedSnapshot(0, {
        controlEvent(240, 0, 0, 7, 64),
        controlEvent(480, 0, 0, 7, 127),
    });
    const OfflineRenderResult result = renderOffline(snapshot, {kSampleRate, kBlockSize});
    CHECK(result.frameCount == 24000);
    const double target = 64.0 / 127.0;
    const double a = gainSmoothing(kSampleRate);
    // Frame f has taken f - 6000 + 1 smoothing steps since the CC7=64 at 6000.
    const double beforeRestore = gainAfter(1.0, target, 6000, kSampleRate);
    checkClose(leftAt(result, 11999) / flatVoice(11999, 60, 127, kSampleRate),
               gainAfter(1.0, target, 6000, kSampleRate), 1e-6);
    // At frame 12000 the CC7=127 steps from the pre-restore gain: g + a(1 - g).
    checkClose(leftAt(result, 12000) / flatVoice(12000, 60, 127, kSampleRate),
               beforeRestore + a * (1.0 - beforeRestore), 1e-6);
    // 12000 frames later (50 time constants) the gain is back to unity.
    checkClose(leftAt(result, 23999), flatVoice(23999, 60, 127, kSampleRate), 1e-7);
}

TEST_CASE(rendererCc11MultipliesWithCc7) {
    const double target = 64.0 / 127.0;
    const auto settledGain = [](std::vector<RenderEvent> controls) {
        const RenderSnapshot snapshot = notedSnapshot(0, std::move(controls));
        const OfflineRenderResult result = renderOffline(snapshot, {kSampleRate, kBlockSize});
        const std::size_t settled = 20000;
        return leftAt(result, settled) / flatVoice(settled, 60, 127, kSampleRate);
    };
    // CC7=127, CC11=64 -> 1.0 * 64/127.
    checkClose(settledGain({controlEvent(480, 0, 0, 7, 127), controlEvent(240, 0, 0, 11, 64)}),
               target, 1e-7);
    // CC7=0 and CC11=0 -> 0 exactly at the settled frame (checked with the note lasting
    // past the ~24400-frame underflow window).
    {
        const RenderSnapshot snapshot = notedSnapshot(0, {
            controlEvent(240, 0, 0, 7, 0),
            controlEvent(482, 0, 0, 11, 0),
        }, 1440);
        const OfflineRenderResult result = renderOffline(snapshot, {kSampleRate, kBlockSize});
        for (std::size_t frame = 31000; frame < result.frameCount; ++frame) {
            CHECK(result.interleaved[frame * 2] == 0.0f);
        }
    }
    // Only CC11=64 -> 64/127.
    checkClose(settledGain({controlEvent(240, 0, 0, 11, 64)}), target, 1e-7);
    // CC7=64 and CC11=64 -> (64/127)^2.
    checkClose(settledGain({controlEvent(240, 0, 0, 7, 64), controlEvent(480, 0, 0, 11, 64)}),
               target * target, 1e-7);
    // CC7=127 after CC7=64 brings the gain back to 1.0.
    checkClose(settledGain({controlEvent(240, 0, 0, 7, 64), controlEvent(480, 0, 0, 7, 127)}),
               1.0, 1e-7);
}

TEST_CASE(rendererChannelGainIsolatedPerChannel) {
    // Channel 0's CC7=0 must not affect channel 1's voice on the same track.
    RenderSnapshot snapshot = makeSnapshot(
        {makeTrack()},
        {
            noteEvent(0, RenderEventKind::NoteOn, 0, 60, 127, 1),
            noteEvent(0, RenderEventKind::NoteOn, 0, 69, 127, 2),
            controlEvent(240, 0, 0, 7, 0),
            noteEvent(1440, RenderEventKind::NoteOff, 0, 60, 127, 1),
            noteEvent(1440, RenderEventKind::NoteOff, 0, 69, 127, 2),
        });
    snapshot.events[0].channel = 0;
    snapshot.events[1].channel = 1;
    snapshot.events[3].channel = 0;
    snapshot.events[4].channel = 1;
    const RenderSnapshot channel1Only = singleTrackSnapshot({
        noteEvent(0, RenderEventKind::NoteOn, 0, 69, 127, 2),
        noteEvent(1440, RenderEventKind::NoteOff, 0, 69, 127, 2),
    });
    const OfflineRenderResult result = renderOffline(snapshot, {kSampleRate, kBlockSize});
    const OfflineRenderResult reference = renderOffline(channel1Only, {kSampleRate, kBlockSize});
    CHECK(result.frameCount == reference.frameCount);
    CHECK(result.frameCount == 36000);
    // Once channel 0 has underflowed (frame 6000 + 25000 = 31000), the mixed output equals
    // channel 1's unity-gain voice sample for sample.
    for (std::size_t frame = 31000; frame < result.frameCount; ++frame) {
        CHECK(result.interleaved[frame * 2] == reference.interleaved[frame * 2]);
        CHECK(result.interleaved[frame * 2 + 1] == reference.interleaved[frame * 2 + 1]);
    }
    // Channel 1's voice keeps unity gain while channel 0 is silenced; the residual channel
    // 0 voice at frame 6001 is its voice times (1 - a)^2.
    checkClose(leftAt(result, 6001), leftAt(reference, 6001) +
                                         flatVoice(6001, 60, 127, kSampleRate) *
                                             std::pow(1.0 - gainSmoothing(kSampleRate), 2.0),
               1e-7);
    checkClose(leftAt(result, 25000), flatVoice(25000, 69, 127, kSampleRate), 1e-7);
}

// --- Muted tracks ----------------------------------------------------------------------

TEST_CASE(rendererMutedTrackControlEventsAffectSharedChannel) {
    const auto checkMuted = [](bool muteFirst) {
        std::vector<RenderTrack> tracks;
        std::vector<RenderEvent> events;
        if (muteFirst) {
            tracks = {makeTrack(1.0, 0.0, false), makeTrack()};
            events = {
                noteEvent(0, RenderEventKind::NoteOn, 1, 60, 127, 2),
                noteEvent(0, RenderEventKind::NoteOn, 0, 72, 127, 1),
                controlEvent(240, 0, 0, 7, 0),
                noteEvent(1440, RenderEventKind::NoteOff, 1, 60, 127, 2),
                noteEvent(1440, RenderEventKind::NoteOff, 0, 72, 127, 1),
            };
        } else {
            tracks = {makeTrack(), makeTrack(1.0, 0.0, false)};
            events = {
                noteEvent(0, RenderEventKind::NoteOn, 0, 60, 127, 1),
                noteEvent(0, RenderEventKind::NoteOn, 1, 72, 127, 2),
                controlEvent(240, 1, 0, 7, 0),
                noteEvent(1440, RenderEventKind::NoteOff, 0, 60, 127, 1),
                noteEvent(1440, RenderEventKind::NoteOff, 1, 72, 127, 2),
            };
        }
        const RenderSnapshot snapshot = makeSnapshot(std::move(tracks), events);
        const OfflineRenderResult result = renderOffline(snapshot, {kSampleRate, kBlockSize});
        CHECK(result.frameCount == 36000);
        // Audible track's voice is heard before the event.
        CHECK(std::fabs(leftAt(result, 6001)) > 1e-4);
        // Muted track's CC7=0 still drives the shared channel 0 state: the audible voice
        // takes the first smoothing step at 6000, then is exactly silent after underflow.
        checkClose(leftAt(result, 6000),
                   flatVoice(6000, 60, 127, kSampleRate) * (1.0 - gainSmoothing(kSampleRate)),
                   1e-6);
        for (std::size_t frame = 31000; frame < result.frameCount; ++frame) {
            CHECK(result.interleaved[frame * 2] == 0.0f);
            CHECK(result.interleaved[frame * 2 + 1] == 0.0f);
        }
    };
    checkMuted(false);
    checkMuted(true);
}

TEST_CASE(rendererMutedTrackControlEventsFromBuiltSnapshot) {
    // Same semantics through buildRenderSnapshot: a muted track with no notes carrying
    // CC7=0 silences the audible track's voice on the same channel.
    Project project;
    project.tempoMap = {{0, 500000}};
    project.timeSignatures = {{0, 4, 4}};
    Track audible = makeCoreTrack("t0", "Audible");
    Clip audibleClip;
    audibleClip.id = "c0";
    audibleClip.lengthTicks = 2400;
    audibleClip.notes = {Note{"n1", 60, 127, 0, 0, 1920}};
    audible.clips = {audibleClip};

    Track muted = makeCoreTrack("t1", "Muted");
    muted.mute = true;
    Clip mutedClip;
    mutedClip.id = "c1";
    mutedClip.lengthTicks = 960;
    mutedClip.controlEvents = {
        ControlEvent{"e1", 240, ControlEventType::ControlChange, 0, 7, 0, 0},
    };
    muted.clips = {mutedClip};
    project.tracks = {audible, muted};

    const RenderSnapshot snapshot = buildRenderSnapshot(project);
    CHECK(snapshot.tracks.size() == 2);
    CHECK(snapshot.tracks[0].audible);
    CHECK(!snapshot.tracks[1].audible);
    const OfflineRenderResult result = renderOffline(snapshot, {kSampleRate, kBlockSize});
    CHECK(result.frameCount == 48000 + 2400);
    CHECK(std::fabs(leftAt(result, 1000)) > 1e-5);
    for (std::size_t frame = 31000; frame < result.frameCount; ++frame) {
        CHECK(result.interleaved[frame * 2] == 0.0f);
        CHECK(result.interleaved[frame * 2 + 1] == 0.0f);
    }
}

// --- Smoothing -------------------------------------------------------------------------

TEST_CASE(rendererChannelGainSmoothingFirstStepAndConvergence) {
    // CC7=64 at tick 240 -> frame 6000. With the flat preset the output is voice * gain.
    const double target = 64.0 / 127.0;
    const double a = gainSmoothing(kSampleRate);
    const RenderSnapshot snapshot = notedSnapshot(0, {controlEvent(240, 0, 0, 7, 64)});
    const OfflineRenderResult result = renderOffline(snapshot, {kSampleRate, kBlockSize});
    CHECK(result.frameCount == 24000);
    const auto gainAt = [&result](std::size_t frame) {
        return leftAt(result, frame) / flatVoice(frame, 60, 127, kSampleRate);
    };
    // Event sample: one step from 1.0 toward the target using the new target.
    checkClose(gainAt(6000), 1.0 + a * (target - 1.0), 1e-6);
    // Frame 6000 + n has taken n + 1 steps: g = target + (1 - a)^(n+1) (1 - target).
    checkClose(gainAt(6001), target + (1.0 - a) * (1.0 + a * (target - 1.0) - target), 1e-7);
    checkClose(gainAt(6001), gainAfter(1.0, target, 2, kSampleRate), 1e-7);
    checkClose(gainAt(6000 + 240), gainAfter(1.0, target, 241, kSampleRate), 1e-7);
    checkClose(gainAt(6000 + 2400), gainAfter(1.0, target, 2401, kSampleRate), 1e-7);
    // One time constant is 0.005 * 48000 = 240 samples: the error shrinks by (1 - a)^240.
    checkClose((gainAt(6000 + 240) - target) / (1.0 - target),
               std::pow(1.0 - a, 241.0), 1e-7);
    checkClose(std::pow(1.0 - a, 240.0), std::exp(-1.0), 1e-4);
    // Settled: 6000 steps in, the gain equals the target within 1e-7.
    checkClose(gainAt(12000), target, 1e-7);
}

TEST_CASE(rendererChannelGainSmoothingUsesSampleRate) {
    // Same CC7=64 event at tick 240 -> frame 3000 at 24 kHz. The first step uses a(24000),
    // which differs from a(48000).
    constexpr int kRate = 24000;
    const double target = 64.0 / 127.0;
    const double a24 = gainSmoothing(kRate);
    const double a48 = gainSmoothing(kSampleRate);
    CHECK(std::fabs(a24 - a48) > 1e-3);
    const RenderSnapshot snapshot = notedSnapshot(0, {controlEvent(240, 0, 0, 7, 64)});
    const OfflineRenderResult result = renderOffline(snapshot, {kRate, kBlockSize});
    const std::size_t s = frameAtTick(240, kRate);
    CHECK(s == 3000);
    const double expectedFirst = flatVoice(s, 60, 127, kRate) * (1.0 + a24 * (target - 1.0));
    checkClose(leftAt(result, s), expectedFirst, 1e-7);
    // With the 48 kHz coefficient the same frame would differ by ~2e-4.
    const double wrongFirst = flatVoice(s, 60, 127, kRate) * (1.0 + a48 * (target - 1.0));
    CHECK(std::fabs(expectedFirst - wrongFirst) > 1e-4);
    checkClose(leftAt(result, s + 1),
               flatVoice(s + 1, 60, 127, kRate) * gainAfter(1.0, target, 2, kRate), 1e-7);
    checkClose(leftAt(result, s + 1200),
               flatVoice(s + 1200, 60, 127, kRate) * gainAfter(1.0, target, 1201, kRate), 1e-7);
    // Far after the event the gain has settled to the target (NoteOff tick 960 -> frame
    // 12000 at 24 kHz).
    CHECK(result.frameCount == 12000);
    checkClose(leftAt(result, 9000), flatVoice(9000, 60, 127, kRate) * target, 1e-7);
}

TEST_CASE(rendererChannelGainStepUsesNewTargetOnEventSample) {
    // A voice that is already sounding is scaled by the first smoothing step at the very
    // sample where its CC7 arrives (tick 120 -> frame 3000).
    const double target = 64.0 / 127.0;
    const double a = gainSmoothing(kSampleRate);
    const RenderSnapshot snapshot = notedSnapshot(0, {controlEvent(120, 0, 0, 7, 64)});
    const OfflineRenderResult result = renderOffline(snapshot, {kSampleRate, kBlockSize});
    CHECK(std::fabs(flatVoice(3000, 60, 127, kSampleRate)) > 0.05);
    checkClose(leftAt(result, 3000),
               flatVoice(3000, 60, 127, kSampleRate) * (1.0 + a * (target - 1.0)), 1e-6);
    checkClose(leftAt(result, 3001),
               flatVoice(3001, 60, 127, kSampleRate) * gainAfter(1.0, target, 2, kSampleRate),
               1e-6);
    // A NoteOn at the same sample starts at phase 0 (silent there); the pre-existing voice
    // still shows the first step, and from the next frame both voices use the smoothed gain.
    RenderSnapshot withNoteOn = snapshot;
    withNoteOn.events.push_back(noteEvent(120, RenderEventKind::NoteOn, 0, 72, 127, 2));
    withNoteOn.events.push_back(noteEvent(960, RenderEventKind::NoteOff, 0, 72, 127, 2));
    const OfflineRenderResult mixed = renderOffline(withNoteOn, {kSampleRate, kBlockSize});
    checkClose(leftAt(mixed, 3000), leftAt(result, 3000), 1e-7);
    checkClose(leftAt(mixed, 3001),
               (flatVoice(3001, 60, 127, kSampleRate) + flatVoice(1, 72, 127, kSampleRate)) *
                   gainAfter(1.0, target, 2, kSampleRate),
               1e-6);
}

// --- Same-sample multiple CC7/CC11 (hand-built snapshot) -------------------------------

TEST_CASE(rendererSameSampleControlEventsAppliedInOrderNotMerged) {
    const double target = 64.0 / 127.0;
    const double a = gainSmoothing(kSampleRate);
    const auto firstStep = [&a](double settledTarget) {
        return 1.0 + a * (settledTarget - 1.0);
    };
    // [CC7=64, CC7=0] at tick 240 -> frame 6000: processed in order, last value wins -> 0.
    {
        RenderSnapshot snapshot = notedSnapshot(0, {}, 1440);
        snapshot.events.push_back(controlEvent(240, 0, 0, 7, 64));
        snapshot.events.push_back(controlEvent(240, 0, 0, 7, 0));
        const OfflineRenderResult result = renderOffline(snapshot, {kSampleRate, kBlockSize});
        checkClose(leftAt(result, 6000),
                   flatVoice(6000, 60, 127, kSampleRate) * firstStep(0.0), 1e-6);
        for (std::size_t frame = 31000; frame < result.frameCount; ++frame) {
            CHECK(result.interleaved[frame * 2] == 0.0f);
        }
    }
    // [CC7=64, CC11=64] at tick 240: target (64/127)^2.
    {
        RenderSnapshot snapshot = notedSnapshot(0);
        snapshot.events.push_back(controlEvent(240, 0, 0, 7, 64));
        snapshot.events.push_back(controlEvent(240, 0, 0, 11, 64));
        const OfflineRenderResult result = renderOffline(snapshot, {kSampleRate, kBlockSize});
        const double squared = target * target;
        checkClose(leftAt(result, 6000),
                   flatVoice(6000, 60, 127, kSampleRate) * firstStep(squared), 1e-6);
        checkClose(leftAt(result, 20000),
                   flatVoice(20000, 60, 127, kSampleRate) * squared, 1e-6);
    }
    // [CC7=64, CC11=0] at tick 240: volume 64/127 times expression 0 -> 0.
    {
        RenderSnapshot snapshot = notedSnapshot(0, {}, 1440);
        snapshot.events.push_back(controlEvent(240, 0, 0, 7, 64));
        snapshot.events.push_back(controlEvent(240, 0, 0, 11, 0));
        const OfflineRenderResult result = renderOffline(snapshot, {kSampleRate, kBlockSize});
        checkClose(leftAt(result, 6000),
                   flatVoice(6000, 60, 127, kSampleRate) * firstStep(0.0), 1e-6);
        for (std::size_t frame = 31000; frame < result.frameCount; ++frame) {
            CHECK(result.interleaved[frame * 2] == 0.0f);
        }
    }
    // [CC11=64, CC7=64] in the reverse order gives the same product.
    {
        RenderSnapshot snapshot = notedSnapshot(0);
        snapshot.events.push_back(controlEvent(240, 0, 0, 11, 64));
        snapshot.events.push_back(controlEvent(240, 0, 0, 7, 64));
        const OfflineRenderResult result = renderOffline(snapshot, {kSampleRate, kBlockSize});
        checkClose(leftAt(result, 20000),
                   flatVoice(20000, 60, 127, kSampleRate) * (target * target), 1e-6);
    }
}

// --- locate ----------------------------------------------------------------------------

TEST_CASE(rendererLocateRestoresGainPointStrictlyBeforePosition) {
    // CC7=64 at frame 6000 (tick 240), CC7=0 at frame 12000 (tick 480). A second note starts
    // at frame 7000 (tick 280) so a locate past 6000 has a sounding voice to observe.
    RenderSnapshot snapshot;
    snapshot.tempoMap = {{0, 500000}};
    snapshot.tracks = {makeTrack()};
    snapshot.events = {
        noteEvent(0, RenderEventKind::NoteOn, 0, 60, 127, 1),
        controlEvent(240, 0, 0, 7, 64),
        noteEvent(280, RenderEventKind::NoteOn, 0, 69, 127, 2),
        controlEvent(480, 0, 0, 7, 0),
        noteEvent(600, RenderEventKind::NoteOff, 0, 60, 127, 1),
        noteEvent(600, RenderEventKind::NoteOn, 0, 72, 127, 3),
        noteEvent(960, RenderEventKind::NoteOff, 0, 69, 127, 2),
        noteEvent(960, RenderEventKind::NoteOff, 0, 72, 127, 3),
    };
    const double target = 64.0 / 127.0;
    const RenderConfig config{kSampleRate, kBlockSize};

    Renderer renderer(snapshot);
    renderer.prepare(config);
    renderer.locate(7000);
    CHECK(renderer.positionFrames() == 7000);
    const std::vector<float> after = drainRenderer(renderer, kBlockSize);
    CHECK(after.size() == static_cast<std::size_t>(24000 - 7000) * 2);
    // New note local frame = frame - 7000; sample 7000 is phase 0 (silent).
    CHECK(after[0] == 0.0f);
    checkClose(leftAt(after, 1), flatVoice(1, 69, 127, kSampleRate) * target, 1e-7);
    checkClose(leftAt(after, 2), flatVoice(2, 69, 127, kSampleRate) * target, 1e-7);
    checkClose(leftAt(after, 100), flatVoice(100, 69, 127, kSampleRate) * target, 1e-7);

    // Locate past the second CC7=0 at frame 12000: the state is 0, so even the note that
    // starts at frame 15000 (tick 600) stays silent - a wrong restore to 1.0 would sound.
    renderer.locate(15000);
    const std::vector<float> silent = drainRenderer(renderer, kBlockSize);
    CHECK(silent.size() == static_cast<std::size_t>(24000 - 15000) * 2);
    for (const float sample : silent) {
        CHECK(sample == 0.0f);
    }
}

TEST_CASE(rendererLocateAtEventSampleLeavesEventPending) {
    // CC7=64 and NoteOn at tick 240 -> frame 6000. locate(6000) restores the state strictly
    // before 6000 (gain 1.0), so the slice from 6000 equals the offline render sliced at
    // 6000 byte for byte: the pending CC7 is applied by the next renderBlock at 6000.
    RenderSnapshot snapshot;
    snapshot.tempoMap = {{0, 500000}};
    snapshot.tracks = {makeTrack()};
    snapshot.events = {
        controlEvent(240, 0, 0, 7, 64),
        noteEvent(240, RenderEventKind::NoteOn, 0, 60, 127, 1),
        noteEvent(960, RenderEventKind::NoteOff, 0, 60, 127, 1),
    };
    const double target = 64.0 / 127.0;
    const RenderConfig config{kSampleRate, kBlockSize};
    const OfflineRenderResult offline = renderOffline(snapshot, config);
    Renderer renderer(snapshot);
    renderer.prepare(config);
    renderer.locate(6000);
    CHECK(renderer.positionFrames() == 6000);
    const std::vector<float> actual = drainRenderer(renderer, kBlockSize);
    const std::vector<float> expected(offline.interleaved.begin() + 6000 * 2,
                                      offline.interleaved.end());
    checkVectorEquals(actual, expected);
    // Sample 6000 is local frame 0 (silent); frame 6001 is local 1 and already carries the
    // second smoothing step from 1.0 toward the target.
    checkClose(leftAt(actual, 1),
               flatVoice(1, 60, 127, kSampleRate) * gainAfter(1.0, target, 2, kSampleRate), 1e-7);

    // Locate strictly after the event (frame 6025, tick 241): the state is restored to the
    // target directly. A note starting at 6025 sounds at the target gain, while the
    // offline render at the same frame is still mid-ramp - the intentional difference.
    RenderSnapshot after;
    after.tempoMap = {{0, 500000}};
    after.tracks = {makeTrack()};
    after.events = {
        controlEvent(240, 0, 0, 7, 64),
        noteEvent(241, RenderEventKind::NoteOn, 0, 60, 127, 1),
        noteEvent(960, RenderEventKind::NoteOff, 0, 60, 127, 1),
    };
    const OfflineRenderResult afterOffline = renderOffline(after, config);
    Renderer located(after);
    located.prepare(config);
    located.locate(6025);
    const std::vector<float> locatedOut = drainRenderer(located, kBlockSize);
    checkClose(leftAt(locatedOut, 1), flatVoice(1, 60, 127, kSampleRate) * target, 1e-7);
    const double offlineGain = leftAt(afterOffline, 6026) / flatVoice(1, 60, 127, kSampleRate);
    checkClose(offlineGain, gainAfter(1.0, target, 27, kSampleRate), 1e-7);
    CHECK(offlineGain - target > 1e-5);
    CHECK(std::fabs(leftAt(locatedOut, 1) - leftAt(afterOffline, 6026)) > 1e-5);
}

TEST_CASE(rendererLocateAfterMultipleControlEventsUsesLastTarget) {
    // CC7=64@6000, CC11=64@9000, CC7=127@12000. Notes start exactly at the frame so the
    // located note sounds (no note chase).
    const double target = 64.0 / 127.0;
    const double squared = target * target;
    const RenderConfig config{kSampleRate, kBlockSize};
    // Probe at 10000 (tick 400): last state is volume 64/127, expression 64/127 -> T^2.
    {
        RenderSnapshot snapshot;
        snapshot.tempoMap = {{0, 500000}};
        snapshot.tracks = {makeTrack()};
        snapshot.events = {
            controlEvent(240, 0, 0, 7, 64),
            controlEvent(360, 0, 0, 11, 64),
            controlEvent(480, 0, 0, 7, 127),
            noteEvent(400, RenderEventKind::NoteOn, 0, 60, 127, 1),
            noteEvent(960, RenderEventKind::NoteOff, 0, 60, 127, 1),
        };
        Renderer renderer(snapshot);
        renderer.prepare(config);
        renderer.locate(10000);
        const std::vector<float> actual = drainRenderer(renderer, kBlockSize);
        checkClose(leftAt(actual, 1), flatVoice(1, 60, 127, kSampleRate) * squared, 1e-7);
        checkClose(leftAt(actual, 100), flatVoice(100, 60, 127, kSampleRate) * squared, 1e-7);
    }
    // Probe at 15000 (tick 600): after CC7=127@12000 -> volume 1.0, expression 64/127 -> T.
    {
        RenderSnapshot snapshot;
        snapshot.tempoMap = {{0, 500000}};
        snapshot.tracks = {makeTrack()};
        snapshot.events = {
            controlEvent(240, 0, 0, 7, 64),
            controlEvent(360, 0, 0, 11, 64),
            controlEvent(480, 0, 0, 7, 127),
            noteEvent(600, RenderEventKind::NoteOn, 0, 60, 127, 1),
            noteEvent(960, RenderEventKind::NoteOff, 0, 60, 127, 1),
        };
        Renderer renderer(snapshot);
        renderer.prepare(config);
        renderer.locate(15000);
        const std::vector<float> actual = drainRenderer(renderer, kBlockSize);
        checkClose(leftAt(actual, 1), flatVoice(1, 60, 127, kSampleRate) * target, 1e-7);
        checkClose(leftAt(actual, 100), flatVoice(100, 60, 127, kSampleRate) * target, 1e-7);
    }
    // Probe at 9000 (tick 360), the sample of CC11=64: that event is pending, so state is
    // volume 64/127, expression 1.0 -> T, and 9000's render then applies the pending CC11
    // so frame 9001 steps from T toward T^2.
    {
        RenderSnapshot snapshot;
        snapshot.tempoMap = {{0, 500000}};
        snapshot.tracks = {makeTrack()};
        snapshot.events = {
            controlEvent(240, 0, 0, 7, 64),
            controlEvent(360, 0, 0, 11, 64),
            controlEvent(480, 0, 0, 7, 127),
            noteEvent(360, RenderEventKind::NoteOn, 0, 60, 127, 1),
            noteEvent(960, RenderEventKind::NoteOff, 0, 60, 127, 1),
        };
        Renderer renderer(snapshot);
        renderer.prepare(config);
        renderer.locate(9000);
        const std::vector<float> actual = drainRenderer(renderer, kBlockSize);
        const double a = gainSmoothing(kSampleRate);
        checkClose(leftAt(actual, 0), 0.0, 1e-9);
        // Frame 9000 (local 0): restored T, pending CC11=64 sets target T^2 and steps once.
        const double g0 = target + a * (squared - target);
        // Frame 9001 (local 1): second step.
        const double g1 = squared + (1.0 - a) * (g0 - squared);
        checkClose(leftAt(actual, 1), flatVoice(1, 60, 127, kSampleRate) * g1, 1e-7);
        checkClose(leftAt(actual, 2),
                   flatVoice(2, 60, 127, kSampleRate) *
                       (squared + (1.0 - a) * (g1 - squared)),
                   1e-7);
    }
    // Same-sample merge seen through locate(): CC7=64 then CC11=0 at tick 240 both fold
    // into one point (volume T, expression 0); probing right after that sample restores 0.
    {
        RenderSnapshot snapshot;
        snapshot.tempoMap = {{0, 500000}};
        snapshot.tracks = {makeTrack()};
        snapshot.events = {
            controlEvent(240, 0, 0, 7, 64),
            controlEvent(240, 0, 0, 11, 0),
            noteEvent(280, RenderEventKind::NoteOn, 0, 60, 127, 1),
            noteEvent(960, RenderEventKind::NoteOff, 0, 60, 127, 1),
        };
        Renderer renderer(snapshot);
        renderer.prepare(config);
        renderer.locate(6001);
        const std::vector<float> actual = drainRenderer(renderer, kBlockSize);
        for (std::size_t frame = 0; frame < actual.size() / 2; ++frame) {
            CHECK(actual[frame * 2] == 0.0f);
        }
    }
    // Same-sample CC7=64 then CC11=64 folds into one point (T, T); locate at the NoteOn
    // frame restores T*T (the pending NoteOn then sounds scaled by T*T).
    {
        RenderSnapshot snapshot;
        snapshot.tempoMap = {{0, 500000}};
        snapshot.tracks = {makeTrack()};
        snapshot.events = {
            controlEvent(240, 0, 0, 7, 64),
            controlEvent(240, 0, 0, 11, 64),
            noteEvent(280, RenderEventKind::NoteOn, 0, 60, 127, 1),
            noteEvent(960, RenderEventKind::NoteOff, 0, 60, 127, 1),
        };
        Renderer renderer(snapshot);
        renderer.prepare(config);
        renderer.locate(7000);
        const std::vector<float> actual = drainRenderer(renderer, kBlockSize);
        CHECK(actual.size() == static_cast<std::size_t>(24000 - 7000) * 2);
        checkClose(leftAt(actual, 1), flatVoice(1, 60, 127, kSampleRate) * squared, 1e-7);
        checkClose(leftAt(actual, 100), flatVoice(100, 60, 127, kSampleRate) * squared, 1e-7);
    }
}

TEST_CASE(rendererLocateDoesNotRebuildSmoothingHistory) {
    // CC7=64 at 6000; locate(7000) with a note starting at 7000 gives exactly the target
    // gain, while the offline render at 7001 is still mid-ramp.
    RenderSnapshot snapshot;
    snapshot.tempoMap = {{0, 500000}};
    snapshot.tracks = {makeTrack()};
    snapshot.events = {
        controlEvent(240, 0, 0, 7, 64),
        noteEvent(280, RenderEventKind::NoteOn, 0, 60, 127, 1),
        noteEvent(960, RenderEventKind::NoteOff, 0, 60, 127, 1),
    };
    const double target = 64.0 / 127.0;
    const RenderConfig config{kSampleRate, kBlockSize};
    Renderer renderer(snapshot);
    renderer.prepare(config);
    renderer.locate(7000);
    const std::vector<float> actual = drainRenderer(renderer, kBlockSize);
    checkClose(leftAt(actual, 1), flatVoice(1, 60, 127, kSampleRate) * target, 1e-7);
    checkClose(leftAt(actual, 100), flatVoice(100, 60, 127, kSampleRate) * target, 1e-7);
    // Offline at 7001 is 1002 steps into the ramp (frames 6000..7001), still below target.
    const OfflineRenderResult offline = renderOffline(snapshot, config);
    const double offlineGain = leftAt(offline, 7001) / flatVoice(1, 60, 127, kSampleRate);
    checkClose(offlineGain, gainAfter(1.0, target, 1002, kSampleRate), 1e-6);
    CHECK(offlineGain - target > 1e-5);
    CHECK(std::fabs(leftAt(actual, 1) - leftAt(offline, 7001)) > 1e-5);
}

TEST_CASE(rendererLocateWithoutControlEventsUsesUnityGain) {
    const RenderSnapshot snapshot = singleTrackSnapshot({
        noteEvent(0, RenderEventKind::NoteOn, 0, 60, 127, 1),
        noteEvent(480, RenderEventKind::NoteOff, 0, 60, 127, 1),
        noteEvent(480, RenderEventKind::NoteOn, 0, 60, 127, 2),
        noteEvent(960, RenderEventKind::NoteOff, 0, 60, 127, 2),
    });
    const RenderConfig config{kSampleRate, kBlockSize};
    Renderer renderer(snapshot);
    renderer.prepare(config);
    renderer.locate(12000);
    const std::vector<float> actual = drainRenderer(renderer, kBlockSize);
    for (std::size_t i = 0; i < 128; ++i) {
        checkClose(leftAt(actual, i), flatVoice(i, 60, 127, kSampleRate), 1e-7);
    }
}

TEST_CASE(rendererLocatePastTotalFramesClampsToTotal) {
    // CC7=0 at frame 6000. locate(total + 5000) clamps to totalFrames; locate(0) resets the
    // gain to 1.0 and replays the offline render byte for byte.
    const RenderSnapshot snapshot = notedSnapshot(0, {controlEvent(240, 0, 0, 7, 0)});
    const RenderConfig config{kSampleRate, kBlockSize};
    const OfflineRenderResult offline = renderOffline(snapshot, config);
    Renderer renderer(snapshot);
    renderer.prepare(config);
    const std::size_t total = renderer.totalFrames();
    CHECK(total == 24000);
    renderer.locate(total + 5000);
    CHECK(renderer.positionFrames() == total);
    std::vector<float> scratch(16, 0.0f);
    CHECK(renderer.renderBlock(std::span<float>(scratch), 8) == 0);
    renderer.locate(0);
    const std::vector<float> actual = drainRenderer(renderer, kBlockSize);
    checkVectorEquals(actual, offline.interleaved);

    // locate(total + 5000) and locate(total) restore the same clamped state (last
    // GainPoint = 0 at 6000), verified by probing one frame before the end.
    Renderer viaTotal(snapshot);
    viaTotal.prepare(config);
    viaTotal.locate(total);
    viaTotal.locate(total - 1);
    Renderer viaOver(snapshot);
    viaOver.prepare(config);
    viaOver.locate(total + 5000);
    viaOver.locate(total - 1);
    const std::vector<float> a = drainRenderer(viaTotal, kBlockSize);
    const std::vector<float> b = drainRenderer(viaOver, kBlockSize);
    CHECK(a.size() == 2);
    checkVectorEquals(a, b);
    CHECK(a[0] == 0.0f);
    CHECK(a[1] == 0.0f);
}

TEST_CASE(rendererLocateStepsFromRestoredGainWithPendingEvent) {
    // CC7=64 at 6000, CC7=0 at 12000. locate(12000) restores volume 64/127; the pending
    // CC7=0 at 12000 sets target 0 and the first step is g = T * (1 - a).
    RenderSnapshot snapshot;
    snapshot.tempoMap = {{0, 500000}};
    snapshot.tracks = {makeTrack()};
    snapshot.events = {
        controlEvent(240, 0, 0, 7, 64),
        controlEvent(480, 0, 0, 7, 0),
        noteEvent(480, RenderEventKind::NoteOn, 0, 60, 127, 1),
        noteEvent(960, RenderEventKind::NoteOff, 0, 60, 127, 1),
    };
    const double target = 64.0 / 127.0;
    const double a = gainSmoothing(kSampleRate);
    Renderer renderer(snapshot);
    renderer.prepare({kSampleRate, kBlockSize});
    renderer.locate(12000);
    const std::vector<float> actual = drainRenderer(renderer, kBlockSize);
    // Voice local frame at absolute 12001 is 1; the pending event at 12000 already took
    // one step toward 0, so 12001 is the second step: target + (1-a)(g1 - target) with
    // g1 = T + a(0 - T) = T(1 - a).
    const double g1 = target * (1.0 - a);
    const double g2 = 0.0 + (1.0 - a) * (g1 - 0.0);
    checkClose(leftAt(actual, 1), flatVoice(1, 60, 127, kSampleRate) * g2, 1e-7);
    checkClose(leftAt(actual, 0), 0.0, 1e-9);
}

// --- Snapshot switch through PlaybackSession -------------------------------------------

TEST_CASE(rendererSnapshotSwitchRestoresNewSnapshotChannelGain) {
    // Old snapshot: CC7=64 at tick 0 (converged). New snapshot: CC7=0 at tick 0 and a note
    // starting at tick 48 (frame 1200, the switch position). Switching at 1200 restores
    // gain 0 from the new snapshot's point table, so the note is silent.
    RenderSnapshot oldSnapshot;
    oldSnapshot.tempoMap = {{0, 500000}};
    oldSnapshot.tracks = {makeTrack()};
    oldSnapshot.events = {
        controlEvent(0, 0, 0, 7, 64),
        noteEvent(0, RenderEventKind::NoteOn, 0, 60, 127, 1),
        noteEvent(960, RenderEventKind::NoteOff, 0, 60, 127, 1),
    };
    RenderSnapshot newSnapshot;
    newSnapshot.tempoMap = {{0, 500000}};
    newSnapshot.tracks = {makeTrack()};
    newSnapshot.events = {
        controlEvent(0, 0, 0, 7, 0),
        noteEvent(48, RenderEventKind::NoteOn, 0, 69, 127, 2),
        noteEvent(960, RenderEventKind::NoteOff, 0, 69, 127, 2),
    };
    const RenderConfig config{kSampleRate, kBlockSize};
    PlaybackSession session(oldSnapshot, config);
    session.play();
    const std::vector<float> before = streamPlayback(session, 1200, 128);
    CHECK(session.positionFrames() == 1200);
    checkClose(leftAt(before, 1199),
               flatVoice(1199, 60, 127, kSampleRate) *
                   gainAfter(1.0, 64.0 / 127.0, 1200, kSampleRate),
               1e-6);
    session.updateSnapshot(newSnapshot);
    const std::vector<float> after = renderSessionBlock(session, 512);
    CHECK(session.positionFrames() == 1200 + 512);
    for (const float sample : after) {
        CHECK(sample == 0.0f);
    }
    const std::vector<float> rest = streamPlayback(session, 1024, 256);
    for (const float sample : rest) {
        CHECK(sample == 0.0f);
    }
}

TEST_CASE(rendererSnapshotSwitchToDifferentGainValue) {
    // Old snapshot has no control events (unity). New snapshot has CC7=64 at tick 0 and a
    // note starting at the switch frame 1200: locate restores 64/127 directly (no ramp).
    RenderSnapshot oldSnapshot;
    oldSnapshot.tempoMap = {{0, 500000}};
    oldSnapshot.tracks = {makeTrack()};
    oldSnapshot.events = {
        noteEvent(0, RenderEventKind::NoteOn, 0, 60, 127, 1),
        noteEvent(960, RenderEventKind::NoteOff, 0, 60, 127, 1),
    };
    RenderSnapshot newSnapshot;
    newSnapshot.tempoMap = {{0, 500000}};
    newSnapshot.tracks = {makeTrack()};
    newSnapshot.events = {
        controlEvent(0, 0, 0, 7, 64),
        noteEvent(48, RenderEventKind::NoteOn, 0, 69, 127, 2),
        noteEvent(960, RenderEventKind::NoteOff, 0, 69, 127, 2),
    };
    const double target = 64.0 / 127.0;
    const RenderConfig config{kSampleRate, kBlockSize};
    PlaybackSession session(oldSnapshot, config);
    session.play();
    const std::vector<float> before = streamPlayback(session, 1200, 128);
    checkClose(leftAt(before, 1199), flatVoice(1199, 60, 127, kSampleRate), 1e-7);
    session.updateSnapshot(newSnapshot);
    const std::vector<float> after = streamPlayback(session, 1024, 256);
    CHECK(session.positionFrames() == 1200 + 1024);
    checkClose(leftAt(after, 1), flatVoice(1, 69, 127, kSampleRate) * target, 1e-7);
    checkClose(leftAt(after, 100), flatVoice(100, 69, 127, kSampleRate) * target, 1e-7);
}

TEST_CASE(rendererSnapshotSwitchFromControlToPlainRestoresUnityGain) {
    // Old snapshot: CC7=0 at tick 0. New snapshot: no control events, note starting at the
    // switch frame 1200. locate restores gain 1.0 so the note is heard at unity.
    RenderSnapshot oldSnapshot;
    oldSnapshot.tempoMap = {{0, 500000}};
    oldSnapshot.tracks = {makeTrack()};
    oldSnapshot.events = {
        controlEvent(0, 0, 0, 7, 0),
        noteEvent(0, RenderEventKind::NoteOn, 0, 60, 127, 1),
        noteEvent(960, RenderEventKind::NoteOff, 0, 60, 127, 1),
    };
    RenderSnapshot newSnapshot;
    newSnapshot.tempoMap = {{0, 500000}};
    newSnapshot.tracks = {makeTrack()};
    newSnapshot.events = {
        noteEvent(48, RenderEventKind::NoteOn, 0, 69, 127, 2),
        noteEvent(960, RenderEventKind::NoteOff, 0, 69, 127, 2),
    };
    const RenderConfig config{kSampleRate, kBlockSize};
    PlaybackSession session(oldSnapshot, config);
    session.play();
    const std::vector<float> before = streamPlayback(session, 1200, 128);
    // Old snapshot is mid-decay toward 0: frame f has taken f + 1 steps.
    checkClose(leftAt(before, 600),
               flatVoice(600, 60, 127, kSampleRate) * gainAfter(1.0, 0.0, 601, kSampleRate),
               1e-7);
    checkClose(leftAt(before, 1199),
               flatVoice(1199, 60, 127, kSampleRate) * gainAfter(1.0, 0.0, 1200, kSampleRate),
               1e-7);
    session.updateSnapshot(newSnapshot);
    const std::vector<float> after = streamPlayback(session, 1024, 256);
    CHECK(session.positionFrames() == 1200 + 1024);
    checkClose(leftAt(after, 1), flatVoice(1, 69, 127, kSampleRate), 1e-7);
    checkClose(leftAt(after, 100), flatVoice(100, 69, 127, kSampleRate), 1e-7);
}

TEST_CASE(rendererSnapshotSwitchSmoothsFromRestoredStateOnPendingEvent) {
    // New snapshot: CC7=0 at tick 0, CC7=64 and NoteOn at tick 48 (frame 1200, the switch
    // sample). locate(1200) restores gain 0 (from CC7=0); the pending CC7=64 at 1200 then
    // starts smoothing from 0, so frame 1201 shows step a * T (not a step from 1.0).
    RenderSnapshot oldSnapshot;
    oldSnapshot.tempoMap = {{0, 500000}};
    oldSnapshot.tracks = {makeTrack()};
    oldSnapshot.events = {
        controlEvent(0, 0, 0, 7, 64),
        noteEvent(0, RenderEventKind::NoteOn, 0, 60, 127, 1),
        noteEvent(960, RenderEventKind::NoteOff, 0, 60, 127, 1),
    };
    RenderSnapshot newSnapshot;
    newSnapshot.tempoMap = {{0, 500000}};
    newSnapshot.tracks = {makeTrack()};
    newSnapshot.events = {
        controlEvent(0, 0, 0, 7, 0),
        controlEvent(48, 0, 0, 7, 64),
        noteEvent(48, RenderEventKind::NoteOn, 0, 69, 127, 2),
        noteEvent(960, RenderEventKind::NoteOff, 0, 69, 127, 2),
    };
    const double target = 64.0 / 127.0;
    const double a = gainSmoothing(kSampleRate);
    const RenderConfig config{kSampleRate, kBlockSize};
    PlaybackSession session(oldSnapshot, config);
    session.play();
    (void)streamPlayback(session, 1200, 128);
    session.updateSnapshot(newSnapshot);
    const std::vector<float> after = streamPlayback(session, 1024, 256);
    // Sample 1200 (local 0, silent) applies CC7=64 from restored gain 0 -> g = a * T.
    // Sample 1201 is local frame 1: g1 = a * T, g2 = T + (1 - a)(g1 - T).
    const double g1 = a * target;
    const double g2 = target + (1.0 - a) * (g1 - target);
    checkClose(leftAt(after, 1), flatVoice(1, 69, 127, kSampleRate) * g2, 1e-7);
    checkClose(leftAt(after, 2),
               flatVoice(2, 69, 127, kSampleRate) * (target + (1.0 - a) * (g2 - target)), 1e-7);
}

// --- prepare validation ----------------------------------------------------------------

TEST_CASE(rendererPrepareRejectsOutOfRangeControlEvents) {
    const RenderSnapshot good = notedSnapshot(0, {controlEvent(240, 0, 0, 7, 64)});
    {
        Renderer renderer(good);
        CHECK(!throwsInvalidArgument([&] { renderer.prepare({kSampleRate, kBlockSize}); }));
    }
    const auto rejectsWithControl = [&good](RenderEvent control) {
        RenderSnapshot snapshot = good;
        snapshot.events = {good.events[0], good.events[1], control};
        Renderer renderer(snapshot);
        return throwsInvalidArgument([&] { renderer.prepare({kSampleRate, kBlockSize}); });
    };
    // Controller not in {7, 11, 64}.
    CHECK(rejectsWithControl(controlEvent(240, 0, 0, 1, 64)));
    CHECK(rejectsWithControl(controlEvent(240, 0, 0, 74, 64)));
    CHECK(rejectsWithControl(controlEvent(240, 0, 0, -1, 64)));
    CHECK(rejectsWithControl(controlEvent(240, 0, 0, 128, 64)));
    // Value out of 0..127 for the consumed controllers.
    CHECK(rejectsWithControl(controlEvent(240, 0, 0, 7, 128)));
    CHECK(rejectsWithControl(controlEvent(240, 0, 0, 7, -1)));
    CHECK(rejectsWithControl(controlEvent(240, 0, 0, 11, 128)));
    CHECK(rejectsWithControl(controlEvent(240, 0, 0, 64, -1)));
    CHECK(rejectsWithControl(controlEvent(240, 0, 0, 11, -1)));
    CHECK(rejectsWithControl(controlEvent(240, 0, 0, 64, 128)));
    // Channel out of 0..15.
    CHECK(rejectsWithControl(controlEvent(240, 0, 16, 7, 64)));
    CHECK(rejectsWithControl(controlEvent(240, 0, -1, 7, 64)));
    CHECK(rejectsWithControl(controlEvent(240, 0, 16, 64, 127)));
    CHECK(rejectsWithControl(controlEvent(240, 0, 16, 11, 64)));
    // Track index equal to tracks.size().
    CHECK(rejectsWithControl(controlEvent(240, 1, 0, 7, 64)));
    // Pitch Bend value out of 0..16383, channel and track out of range.
    CHECK(rejectsWithControl(bendEvent(240, 0, 0, 16384)));
    CHECK(rejectsWithControl(bendEvent(240, 0, 0, -1)));
    CHECK(rejectsWithControl(bendEvent(240, 0, 16, 8192)));
    CHECK(rejectsWithControl(bendEvent(240, 1, 0, 8192)));
    // Note channels are range-checked too (defensive against hand-built snapshots).
    {
        RenderSnapshot snapshot = good;
        snapshot.events[0].channel = 16;
        Renderer renderer(snapshot);
        CHECK(throwsInvalidArgument([&] { renderer.prepare({kSampleRate, kBlockSize}); }));
    }
    {
        RenderSnapshot snapshot = good;
        snapshot.events[1].channel = -1;
        Renderer renderer(snapshot);
        CHECK(throwsInvalidArgument([&] { renderer.prepare({kSampleRate, kBlockSize}); }));
    }
    // Boundary values are accepted.
    RenderSnapshot boundary = good;
    boundary.events = {
        boundary.events[0],
        boundary.events[1],
        controlEvent(0, 0, 0, 7, 0),
        controlEvent(0, 0, 15, 11, 127),
        controlEvent(0, 0, 15, 64, 127),
        bendEvent(0, 0, 0, 0),
        bendEvent(0, 0, 15, 16383),
    };
    Renderer boundaryRenderer(boundary);
    CHECK(!throwsInvalidArgument([&] { boundaryRenderer.prepare({kSampleRate, kBlockSize}); }));
}

TEST_CASE(rendererPrepareFailureKeepsPriorPreparedState) {
    // The renderer keeps a reference to the snapshot, so mutating it after a successful
    // prepare exercises a failing prepare() on an already-prepared renderer.
    RenderSnapshot snapshot = notedSnapshot(0, {controlEvent(240, 0, 0, 7, 64)});
    Renderer renderer(snapshot);
    renderer.prepare({kSampleRate, kBlockSize});
    const std::size_t totalBefore = renderer.totalFrames();
    const std::uint64_t tickFrameBefore = renderer.frameForTick(480);
    // Render through the CC7 event so the voice and the channel gain state are non-trivial.
    const OfflineRenderResult reference = renderOffline(snapshot, {kSampleRate, kBlockSize});
    CHECK(reference.frameCount == 24000);
    std::vector<float> block(512 * 2, 0.0f);
    for (int i = 0; i < 14; ++i) {
        CHECK(renderer.renderBlock(std::span<float>(block), 512) == 512);
    }
    CHECK(renderer.positionFrames() == 7168);
    const std::uint64_t positionBefore = renderer.positionFrames();

    // Corrupt the snapshot after prepare: controller 1 is not consumed.
    snapshot.events[2].controller = 1;
    CHECK(throwsInvalidArgument([&] { renderer.prepare({kSampleRate, kBlockSize}); }));
    CHECK(renderer.positionFrames() == positionBefore);
    CHECK(renderer.totalFrames() == totalBefore);
    CHECK(renderer.frameForTick(480) == tickFrameBefore);

    // The preserved prepared state (schedule, voice pool, channel gain, cursor) renders
    // exactly like the untouched offline render for every remaining frame.
    const std::vector<float> rest = drainRenderer(renderer, kBlockSize);
    const std::vector<float> expected(reference.interleaved.begin() + 7168 * 2,
                                      reference.interleaved.end());
    checkVectorEquals(rest, expected);

    // The old gain point table also survives a failing prepare: locate() past the CC7
    // event must still restore 64/127 rather than 1.0.
    RenderSnapshot locatedSnapshot = notedSnapshot(0, {controlEvent(240, 0, 0, 7, 64)});
    locatedSnapshot.events.push_back(noteEvent(400, RenderEventKind::NoteOn, 0, 60, 127, 2));
    locatedSnapshot.events.push_back(noteEvent(960, RenderEventKind::NoteOff, 0, 60, 127, 2));
    Renderer located(locatedSnapshot);
    located.prepare({kSampleRate, kBlockSize});
    locatedSnapshot.events[2].controller = 1;
    CHECK(throwsInvalidArgument([&] { located.prepare({kSampleRate, kBlockSize}); }));
    located.locate(10000);
    const std::vector<float> afterLocate = drainRenderer(located, kBlockSize);
    const double target = 64.0 / 127.0;
    // The NoteOn at tick 400 (frame 10000) is pending at locate position 10000; its first
    // audible frame (local frame 1) is scaled by the restored 64/127.
    CHECK(afterLocate.size() == static_cast<std::size_t>(24000 - 10000) * 2);
    checkClose(leftAt(afterLocate, 1), flatVoice(1, 60, 127, kSampleRate) * target, 1e-6);
    checkClose(leftAt(afterLocate, 100), flatVoice(100, 60, 127, kSampleRate) * target, 1e-6);
}

TEST_CASE(rendererPrepareAcceptsBuiltSnapshotControls) {
    // buildRenderSnapshot output with all four control kinds never throws prepare() and
    // keeps the v0.5 totalFrames rule (last NoteOff + release; control events add nothing).
    Project project;
    project.tempoMap = {{0, 500000}};
    project.timeSignatures = {{0, 4, 4}};
    Track coreTrack = makeCoreTrack("t1", "Track");
    Clip clip;
    clip.id = "c1";
    clip.lengthTicks = 1920;
    clip.notes = {Note{"n1", 60, 100, 0, 0, 720}};
    clip.controlEvents = {
        ControlEvent{"e1", 0, ControlEventType::ControlChange, 0, 7, 64, 0},
        ControlEvent{"e2", 120, ControlEventType::ControlChange, 0, 11, 100, 0},
        ControlEvent{"e3", 240, ControlEventType::ControlChange, 0, 64, 127, 0},
        ControlEvent{"e4", 360, ControlEventType::PitchBend, 0, 0, 8192, 0},
        ControlEvent{"e5", 480, ControlEventType::ControlChange, 15, 7, 0, 0},
    };
    coreTrack.clips = {clip};
    project.tracks = {coreTrack};
    const RenderSnapshot snapshot = buildRenderSnapshot(project);
    CHECK(snapshot.events.size() == 7);
    Renderer renderer(snapshot);
    CHECK(!throwsInvalidArgument([&] { renderer.prepare({kSampleRate, kBlockSize}); }));
    CHECK(renderer.totalFrames() == 18000 + 2400);
    const OfflineRenderResult result = renderOffline(snapshot, {kSampleRate, kBlockSize});
    CHECK(result.frameCount == 20400);

    // Built project with CC7=64 and CC11=100 on the note's channel vs the same project
    // without controls: once settled, the ratio is (64/127) * (100/127).
    Project plain = project;
    plain.tracks[0].clips[0].controlEvents.clear();
    const RenderSnapshot plainSnapshot = buildRenderSnapshot(plain);
    const OfflineRenderResult plainResult =
        renderOffline(plainSnapshot, {kSampleRate, kBlockSize});
    // Frame 20000 is inside the note (onset 0, NoteOff 18000); CC7/CC11 at 0 have settled.
    const std::size_t probe = 20000;
    CHECK(std::fabs(leftAt(plainResult, probe)) > 1e-5);
    checkClose(leftAt(result, probe),
               leftAt(plainResult, probe) * (64.0 / 127.0) * (100.0 / 127.0), 1e-6);
}

// --- Determinism, block size, totalFrames ---------------------------------------------

TEST_CASE(rendererControlEventsBlockSizeIndependentAndDeterministic) {
    // Two voices on channels 0 and 1, each driven by CC7/CC11 events on both channels.
    std::vector<RenderEvent> events = {
        noteEvent(0, RenderEventKind::NoteOn, 0, 60, 127, 1),
        noteEvent(0, RenderEventKind::NoteOn, 0, 69, 127, 2),
        controlEvent(120, 0, 0, 7, 64),
        controlEvent(180, 0, 1, 11, 100),
        controlEvent(240, 0, 0, 11, 100),
        controlEvent(360, 0, 1, 7, 0),
        controlEvent(480, 0, 0, 7, 127),
        controlEvent(600, 0, 1, 11, 0),
        controlEvent(720, 0, 0, 11, 64),
        noteEvent(960, RenderEventKind::NoteOff, 0, 60, 127, 1),
        noteEvent(960, RenderEventKind::NoteOff, 0, 69, 127, 2),
    };
    events[0].channel = 0;
    events[1].channel = 1;
    events[9].channel = 0;
    events[10].channel = 1;
    const RenderSnapshot snapshot = singleTrackSnapshot(std::move(events));
    const OfflineRenderResult r32 = renderOffline(snapshot, {kSampleRate, 32});
    const OfflineRenderResult r64 = renderOffline(snapshot, {kSampleRate, 64});
    const OfflineRenderResult r512 = renderOffline(snapshot, {kSampleRate, 512});
    CHECK(r32.frameCount == 24000);
    CHECK(r64.frameCount == 24000);
    CHECK(r512.frameCount == 24000);
    CHECK(r32.interleaved == r64.interleaved);
    CHECK(r32.interleaved == r512.interleaved);
    const OfflineRenderResult again = renderOffline(snapshot, {kSampleRate, 512});
    CHECK(std::memcmp(again.interleaved.data(), r512.interleaved.data(),
                      r512.interleaved.size() * sizeof(float)) == 0);
}

TEST_CASE(rendererControlEventsDoNotChangeTotalFrames) {
    const RenderSnapshot plain = notedSnapshot(0);
    RenderSnapshot controlled = notedSnapshot(0);
    controlled.events.push_back(controlEvent(0, 0, 0, 7, 64));
    controlled.events.push_back(controlEvent(480, 0, 0, 11, 0));
    controlled.events.push_back(controlEvent(960, 0, 0, 7, 0));
    Renderer plainRenderer(plain);
    plainRenderer.prepare({kSampleRate, kBlockSize});
    Renderer controlledRenderer(controlled);
    controlledRenderer.prepare({kSampleRate, kBlockSize});
    CHECK(controlledRenderer.totalFrames() == plainRenderer.totalFrames());
    CHECK(controlledRenderer.totalFrames() == 24000);

    // Control events alone (no notes) produce no frames.
    const RenderSnapshot controlsOnly = singleTrackSnapshot({
        controlEvent(0, 0, 0, 7, 64),
        controlEvent(240, 0, 0, 11, 0),
    });
    Renderer emptyRenderer(controlsOnly);
    emptyRenderer.prepare({kSampleRate, kBlockSize});
    CHECK(emptyRenderer.totalFrames() == 0);
    const OfflineRenderResult emptyResult = renderOffline(controlsOnly, {kSampleRate, kBlockSize});
    CHECK(emptyResult.frameCount == 0);
    CHECK(emptyResult.interleaved.empty());
}

TEST_CASE(rendererControlEventsMultiplyWithTrackGain) {
    // Track gain 0.5 multiplies the channel gain: settled output = voice * 0.5 * 64/127.
    RenderTrack track = makeTrack(0.5, 0.0, true, kFlatPreset);
    const RenderSnapshot snapshot = makeSnapshot(
        {track},
        {
            noteEvent(0, RenderEventKind::NoteOn, 0, 60, 127, 1),
            controlEvent(0, 0, 0, 7, 64),
            noteEvent(960, RenderEventKind::NoteOff, 0, 60, 127, 1),
        });
    const OfflineRenderResult result = renderOffline(snapshot, {kSampleRate, kBlockSize});
    const std::size_t settled = 20000;
    const double expected = flatVoice(settled, 60, 127, kSampleRate) * 0.5 * (64.0 / 127.0);
    checkClose(leftAt(result, settled), expected, 1e-6);
    checkClose(rightAt(result, settled), expected, 1e-6);
}

TEST_CASE(rendererCc7SmallValueUsesFloatingDivision) {
    // CC7=1 -> 1/127 (0.00787...), not integer 0: the output stays non-zero after settling.
    const RenderSnapshot snapshot = notedSnapshot(0, {controlEvent(0, 0, 0, 7, 1)});
    const OfflineRenderResult result = renderOffline(snapshot, {kSampleRate, kBlockSize});
    const std::size_t settled = 20000;
    checkClose(leftAt(result, settled),
               flatVoice(settled, 60, 127, kSampleRate) * (1.0 / 127.0), 1e-7);
    CHECK(std::fabs(leftAt(result, settled)) > 1e-5);
}

TEST_CASE(rendererCc7ZeroOnNoteOnSampleThenRestoreBeforeNoteOff) {
    // CC7=0 and NoteOn at frame 6000 (tick 240), CC7=127 at frame 12000 (tick 480), NoteOff
    // at 24000. Sample 6000 is phase 0; the note's first audible frame 6001 shows the second
    // step (1 - a)^2, and after the restore the voice returns to unity before NoteOff.
    RenderSnapshot snapshot;
    snapshot.tempoMap = {{0, 500000}};
    snapshot.tracks = {makeTrack()};
    snapshot.events = {
        controlEvent(240, 0, 0, 7, 0),
        noteEvent(240, RenderEventKind::NoteOn, 0, 60, 127, 1),
        controlEvent(480, 0, 0, 7, 127),
        noteEvent(960, RenderEventKind::NoteOff, 0, 60, 127, 1),
    };
    const double a = gainSmoothing(kSampleRate);
    const OfflineRenderResult result = renderOffline(snapshot, {kSampleRate, kBlockSize});
    CHECK(result.frameCount == 24000);
    checkClose(leftAt(result, 6001), flatVoice(1, 60, 127, kSampleRate) * (1.0 - a) * (1.0 - a),
               1e-7);
    // The note's local frame at 23999 is 23999 - 6000 = 17999.
    checkClose(leftAt(result, 23999), flatVoice(17999, 60, 127, kSampleRate), 1e-7);
}

// --- CC64 sustain pedal ----------------------------------------------------------------

// Built-in default preset: attack 240, decay 3840, sustain 0.70, release 2400 at 48 kHz.
const SynthPreset kPedalPreset{Waveform::Sine, 0.005, 0.080, 0.70, 0.050, 0.0};
constexpr std::size_t kPedalReleaseSamples = 2400;

// Unreleased envelope of `preset` at voice age `age` (same ADSR as the renderer).
double pedalEnvelope(std::size_t age, const SynthPreset& preset = kPedalPreset) {
    const auto attack = static_cast<std::size_t>(std::llround(preset.attackSeconds * kSampleRate));
    const auto decay = static_cast<std::size_t>(std::llround(preset.decaySeconds * kSampleRate));
    if (age < attack) {
        return static_cast<double>(age) / static_cast<double>(attack);
    }
    if (age < attack + decay) {
        return 1.0 - (1.0 - preset.sustainLevel) * static_cast<double>(age - attack) /
                         static_cast<double>(decay);
    }
    return preset.sustainLevel;
}

// Voice output while unreleased: absolute frame `frame`, voice onset `onsetFrame`.
double pedalVoiceAt(std::size_t onsetFrame, std::size_t frame, int pitch, int velocity) {
    const std::size_t age = frame - onsetFrame;
    return std::sin(static_cast<double>(age) * phaseIncrement(pitch, kSampleRate)) *
           (static_cast<double>(velocity) / 127.0 * 0.1) * pedalEnvelope(age);
}

// Voice output while releasing: release began at `releasePointFrame` with the envelope
// level captured at that frame, and the stored release lasts kPedalReleaseSamples.
double releasedVoiceAt(std::size_t onsetFrame, std::size_t releasePointFrame,
                       std::size_t releaseAge, int pitch, int velocity) {
    const double releaseStart = pedalEnvelope(releasePointFrame - onsetFrame);
    const double envelope = releaseStart *
                            static_cast<double>(kPedalReleaseSamples - releaseAge) /
                            static_cast<double>(kPedalReleaseSamples);
    return std::sin(static_cast<double>(releasePointFrame + releaseAge - onsetFrame) *
                    phaseIncrement(pitch, kSampleRate)) *
           (static_cast<double>(velocity) / 127.0 * 0.1) * envelope;
}

RenderEvent noteEventOn(int channel, Tick tick, RenderEventKind kind, std::size_t trackIndex,
                        int pitch, int velocity, std::uint32_t noteInstance) {
    RenderEvent event = noteEvent(tick, kind, trackIndex, pitch, velocity, noteInstance);
    event.channel = channel;
    return event;
}

// Prepares a renderer, locates to startFrame and drains it; locate restores pedal state
// from the point table, which a plain renderOffline would not expose separately.
std::vector<float> renderFrom(const RenderSnapshot& snapshot, std::size_t startFrame) {
    Renderer renderer(snapshot);
    renderer.prepare({kSampleRate, kBlockSize});
    renderer.locate(startFrame);
    return drainRenderer(renderer, kBlockSize);
}

TEST_CASE(rendererPedalSustainsNoteOffUntilReleased) {
    // CC64=127 at tick 240 (frame 6000), NoteOff at tick 480 (frame 12000), CC64=0 at tick
    // 720 (frame 18000). The sustained voice keeps its age-based envelope past the NoteOff
    // and then releases for 2400 samples to 20400 (docs/data-models.md 12.7).
    const RenderSnapshot released = singleTrackSnapshot({
        noteEvent(0, RenderEventKind::NoteOn, 0, 60, 127, 1),
        controlEvent(240, 0, 0, 64, 127),
        noteEvent(480, RenderEventKind::NoteOff, 0, 60, 127, 1),
        controlEvent(720, 0, 0, 64, 0),
    }, kPedalPreset);
    const RenderSnapshot unpedaled = singleTrackSnapshot({
        noteEvent(0, RenderEventKind::NoteOn, 0, 60, 127, 1),
        noteEvent(480, RenderEventKind::NoteOff, 0, 60, 127, 1),
    }, kPedalPreset);
    const OfflineRenderResult withPedal = renderOffline(released, {kSampleRate, kBlockSize});
    const OfflineRenderResult plain = renderOffline(unpedaled, {kSampleRate, kBlockSize});
    CHECK(withPedal.frameCount == 18000 + kPedalReleaseSamples);
    CHECK(plain.frameCount == 12000 + kPedalReleaseSamples);
    for (std::size_t frame = 0; frame < 12000; ++frame) {
        CHECK(withPedal.interleaved[frame * 2] == plain.interleaved[frame * 2]);
    }
    // From the sample after NoteOff on the pedal render differs from the unpedaled one and
    // keeps sounding up to the release point (at the NoteOff sample both still hold the
    // same captured envelope level).
    CHECK(withPedal.interleaved[12000 * 2] == plain.interleaved[12000 * 2]);
    CHECK(withPedal.interleaved[12001 * 2] != plain.interleaved[12001 * 2]);
    checkClose(leftAt(withPedal, 12000), pedalVoiceAt(0, 12000, 60, 127), 1e-7);
    checkClose(leftAt(withPedal, 17000), pedalVoiceAt(0, 17000, 60, 127), 1e-7);
    checkClose(leftAt(withPedal, 18000), releasedVoiceAt(0, 18000, 0, 60, 127), 1e-7);
    checkClose(leftAt(withPedal, 19200), releasedVoiceAt(0, 18000, 1200, 60, 127), 1e-7);
    CHECK(leftAt(withPedal, 18000 + kPedalReleaseSamples - 1) != 0.0);
    CHECK(rightAt(withPedal, 17000) == static_cast<float>(leftAt(withPedal, 17000)));
}

TEST_CASE(rendererPedalThresholdIsSixtyFour) {
    const auto renderPress = [](int pressValue) {
        return renderOffline(
            singleTrackSnapshot({
                noteEvent(0, RenderEventKind::NoteOn, 0, 60, 127, 1),
                controlEvent(240, 0, 0, 64, pressValue),
                noteEvent(480, RenderEventKind::NoteOff, 0, 60, 127, 1),
                controlEvent(720, 0, 0, 64, 0),
            }, kPedalPreset),
            {kSampleRate, kBlockSize});
    };
    // value 64 presses: the NoteOff at 12000 is sustained to the release at 18000.
    const OfflineRenderResult down = renderPress(64);
    CHECK(down.frameCount == 18000 + kPedalReleaseSamples);
    checkClose(leftAt(down, 15000), pedalVoiceAt(0, 15000, 60, 127), 1e-7);
    // value 63 does not press: the NoteOff at 12000 releases normally.
    const OfflineRenderResult up = renderPress(63);
    CHECK(up.frameCount == 12000 + kPedalReleaseSamples);
    checkClose(leftAt(up, 13000), releasedVoiceAt(0, 12000, 1000, 60, 127), 1e-7);

    // A later CC64=64 does not release a down pedal; only a value below 64 lifts it.
    const OfflineRenderResult stillDown = renderOffline(
        singleTrackSnapshot({
            noteEvent(0, RenderEventKind::NoteOn, 0, 60, 127, 1),
            controlEvent(240, 0, 0, 64, 127),
            controlEvent(360, 0, 0, 64, 64),
            noteEvent(480, RenderEventKind::NoteOff, 0, 60, 127, 1),
            controlEvent(720, 0, 0, 64, 63),
        }, kPedalPreset),
        {kSampleRate, kBlockSize});
    CHECK(stillDown.frameCount == 18000 + kPedalReleaseSamples);
    checkClose(leftAt(stillDown, 15000), pedalVoiceAt(0, 15000, 60, 127), 1e-7);
}

TEST_CASE(rendererPedalSameSampleEventsAppliedInOrderNotMerged) {
    // Hand-built order [127, 0, 127] at tick 600 (frame 15000): the NoteOff at 12000 was
    // held by the press at tick 0. First 127 keeps it down; the 0 settles the held NoteOff
    // at 15000 (releasing the voice, lastRelease = 15000); the final 127 presses again with
    // nothing held, so the fallback scan adds no synthetic event.
    RenderSnapshot snapshot = singleTrackSnapshot({
        noteEvent(0, RenderEventKind::NoteOn, 0, 60, 127, 1),
        controlEvent(0, 0, 0, 64, 127),
        noteEvent(480, RenderEventKind::NoteOff, 0, 60, 127, 1),
        controlEvent(600, 0, 0, 64, 127),
        controlEvent(600, 0, 0, 64, 0),
        controlEvent(600, 0, 0, 64, 127),
    }, kPedalPreset);
    Renderer renderer(snapshot);
    renderer.prepare({kSampleRate, kBlockSize});
    CHECK(renderer.totalFrames() == 15000 + kPedalReleaseSamples);
    const OfflineRenderResult result = renderOffline(snapshot, {kSampleRate, kBlockSize});
    CHECK(result.frameCount == 15000 + kPedalReleaseSamples);
    // Kept sounding up to 15000 (the NoteOff at 12000 was sustained).
    checkClose(leftAt(result, 14999), pedalVoiceAt(0, 14999, 60, 127), 1e-7);
    // The 0 releases the sustained voice at 15000.
    checkClose(leftAt(result, 15000), releasedVoiceAt(0, 15000, 0, 60, 127), 1e-7);
    checkClose(leftAt(result, 16000), releasedVoiceAt(0, 15000, 1000, 60, 127), 1e-7);

    // The final 127 leaves pedalDown true: a NoteOn at 15001 and NoteOff at 18000 are
    // sustained beyond 18000 (no lift follows), and the fallback lift lands at 18000.
    RenderSnapshot afterSequence = singleTrackSnapshot({
        noteEvent(0, RenderEventKind::NoteOn, 0, 60, 127, 1),
        controlEvent(0, 0, 0, 64, 127),
        noteEvent(480, RenderEventKind::NoteOff, 0, 60, 127, 1),
        controlEvent(600, 0, 0, 64, 127),
        controlEvent(600, 0, 0, 64, 0),
        controlEvent(600, 0, 0, 64, 127),
        noteEvent(601, RenderEventKind::NoteOn, 0, 67, 127, 2),
        noteEvent(720, RenderEventKind::NoteOff, 0, 67, 127, 2),
    }, kPedalPreset);
    Renderer afterRenderer(afterSequence);
    afterRenderer.prepare({kSampleRate, kBlockSize});
    CHECK(afterRenderer.totalFrames() == 18000 + kPedalReleaseSamples);
    const OfflineRenderResult after = renderOffline(afterSequence, {kSampleRate, kBlockSize});
    // The first voice's release ends at 17400; from there only the second voice remains,
    // held (unreleased envelope) until the synthetic lift at 18000.
    checkClose(leftAt(after, 17500), pedalVoiceAt(15025, 17500, 67, 127), 1e-7);
    checkClose(leftAt(after, 18000), releasedVoiceAt(15025, 18000, 0, 67, 127), 1e-7);
}

TEST_CASE(rendererPedalChannelIsolation) {
    // Channel 0: CC64=127@6000 holds its NoteOff@12000 until CC64=0@18000. Channel 1 has
    // no pedal press, so its NoteOff@12000 releases normally.
    const RenderSnapshot snapshot = makeSnapshot(
        {makeTrack(1.0, 0.0, true, kPedalPreset)},
        {
            noteEventOn(0, 0, RenderEventKind::NoteOn, 0, 60, 127, 1),
            noteEventOn(1, 0, RenderEventKind::NoteOn, 0, 69, 127, 2),
            controlEvent(240, 0, 0, 64, 127),
            noteEventOn(0, 480, RenderEventKind::NoteOff, 0, 60, 127, 1),
            noteEventOn(1, 480, RenderEventKind::NoteOff, 0, 69, 127, 2),
            controlEvent(720, 0, 0, 64, 0),
        });
    const OfflineRenderResult result = renderOffline(snapshot, {kSampleRate, kBlockSize});
    CHECK(result.frameCount == 18000 + kPedalReleaseSamples);
    // At 13000 channel 0 is still sustained while channel 1 is releasing.
    checkClose(leftAt(result, 13000),
               pedalVoiceAt(0, 13000, 60, 127) + releasedVoiceAt(0, 12000, 1000, 69, 127),
               1e-7);
    // Channel 1's release ends at 14400; after that only the sustained channel 0 voice.
    checkClose(leftAt(result, 15000), pedalVoiceAt(0, 15000, 60, 127), 1e-7);
    checkClose(leftAt(result, 18000), releasedVoiceAt(0, 18000, 0, 60, 127), 1e-7);

    // Channel 0's pedal press does not sustain a NoteOff on channel 1: totalFrames and
    // the release point follow channel 1's NoteOff at 12000.
    const RenderSnapshot other = singleTrackSnapshot({
        noteEventOn(1, 0, RenderEventKind::NoteOn, 0, 69, 127, 1),
        controlEvent(240, 0, 0, 64, 127),
        noteEventOn(1, 480, RenderEventKind::NoteOff, 0, 69, 127, 1),
    }, kPedalPreset);
    const OfflineRenderResult isolated = renderOffline(other, {kSampleRate, kBlockSize});
    CHECK(isolated.frameCount == 12000 + kPedalReleaseSamples);
    checkClose(leftAt(isolated, 12000), releasedVoiceAt(0, 12000, 0, 69, 127), 1e-7);
    checkClose(leftAt(isolated, 13000), releasedVoiceAt(0, 12000, 1000, 69, 127), 1e-7);
}

TEST_CASE(rendererPedalSharedAcrossTracksOnSameChannel) {
    // Track 0 holds the CC64 events, track 1 the notes on the same channel: channel state
    // is shared, so the NoteOff on track 1 is sustained until track 0 lifts the pedal.
    const RenderSnapshot snapshot = makeSnapshot(
        {makeTrack(1.0, 0.0, true, kFlatPreset), makeTrack(1.0, 0.0, true, kFlatPreset)},
        {
            noteEventOn(0, 0, RenderEventKind::NoteOn, 1, 60, 127, 2),
            controlEvent(240, 0, 0, 64, 127),
            noteEventOn(0, 480, RenderEventKind::NoteOff, 1, 60, 127, 2),
            controlEvent(720, 0, 0, 64, 0),
        });
    const OfflineRenderResult result = renderOffline(snapshot, {kSampleRate, kBlockSize});
    // Flat preset: releaseSamples is 0, so the lift at 18000 ends the voice and the run.
    CHECK(result.frameCount == 18000);
    checkClose(leftAt(result, 17000), flatVoice(17000, 60, 127, kSampleRate), 1e-7);
    CHECK(leftAt(result, 18000 - 1) != 0.0f);
}

TEST_CASE(rendererPedalNeverReleasedUsesProjectEndSample) {
    // Pedal pressed at 6000, never released; the last NoteOff is at tick 480 (frame 12000).
    // prepare treats 12000 as the release point: totalFrames = 12000 + releaseSamples and
    // the voice releases from there instead of being cut off.
    const RenderSnapshot snapshot = singleTrackSnapshot({
        noteEvent(0, RenderEventKind::NoteOn, 0, 60, 127, 1),
        controlEvent(240, 0, 0, 64, 127),
        noteEvent(480, RenderEventKind::NoteOff, 0, 60, 127, 1),
    }, kPedalPreset);
    Renderer renderer(snapshot);
    renderer.prepare({kSampleRate, kBlockSize});
    CHECK(renderer.totalFrames() == 12000 + kPedalReleaseSamples);
    const OfflineRenderResult result = renderOffline(snapshot, {kSampleRate, kBlockSize});
    CHECK(result.frameCount == 12000 + kPedalReleaseSamples);
    checkClose(leftAt(result, 12000), releasedVoiceAt(0, 12000, 0, 60, 127), 1e-7);
    checkClose(leftAt(result, 13000), releasedVoiceAt(0, 12000, 1000, 60, 127), 1e-7);
    checkClose(leftAt(result, 14399), releasedVoiceAt(0, 12000, 2399, 60, 127), 1e-7);
    CHECK(leftAt(result, 14000) != 0.0);

    // A later NoteOff (tick 960, frame 24000) sets the project-end sample.
    const RenderSnapshot later = singleTrackSnapshot({
        noteEventOn(0, 0, RenderEventKind::NoteOn, 0, 60, 127, 1),
        controlEvent(240, 0, 0, 64, 127),
        noteEventOn(0, 480, RenderEventKind::NoteOff, 0, 60, 127, 1),
        noteEventOn(0, 0, RenderEventKind::NoteOn, 0, 69, 127, 2),
        noteEventOn(0, 960, RenderEventKind::NoteOff, 0, 69, 127, 2),
    }, kPedalPreset);
    Renderer laterRenderer(later);
    laterRenderer.prepare({kSampleRate, kBlockSize});
    CHECK(laterRenderer.totalFrames() == 24000 + kPedalReleaseSamples);
}

TEST_CASE(rendererPedalNeverReleasedPerChannelFallback) {
    // Channel 0 latches its NoteOff at 12000 under the pedal; channel 1's NoteOff at 15000
    // is not under any pedal. Only channel 0 gets a synthetic lift, at projectEndSample
    // 15000 (the last NoteOff), so the run ends at 15000 + releaseSamples.
    const RenderSnapshot snapshot = singleTrackSnapshot({
        noteEventOn(0, 0, RenderEventKind::NoteOn, 0, 60, 127, 1),
        controlEvent(240, 0, 0, 64, 127),
        noteEventOn(0, 480, RenderEventKind::NoteOff, 0, 60, 127, 1),
        noteEventOn(1, 0, RenderEventKind::NoteOn, 0, 69, 127, 2),
        noteEventOn(1, 600, RenderEventKind::NoteOff, 0, 69, 127, 2),
    }, kPedalPreset);
    Renderer renderer(snapshot);
    renderer.prepare({kSampleRate, kBlockSize});
    CHECK(renderer.totalFrames() == 15000 + kPedalReleaseSamples);
    const OfflineRenderResult result = renderOffline(snapshot, {kSampleRate, kBlockSize});
    CHECK(result.frameCount == 15000 + kPedalReleaseSamples);
    // Channel 0 still unreleased at 14999 (its NoteOff at 12000 was held).
    checkClose(leftAt(result, 14999),
               pedalVoiceAt(0, 14999, 60, 127) + pedalVoiceAt(0, 14999, 69, 127), 1e-7);
    // Both channels release at 15000: channel 0 via the synthetic lift, channel 1 via its
    // own NoteOff.
    checkClose(leftAt(result, 16000),
               releasedVoiceAt(0, 15000, 1000, 60, 127) +
                   releasedVoiceAt(0, 15000, 1000, 69, 127),
               1e-7);

    // Both channels latch a NoteOff under their own pedal and never lift: prepare appends
    // one synthetic release per channel at projectEndSample (12000), releasing both voices.
    const RenderSnapshot both = singleTrackSnapshot({
        noteEventOn(0, 0, RenderEventKind::NoteOn, 0, 60, 127, 1),
        noteEventOn(1, 0, RenderEventKind::NoteOn, 0, 69, 127, 2),
        controlEvent(240, 0, 0, 64, 127),
        controlEvent(240, 0, 1, 64, 127),
        noteEventOn(0, 480, RenderEventKind::NoteOff, 0, 60, 127, 1),
        noteEventOn(1, 480, RenderEventKind::NoteOff, 0, 69, 127, 2),
    }, kPedalPreset);
    const OfflineRenderResult released = renderOffline(both, {kSampleRate, kBlockSize});
    CHECK(released.frameCount == 12000 + kPedalReleaseSamples);
    checkClose(leftAt(released, 12000),
               releasedVoiceAt(0, 12000, 0, 60, 127) + releasedVoiceAt(0, 12000, 0, 69, 127),
               1e-7);
    checkClose(leftAt(released, 13000),
               releasedVoiceAt(0, 12000, 1000, 60, 127) +
                   releasedVoiceAt(0, 12000, 1000, 69, 127),
               1e-7);
}

TEST_CASE(rendererPedalSustainsMultipleVoicesAndReleasesAll) {
    // Two notes on channel 0, onsets at ticks 0 and 240 (frames 0 and 6000). Both NoteOffs
    // at tick 480 are sustained; the lift at tick 720 releases both voices.
    const RenderSnapshot snapshot = singleTrackSnapshot({
        noteEvent(0, RenderEventKind::NoteOn, 0, 60, 127, 1),
        controlEvent(120, 0, 0, 64, 127),
        noteEvent(240, RenderEventKind::NoteOn, 0, 67, 127, 2),
        noteEvent(480, RenderEventKind::NoteOff, 0, 60, 127, 1),
        noteEvent(480, RenderEventKind::NoteOff, 0, 67, 127, 2),
        controlEvent(720, 0, 0, 64, 0),
    }, kPedalPreset);
    const OfflineRenderResult result = renderOffline(snapshot, {kSampleRate, kBlockSize});
    CHECK(result.frameCount == 18000 + kPedalReleaseSamples);
    checkClose(leftAt(result, 15000),
               pedalVoiceAt(0, 15000, 60, 127) + pedalVoiceAt(6000, 15000, 67, 127), 1e-7);
    checkClose(leftAt(result, 18000),
               releasedVoiceAt(0, 18000, 0, 60, 127) +
                   releasedVoiceAt(6000, 18000, 0, 67, 127),
               1e-7);
    checkClose(leftAt(result, 19000),
               releasedVoiceAt(0, 18000, 1000, 60, 127) +
                   releasedVoiceAt(6000, 18000, 1000, 67, 127),
               1e-7);
}

TEST_CASE(rendererPedalLocateRestoresPressedState) {
    // CC64=127@6000, NoteOff@12000, CC64=0@18000, plus a note from tick 520 (13000) to
    // tick 560 (14000). Locating at 13000 restores the pedal as pressed, so the NoteOff at
    // 14000 is sustained and the voice only releases at 18000.
    const RenderSnapshot snapshot = singleTrackSnapshot({
        noteEvent(0, RenderEventKind::NoteOn, 0, 60, 127, 1),
        controlEvent(240, 0, 0, 64, 127),
        noteEvent(480, RenderEventKind::NoteOff, 0, 60, 127, 1),
        noteEvent(520, RenderEventKind::NoteOn, 0, 69, 127, 2),
        noteEvent(560, RenderEventKind::NoteOff, 0, 69, 127, 2),
        controlEvent(720, 0, 0, 64, 0),
    }, kPedalPreset);
    const std::vector<float> after = renderFrom(snapshot, 13000);
    CHECK(after.size() == static_cast<std::size_t>(18000 + kPedalReleaseSamples - 13000) * 2);
    // Local 0 is the pending NoteOn at 13000 (phase 0); the NoteOff at 14000 is held.
    CHECK(after[0] == 0.0f);
    checkClose(leftAt(after, 17000 - 13000), pedalVoiceAt(13000, 17000, 69, 127), 1e-7);
    checkClose(leftAt(after, 18000 - 13000), releasedVoiceAt(13000, 18000, 0, 69, 127), 1e-7);
    checkClose(leftAt(after, 19000 - 13000), releasedVoiceAt(13000, 18000, 1000, 69, 127),
               1e-7);
}

TEST_CASE(rendererPedalLocateAtEventSampleLeavesEventPending) {
    // CC64=127 and NoteOn at the same tick 240 (frame 6000). locate(6000) restores the
    // state strictly before 6000 (pedal up) and leaves both events pending; the slice from
    // 6000 therefore equals the offline render sliced at 6000, with the NoteOff at 12000
    // sustained by the pending press and released at 18000.
    const RenderSnapshot snapshot = singleTrackSnapshot({
        controlEvent(240, 0, 0, 64, 127),
        noteEvent(240, RenderEventKind::NoteOn, 0, 69, 127, 1),
        noteEvent(480, RenderEventKind::NoteOff, 0, 69, 127, 1),
        controlEvent(720, 0, 0, 64, 0),
    }, kPedalPreset);
    const OfflineRenderResult offline = renderOffline(snapshot, {kSampleRate, kBlockSize});
    CHECK(offline.frameCount == 18000 + kPedalReleaseSamples);
    const std::vector<float> actual = renderFrom(snapshot, 6000);
    const std::vector<float> expected(offline.interleaved.begin() + 6000 * 2,
                                      offline.interleaved.end());
    checkVectorEquals(actual, expected);
    checkClose(leftAt(actual, 15000 - 6000), pedalVoiceAt(6000, 15000, 69, 127), 1e-7);

    // Hand-built same-sample order [NoteOn, NoteOff, CC64=127] at tick 240 (frame 6000),
    // with no prior press: locate(6000) restores pedal up (the point at 6000 is not yet
    // applied), so the pending NoteOff releases the new voice at age 0 instead of
    // sustaining it, and the trailing press has nothing left to hold. A wrongly restored
    // "down" would keep the voice sounding past 6000.
    const RenderSnapshot handBuilt = singleTrackSnapshot({
        noteEvent(240, RenderEventKind::NoteOn, 0, 60, 127, 2),
        noteEvent(240, RenderEventKind::NoteOff, 0, 60, 127, 2),
        controlEvent(240, 0, 0, 64, 127),
    }, kPedalPreset);
    Renderer renderer(handBuilt);
    renderer.prepare({kSampleRate, kBlockSize});
    CHECK(renderer.totalFrames() == 6000 + kPedalReleaseSamples);
    renderer.locate(6000);
    const std::vector<float> released = drainRenderer(renderer, kBlockSize);
    CHECK(released.size() == static_cast<std::size_t>(kPedalReleaseSamples) * 2);
    for (const float sample : released) {
        CHECK(sample == 0.0f);
    }

    // Locating exactly at the CC64=0 sample 18000 clears the voice pool and leaves the
    // lift pending; nothing sounds from 18000 to totalFrames.
    const RenderSnapshot lifted = singleTrackSnapshot({
        noteEvent(0, RenderEventKind::NoteOn, 0, 60, 127, 1),
        controlEvent(240, 0, 0, 64, 127),
        noteEvent(480, RenderEventKind::NoteOff, 0, 60, 127, 1),
        controlEvent(720, 0, 0, 64, 0),
    }, kPedalPreset);
    const std::vector<float> atRelease = renderFrom(lifted, 18000);
    CHECK(atRelease.size() == static_cast<std::size_t>(kPedalReleaseSamples) * 2);
    for (const float sample : atRelease) {
        CHECK(sample == 0.0f);
    }
    const std::vector<float> afterRelease = renderFrom(lifted, 18001);
    CHECK(afterRelease.size() == static_cast<std::size_t>(kPedalReleaseSamples - 1) * 2);
    for (const float sample : afterRelease) {
        CHECK(sample == 0.0f);
    }
}

TEST_CASE(rendererPedalLocateAfterReleaseRestoresUp) {
    // CC64=127@6000, NoteOff@12000, CC64=0@18000, then a note from tick 721 (18025) to
    // tick 960 (24000). locate(18001) is strictly after the lift, so the pedal is up and
    // the NoteOff at 24000 releases the voice immediately.
    const RenderSnapshot snapshot = singleTrackSnapshot({
        noteEvent(0, RenderEventKind::NoteOn, 0, 60, 127, 1),
        controlEvent(240, 0, 0, 64, 127),
        noteEvent(480, RenderEventKind::NoteOff, 0, 60, 127, 1),
        controlEvent(720, 0, 0, 64, 0),
        noteEvent(721, RenderEventKind::NoteOn, 0, 69, 127, 2),
        noteEvent(960, RenderEventKind::NoteOff, 0, 69, 127, 2),
    }, kPedalPreset);
    const OfflineRenderResult offline = renderOffline(snapshot, {kSampleRate, kBlockSize});
    CHECK(offline.frameCount == 24000 + kPedalReleaseSamples);
    const std::vector<float> located = renderFrom(snapshot, 18001);
    CHECK(located.size() ==
          static_cast<std::size_t>(24000 + kPedalReleaseSamples - 18001) * 2);
    checkClose(leftAt(located, 24000 - 18001), releasedVoiceAt(18025, 24000, 0, 69, 127),
               1e-7);
    checkClose(leftAt(located, 25000 - 18001), releasedVoiceAt(18025, 24000, 1000, 69, 127),
               1e-7);
    const std::size_t probe = 25000 - 18001;
    CHECK(std::fabs(leftAt(located, probe) - pedalVoiceAt(18025, 25000, 69, 127)) > 1e-2);
}

TEST_CASE(rendererPedalLocateIncludesFallbackSyntheticPoint) {
    // Pedal pressed at 6000, NoteOff at 12000, never lifted: prepare appends a synthetic
    // CC64=0 at projectEndSample 12000, so totalFrames = 12000 + releaseSamples. Locating
    // past that synthetic point restores pedal up and yields no voice through totalFrames.
    const RenderSnapshot snapshot = singleTrackSnapshot({
        noteEvent(0, RenderEventKind::NoteOn, 0, 60, 127, 1),
        controlEvent(240, 0, 0, 64, 127),
        noteEvent(480, RenderEventKind::NoteOff, 0, 60, 127, 1),
        noteEvent(280, RenderEventKind::NoteOn, 0, 69, 127, 2),
    }, kPedalPreset);
    Renderer renderer(snapshot);
    renderer.prepare({kSampleRate, kBlockSize});
    CHECK(renderer.totalFrames() == 12000 + kPedalReleaseSamples);
    renderer.locate(12001);
    CHECK(renderer.positionFrames() == 12001);
    const std::vector<float> located = drainRenderer(renderer, kBlockSize);
    CHECK(located.size() == static_cast<std::size_t>(kPedalReleaseSamples - 1) * 2);
    for (const float sample : located) {
        CHECK(sample == 0.0f);
    }
    renderer.locate(0);
    const std::vector<float> replay = drainRenderer(renderer, kBlockSize);
    checkVectorEquals(replay, renderOffline(snapshot, {kSampleRate, kBlockSize}).interleaved);
}

TEST_CASE(rendererPedalSameTickOrderControlChangeBeforeNoteOff) {
    // Same tick: ControlChange sorts before NoteOff.
    // Release at the same tick as NoteOff: CC64=0 first -> pedal up -> NoteOff releases.
    const RenderSnapshot release = singleTrackSnapshot({
        noteEvent(0, RenderEventKind::NoteOn, 0, 60, 127, 1),
        controlEvent(240, 0, 0, 64, 127),
        controlEvent(480, 0, 0, 64, 0),
        noteEvent(480, RenderEventKind::NoteOff, 0, 60, 127, 1),
    }, kPedalPreset);
    Renderer releaseRenderer(release);
    releaseRenderer.prepare({kSampleRate, kBlockSize});
    CHECK(releaseRenderer.totalFrames() == 12000 + kPedalReleaseSamples);
    const OfflineRenderResult releaseResult = renderOffline(release, {kSampleRate, kBlockSize});
    checkClose(leftAt(releaseResult, 12000), releasedVoiceAt(0, 12000, 0, 60, 127), 1e-7);

    // Press at the same tick as NoteOff: CC64=127 first -> pedal down -> NoteOff sustained.
    // A later lift at tick 720 (frame 18000) releases it, so totalFrames grows to
    // 18000 + releaseSamples and the voice is still unreleased at 15000.
    const RenderSnapshot press = singleTrackSnapshot({
        noteEvent(0, RenderEventKind::NoteOn, 0, 60, 127, 1),
        controlEvent(480, 0, 0, 64, 127),
        noteEvent(480, RenderEventKind::NoteOff, 0, 60, 127, 1),
        controlEvent(720, 0, 0, 64, 0),
    }, kPedalPreset);
    Renderer pressRenderer(press);
    pressRenderer.prepare({kSampleRate, kBlockSize});
    CHECK(pressRenderer.totalFrames() == 18000 + kPedalReleaseSamples);
    const OfflineRenderResult pressResult = renderOffline(press, {kSampleRate, kBlockSize});
    CHECK(pressResult.frameCount == 18000 + kPedalReleaseSamples);
    checkClose(leftAt(pressResult, 15000), pedalVoiceAt(0, 15000, 60, 127), 1e-7);
    checkClose(leftAt(pressResult, 18000), releasedVoiceAt(0, 18000, 0, 60, 127), 1e-7);

    // Through buildRenderSnapshot the tick-480 order is explicit: CC64 before NoteOff.
    Project project;
    project.tempoMap = {{0, 500000}};
    project.timeSignatures = {{0, 4, 4}};
    Track track = makeCoreTrack("t1", "Track");
    Clip clip;
    clip.id = "c1";
    clip.lengthTicks = 1920;
    clip.notes = {Note{"n1", 60, 127, 0, 0, 480}};
    clip.controlEvents = {
        ControlEvent{"e1", 240, ControlEventType::ControlChange, 0, 64, 127, 0},
        ControlEvent{"e2", 480, ControlEventType::ControlChange, 0, 64, 0, 0},
    };
    track.clips = {clip};
    project.tracks = {track};
    project.nextId = 4;
    const RenderSnapshot built = buildRenderSnapshot(project);
    const auto tick480 = std::find_if(built.events.begin(), built.events.end(),
                                      [](const RenderEvent& event) { return event.tick == 480; });
    CHECK(tick480 != built.events.end());
    CHECK(tick480->kind == RenderEventKind::ControlChange);
    CHECK(tick480->controller == 64);
    CHECK(tick480->value == 0);
    Renderer builtRenderer(built);
    builtRenderer.prepare({kSampleRate, kBlockSize});
    CHECK(builtRenderer.totalFrames() == 12000 + kPedalReleaseSamples);
    const OfflineRenderResult builtResult = renderOffline(built, {kSampleRate, kBlockSize});
    checkClose(leftAt(builtResult, 12000), releasedVoiceAt(0, 12000, 0, 60, 127), 1e-7);
}

TEST_CASE(rendererPedalFoldedSameSampleFollowsTickOrder) {
    // Tempo 4000 us/quarter at 48 kHz: 1 tick = 0.2 sample, so ticks 960 and 961 both
    // round to sample 192 (docs/requirements.md FR-5). Order follows tick, not kind.
    const std::vector<TempoEvent> fastTempo = {{0, 4000}};
    constexpr std::size_t kFoldSample = 192;
    // a) NoteOff@960 then CC64=0@961 while down: the NoteOff is still sustained and the
    // late lift settles at 192 -> totalFrames = 192 + releaseSamples.
    {
        const RenderSnapshot snapshot = makeSnapshot(
            {makeTrack(1.0, 0.0, true, kPedalPreset)},
            {
                noteEvent(0, RenderEventKind::NoteOn, 0, 60, 127, 1),
                controlEvent(0, 0, 0, 64, 127),
                noteEvent(960, RenderEventKind::NoteOff, 0, 60, 127, 1),
                controlEvent(961, 0, 0, 64, 0),
            },
            fastTempo);
        Renderer renderer(snapshot);
        renderer.prepare({kSampleRate, kBlockSize});
        CHECK(renderer.totalFrames() == kFoldSample + kPedalReleaseSamples);
        const OfflineRenderResult result = renderOffline(snapshot, {kSampleRate, kBlockSize});
        CHECK(result.frameCount == kFoldSample + kPedalReleaseSamples);
        checkClose(leftAt(result, kFoldSample), releasedVoiceAt(0, kFoldSample, 0, 60, 127),
                   1e-7);
        checkClose(leftAt(result, kFoldSample + 100),
                   releasedVoiceAt(0, kFoldSample, 100, 60, 127), 1e-7);
    }
    // b) NoteOff@960 then CC64=127@961 with the pedal up: the NoteOff releases first and
    // the later press changes nothing -> totalFrames = 192 + releaseSamples. The release
    // begins at 192 (age 192), not at the press, so frame 192 already decays (the press
    // at 192 after the NoteOff does not hold it).
    {
        const RenderSnapshot snapshot = makeSnapshot(
            {makeTrack(1.0, 0.0, true, kPedalPreset)},
            {
                noteEvent(0, RenderEventKind::NoteOn, 0, 60, 127, 1),
                noteEvent(960, RenderEventKind::NoteOff, 0, 60, 127, 1),
                controlEvent(961, 0, 0, 64, 127),
            },
            fastTempo);
        Renderer renderer(snapshot);
        renderer.prepare({kSampleRate, kBlockSize});
        CHECK(renderer.totalFrames() == kFoldSample + kPedalReleaseSamples);
        const OfflineRenderResult result = renderOffline(snapshot, {kSampleRate, kBlockSize});
        CHECK(result.frameCount == kFoldSample + kPedalReleaseSamples);
        checkClose(leftAt(result, kFoldSample), releasedVoiceAt(0, kFoldSample, 0, 60, 127),
                   1e-7);
        checkClose(leftAt(result, kFoldSample + 100),
                   releasedVoiceAt(0, kFoldSample, 100, 60, 127), 1e-7);
    }
    // c) Press and NoteOff at tick 960 (same tick: CC64 before NoteOff) plus a lift at tick
    // 961 that folds onto the same sample 192: the NoteOff is sustained and the lift
    // releases it at sample 192 with the release starting from the folded sample.
    {
        const RenderSnapshot snapshot = makeSnapshot(
            {makeTrack(1.0, 0.0, true, kPedalPreset)},
            {
                noteEvent(0, RenderEventKind::NoteOn, 0, 60, 127, 1),
                controlEvent(960, 0, 0, 64, 127),
                noteEvent(960, RenderEventKind::NoteOff, 0, 60, 127, 1),
                controlEvent(961, 0, 0, 64, 0),
            },
            fastTempo);
        Renderer renderer(snapshot);
        renderer.prepare({kSampleRate, kBlockSize});
        CHECK(renderer.totalFrames() == kFoldSample + kPedalReleaseSamples);
        const OfflineRenderResult result = renderOffline(snapshot, {kSampleRate, kBlockSize});
        checkClose(leftAt(result, kFoldSample), releasedVoiceAt(0, kFoldSample, 0, 60, 127),
                   1e-7);
        checkClose(leftAt(result, kFoldSample + 100),
                   releasedVoiceAt(0, kFoldSample, 100, 60, 127), 1e-7);
    }
}

TEST_CASE(rendererPedalTotalFramesRules) {
    // Hand-built NoteOff at sample 0: hasRelease is explicit, so totalFrames is not
    // swallowed by a lastRelease == 0 sentinel.
    {
        const RenderSnapshot snapshot = makeSnapshot(
            {makeTrack(1.0, 0.0, true, kPedalPreset)},
            {
                noteEvent(0, RenderEventKind::NoteOn, 0, 60, 127, 1),
                noteEvent(0, RenderEventKind::NoteOff, 0, 60, 127, 1),
            });
        Renderer renderer(snapshot);
        renderer.prepare({kSampleRate, kBlockSize});
        CHECK(renderer.totalFrames() == kPedalReleaseSamples);
    }
    // NoteOff at sample 0 sustained by the pedal, lifted at sample 100 (tick 4 at 120 BPM)
    // with the flat preset (releaseSamples 0): totalFrames = 100.
    {
        const RenderSnapshot snapshot = singleTrackSnapshot({
            controlEvent(0, 0, 0, 64, 127),
            noteEvent(0, RenderEventKind::NoteOn, 0, 60, 127, 1),
            noteEvent(0, RenderEventKind::NoteOff, 0, 60, 127, 1),
            controlEvent(4, 0, 0, 64, 0),
        }, kFlatPreset);
        Renderer renderer(snapshot);
        renderer.prepare({kSampleRate, kBlockSize});
        CHECK(renderer.totalFrames() == 100);
        const OfflineRenderResult result = renderOffline(snapshot, {kSampleRate, kBlockSize});
        CHECK(result.frameCount == 100);
        checkClose(leftAt(result, 99), flatVoice(99, 60, 127, kSampleRate), 1e-7);
    }
    // Sustain lengthens the run: the lift at 18000 wins over the NoteOff at 12000.
    {
        const RenderSnapshot snapshot = singleTrackSnapshot({
            noteEvent(0, RenderEventKind::NoteOn, 0, 60, 127, 1),
            controlEvent(240, 0, 0, 64, 127),
            noteEvent(480, RenderEventKind::NoteOff, 0, 60, 127, 1),
            controlEvent(720, 0, 0, 64, 0),
        }, kPedalPreset);
        Renderer renderer(snapshot);
        renderer.prepare({kSampleRate, kBlockSize});
        CHECK(renderer.totalFrames() == 18000 + kPedalReleaseSamples);
        CHECK(renderer.totalFrames() > 12000 + kPedalReleaseSamples);
    }
    // Without CC64 the result matches the v0.3 rule (last NoteOff + releaseSamples).
    {
        const RenderSnapshot plain = singleTrackSnapshot({
            noteEvent(0, RenderEventKind::NoteOn, 0, 60, 127, 1),
            noteEvent(480, RenderEventKind::NoteOff, 0, 60, 127, 1),
        }, kPedalPreset);
        Renderer renderer(plain);
        renderer.prepare({kSampleRate, kBlockSize});
        CHECK(renderer.totalFrames() == 12000 + kPedalReleaseSamples);
    }
    // Only CC64 events and no NoteOff anywhere: zero frames, no synthetic events.
    {
        const RenderSnapshot controlsOnly = singleTrackSnapshot({
            controlEvent(0, 0, 0, 64, 127),
            controlEvent(240, 0, 0, 64, 0),
        }, kPedalPreset);
        Renderer renderer(controlsOnly);
        renderer.prepare({kSampleRate, kBlockSize});
        CHECK(renderer.totalFrames() == 0);
    }
}

TEST_CASE(rendererPedalBlockSizeIndependentAndDeterministic) {
    // Tempo 5000 us/quarter at 48 kHz: 1 tick = 0.25 sample, so ticks 960/961 fold onto
    // sample 240 and tick 1440 is sample 360. Channel 0 has the folded release at 240;
    // channel 1 keeps its pedal down with a held NoteOff at 360 (synthetic lift at 360).
    const std::vector<TempoEvent> fastTempo = {{0, 5000}};
    const RenderSnapshot snapshot = makeSnapshot(
        {makeTrack(1.0, 0.0, true, kPedalPreset), makeTrack(0.5, 0.25, true, kPedalPreset)},
        {
            noteEventOn(0, 0, RenderEventKind::NoteOn, 0, 60, 127, 1),
            noteEventOn(1, 0, RenderEventKind::NoteOn, 1, 67, 100, 2),
            controlEvent(0, 0, 0, 64, 127),
            controlEvent(0, 0, 0, 64, 127),
            controlEvent(0, 0, 1, 64, 127),
            noteEventOn(0, 960, RenderEventKind::NoteOff, 0, 60, 127, 1),
            controlEvent(961, 0, 0, 64, 0),
            noteEventOn(1, 1440, RenderEventKind::NoteOff, 1, 67, 100, 2),
        },
        fastTempo);
    Renderer r32(snapshot);
    r32.prepare({kSampleRate, 32});
    Renderer r64(snapshot);
    r64.prepare({kSampleRate, 64});
    Renderer r512(snapshot);
    r512.prepare({kSampleRate, 512});
    CHECK(r32.totalFrames() == 360 + kPedalReleaseSamples);
    CHECK(r64.totalFrames() == r32.totalFrames());
    CHECK(r512.totalFrames() == r32.totalFrames());
    const std::vector<float> out32 = drainRenderer(r32, 32);
    const std::vector<float> out64 = drainRenderer(r64, 64);
    const std::vector<float> out512 = drainRenderer(r512, 512);
    checkVectorEquals(out32, out64);
    checkVectorEquals(out64, out512);
    const OfflineRenderResult first = renderOffline(snapshot, {kSampleRate, 512});
    const OfflineRenderResult second = renderOffline(snapshot, {kSampleRate, 512});
    CHECK(first.frameCount == r512.totalFrames());
    CHECK(first.interleaved == out512);
    CHECK(std::memcmp(first.interleaved.data(), second.interleaved.data(),
                      first.interleaved.size() * sizeof(float)) == 0);
}

TEST_CASE(rendererPedalNonSustainedRegressionMatchesPlainSnapshot) {
    // A press after every NoteOff (nothing held) changes neither frames nor audio.
    const RenderSnapshot plain = singleTrackSnapshot({
        noteEvent(0, RenderEventKind::NoteOn, 0, 60, 127, 1),
        noteEvent(480, RenderEventKind::NoteOff, 0, 60, 127, 1),
    }, kPedalPreset);
    RenderSnapshot withTailPress = plain;
    withTailPress.events.push_back(controlEvent(600, 0, 0, 64, 127));
    const OfflineRenderResult a = renderOffline(plain, {kSampleRate, kBlockSize});
    const OfflineRenderResult b = renderOffline(withTailPress, {kSampleRate, kBlockSize});
    CHECK(a.frameCount == 12000 + kPedalReleaseSamples);
    CHECK(b.frameCount == a.frameCount);
    CHECK(std::memcmp(a.interleaved.data(), b.interleaved.data(),
                      a.interleaved.size() * sizeof(float)) == 0);
}

// --- Pitch Bend ------------------------------------------------------------------------

double bendRatio(int value) {
    return std::exp2(((static_cast<double>(value) - 8192.0) / 8192.0) * 2.0 / 12.0);
}

// Flat-preset voice on `channel` (pitch 60, velocity 127) from frame 0: every sample is
// followed by a phase advance multiplied by bendRatio[channel] as it stands at that
// sample, so a PitchBend at sample s first applies to the advance from s to s + 1.
std::vector<float> renderBentVoice(int channel, std::vector<RenderEvent> bends, Tick noteOffTick) {
    RenderSnapshot snapshot = singleTrackSnapshot({
        noteEventOn(channel, 0, RenderEventKind::NoteOn, 0, 60, 127, 1),
        noteEventOn(channel, noteOffTick, RenderEventKind::NoteOff, 0, 60, 127, 1),
    });
    snapshot.events.insert(snapshot.events.end(), bends.begin(), bends.end());
    return renderOffline(snapshot, {kSampleRate, kBlockSize}).interleaved;
}

// Closed-form output of a pitch-60 voice bent at sample 6000 to `ratio`: unbent phase for
// the first 6000 advances, then the bent rate from the advance out of sample 6000.
double bentVoiceAt(std::size_t frame, double ratio) {
    const double delta = phaseIncrement(60, kSampleRate);
    return std::sin((6000.0 + static_cast<double>(frame - 6000) * ratio) * delta) * 0.1;
}

TEST_CASE(rendererPitchBendCenterMatchesNoPitchBend) {
    // Center 8192 is ratio 1.0: a snapshot with center bends at tick 0 and mid-note renders
    // byte for byte like the snapshot without any PitchBend, for a sounding voice and for a
    // voice that starts after the bend.
    const RenderSnapshot plain = makeSnapshot(
        {makeTrack()},
        {
            noteEvent(0, RenderEventKind::NoteOn, 0, 60, 127, 1),
            noteEvent(240, RenderEventKind::NoteOn, 0, 69, 127, 2),
            noteEvent(960, RenderEventKind::NoteOff, 0, 60, 127, 1),
            noteEvent(960, RenderEventKind::NoteOff, 0, 69, 127, 2),
        });
    const RenderSnapshot centered = makeSnapshot(
        {makeTrack()},
        {
            bendEvent(0, 0, 0, 8192),
            noteEvent(0, RenderEventKind::NoteOn, 0, 60, 127, 1),
            bendEvent(240, 0, 0, 8192),
            noteEvent(240, RenderEventKind::NoteOn, 0, 69, 127, 2),
            bendEvent(480, 0, 0, 8192),
            noteEvent(960, RenderEventKind::NoteOff, 0, 60, 127, 1),
            noteEvent(960, RenderEventKind::NoteOff, 0, 69, 127, 2),
        });
    const OfflineRenderResult a = renderOffline(centered, {kSampleRate, kBlockSize});
    const OfflineRenderResult b = renderOffline(plain, {kSampleRate, kBlockSize});
    CHECK(a.frameCount == 24000);
    CHECK(a.frameCount == b.frameCount);
    CHECK(a.interleaved.size() == b.interleaved.size());
    CHECK(std::memcmp(a.interleaved.data(), b.interleaved.data(),
                      a.interleaved.size() * sizeof(float)) == 0);
    // Both voices sound under the center bend.
    checkClose(leftAt(a, 18000),
               flatVoice(18000, 60, 127, kSampleRate) + flatVoice(6000, 69, 127, kSampleRate),
               1e-7);
}

TEST_CASE(rendererPitchBendAppliesRatioFormulaImmediately) {
    // PitchBend 16383 at tick 240 (frame 6000) on a sounding voice. The event sample is
    // still output at the old phase; the advance out of it already uses the new ratio.
    const double ratio = bendRatio(16383);
    checkClose(ratio, std::exp2(((16383.0 - 8192.0) / 8192.0) * 2.0 / 12.0), 1e-12);
    checkClose(ratio, 1.1224462, 1e-6);
    const std::vector<float> out = renderBentVoice(0, {bendEvent(240, 0, 0, 16383)}, 960);
    CHECK(out.size() == static_cast<std::size_t>(24000) * 2);
    for (std::size_t frame = 0; frame <= 6000; ++frame) {
        checkClose(leftAt(out, frame), flatVoice(frame, 60, 127, kSampleRate), 1e-7);
    }
    // s + 1 = sin(6000 * delta + delta * ratio) * 0.1: no ramp between the old and new rate.
    const double delta = phaseIncrement(60, kSampleRate);
    checkClose(leftAt(out, 6001), bentVoiceAt(6001, ratio), 1e-7);
    const double plainNext = flatVoice(6001, 60, 127, kSampleRate);
    const double midpointNext = std::sin(6000.0 * delta + 0.5 * (1.0 + ratio) * delta) * 0.1;
    CHECK(std::fabs(leftAt(out, 6001) - plainNext) > 5e-5);
    CHECK(std::fabs(leftAt(out, 6001) - midpointNext) > 2e-5);
    // The closed form holds until the end of the note (accumulated rounding stays tiny).
    checkClose(leftAt(out, 6100), bentVoiceAt(6100, ratio), 1e-7);
    checkClose(leftAt(out, 12000), bentVoiceAt(12000, ratio), 1e-7);
    checkClose(leftAt(out, 23999), bentVoiceAt(23999, ratio), 1e-7);
    // 16383 is not exactly 2^(2/12): the upper endpoint uses the 8192 denominator.
    const double exactTwoSemitones = std::exp2(2.0 / 12.0);
    CHECK(std::fabs(ratio - exactTwoSemitones) > 1e-5);
    const double wrongEnd = std::sin((6000.0 + 17999.0 * exactTwoSemitones) * delta) * 0.1;
    CHECK(std::fabs(leftAt(out, 23999) - wrongEnd) > 2e-4);
    checkClose(rightAt(out, 10000), leftAt(out, 10000), 1e-9);
}

TEST_CASE(rendererPitchBendZeroUsesLowerEndpointFormula) {
    // Value 0 is exp2(-2/12) with the 8192 denominator; the voice keeps sounding at the
    // lowered pitch and the bend takes effect from the event sample's advance onward.
    const double ratio = bendRatio(0);
    checkClose(ratio, std::exp2(-2.0 / 12.0), 1e-12);
    const std::vector<float> out = renderBentVoice(0, {bendEvent(240, 0, 0, 0)}, 960);
    for (std::size_t frame = 0; frame <= 6000; ++frame) {
        checkClose(leftAt(out, frame), flatVoice(frame, 60, 127, kSampleRate), 1e-7);
    }
    checkClose(leftAt(out, 6001), bentVoiceAt(6001, ratio), 1e-7);
    checkClose(leftAt(out, 10000), bentVoiceAt(10000, ratio), 1e-7);
    checkClose(leftAt(out, 23999), bentVoiceAt(23999, ratio), 1e-7);
    CHECK(std::fabs(leftAt(out, 10000) - flatVoice(10000, 60, 127, kSampleRate)) > 0.05);
}

TEST_CASE(rendererPitchBendAppliesToVoiceStartedAfterEvent) {
    // The bend arrives at frame 6000; the voice only starts at tick 241 (frame 6025) and
    // must still advance with the channel ratio from its very first sample.
    const double ratio = bendRatio(16383);
    const double delta = phaseIncrement(60, kSampleRate);
    RenderSnapshot snapshot = singleTrackSnapshot({
        bendEvent(240, 0, 0, 16383),
        noteEvent(241, RenderEventKind::NoteOn, 0, 60, 127, 1),
        noteEvent(960, RenderEventKind::NoteOff, 0, 60, 127, 1),
    });
    const OfflineRenderResult result = renderOffline(snapshot, {kSampleRate, kBlockSize});
    CHECK(result.frameCount == 24000);
    for (std::size_t frame = 0; frame < 6025; ++frame) {
        CHECK(result.interleaved[frame * 2] == 0.0f);
    }
    CHECK(result.interleaved[6025 * 2] == 0.0f);
    checkClose(leftAt(result, 6026), std::sin(delta * ratio) * 0.1, 1e-7);
    checkClose(leftAt(result, 6025 + 100), std::sin(100.0 * delta * ratio) * 0.1, 1e-7);
    checkClose(leftAt(result, 23999), std::sin(17974.0 * delta * ratio) * 0.1, 1e-7);
    CHECK(std::fabs(leftAt(result, 6025 + 100) - flatVoice(100, 60, 127, kSampleRate)) > 0.02);

    // A NoteOn at the same sample as the bend (tick 240): the bend is applied before the
    // new voice advances out of that sample.
    RenderSnapshot sameSample = singleTrackSnapshot({
        bendEvent(240, 0, 0, 16383),
        noteEvent(240, RenderEventKind::NoteOn, 0, 60, 127, 1),
        noteEvent(960, RenderEventKind::NoteOff, 0, 60, 127, 1),
    });
    const OfflineRenderResult same = renderOffline(sameSample, {kSampleRate, kBlockSize});
    CHECK(same.interleaved[6000 * 2] == 0.0f);
    checkClose(leftAt(same, 6001), std::sin(delta * ratio) * 0.1, 1e-7);
    checkClose(leftAt(same, 6100), std::sin(100.0 * delta * ratio) * 0.1, 1e-7);
}

TEST_CASE(rendererPitchBendSameSampleEventsLastWins) {
    // Two bends folded onto one sample are processed in order: only the last one matters.
    RenderSnapshot upThenDown = singleTrackSnapshot({
        noteEvent(0, RenderEventKind::NoteOn, 0, 60, 127, 1),
        bendEvent(240, 0, 0, 16383),
        bendEvent(240, 0, 0, 0),
        noteEvent(960, RenderEventKind::NoteOff, 0, 60, 127, 1),
    });
    const OfflineRenderResult down = renderOffline(upThenDown, {kSampleRate, kBlockSize});
    const std::vector<float> downOnly = renderBentVoice(0, {bendEvent(240, 0, 0, 0)}, 960);
    checkVectorEquals(down.interleaved, downOnly);

    RenderSnapshot downThenUp = singleTrackSnapshot({
        noteEvent(0, RenderEventKind::NoteOn, 0, 60, 127, 1),
        bendEvent(240, 0, 0, 0),
        bendEvent(240, 0, 0, 16383),
        noteEvent(960, RenderEventKind::NoteOff, 0, 60, 127, 1),
    });
    const OfflineRenderResult up = renderOffline(downThenUp, {kSampleRate, kBlockSize});
    const std::vector<float> upOnly = renderBentVoice(0, {bendEvent(240, 0, 0, 16383)}, 960);
    checkVectorEquals(up.interleaved, upOnly);
    checkClose(leftAt(up.interleaved, 6001), bentVoiceAt(6001, bendRatio(16383)), 1e-7);
}

TEST_CASE(rendererPitchBendIsolatedPerChannel) {
    // Channel 0 bends at frame 6000; channel 1's voice on the same track keeps ratio 1.0.
    RenderSnapshot snapshot = makeSnapshot(
        {makeTrack()},
        {
            noteEventOn(0, 0, RenderEventKind::NoteOn, 0, 60, 127, 1),
            noteEventOn(1, 0, RenderEventKind::NoteOn, 0, 69, 127, 2),
            bendEvent(240, 0, 0, 16383),
            noteEventOn(0, 960, RenderEventKind::NoteOff, 0, 60, 127, 1),
            noteEventOn(1, 960, RenderEventKind::NoteOff, 0, 69, 127, 2),
        });
    const RenderSnapshot channel1Only = singleTrackSnapshot({
        noteEventOn(1, 0, RenderEventKind::NoteOn, 0, 69, 127, 2),
        noteEventOn(1, 960, RenderEventKind::NoteOff, 0, 69, 127, 2),
    });
    const OfflineRenderResult mixed = renderOffline(snapshot, {kSampleRate, kBlockSize});
    const OfflineRenderResult reference = renderOffline(channel1Only, {kSampleRate, kBlockSize});
    const std::vector<float> bentChannel0 =
        renderBentVoice(0, {bendEvent(240, 0, 0, 16383)}, 960);
    CHECK(mixed.frameCount == reference.frameCount);
    for (std::size_t frame = 0; frame < mixed.frameCount; ++frame) {
        checkClose(leftAt(mixed, frame),
                   leftAt(bentChannel0, frame) + leftAt(reference, frame), 1e-7);
        checkClose(rightAt(mixed, frame),
                   rightAt(bentChannel0, frame) + rightAt(reference, frame), 1e-7);
    }
    // Channel 1's contribution is the plain reference while channel 0 is bent.
    const std::size_t probe = 10000;
    CHECK(std::fabs(leftAt(bentChannel0, probe)) > 0.01);
    checkClose(leftAt(mixed, probe) - leftAt(bentChannel0, probe),
               flatVoice(probe, 69, 127, kSampleRate), 1e-7);
}

TEST_CASE(rendererPitchBendSharedAcrossTracksOnSameChannel) {
    // Track 0 carries the bend; track 1's voice on the same channel must follow it, even
    // when the event comes from a muted track.
    const auto render = [](bool bendTrackMuted) {
        std::vector<RenderTrack> tracks = {makeTrack(1.0, 0.0, !bendTrackMuted),
                                           makeTrack(1.0, 0.0, true)};
        return renderOffline(
            makeSnapshot(std::move(tracks),
                         {
                             bendEvent(240, 0, 0, 16383),
                             noteEventOn(0, 0, RenderEventKind::NoteOn, 1, 60, 127, 2),
                             noteEventOn(0, 960, RenderEventKind::NoteOff, 1, 60, 127, 2),
                         }),
            {kSampleRate, kBlockSize});
    };
    const std::vector<float> reference =
        renderBentVoice(0, {bendEvent(240, 0, 0, 16383)}, 960);
    for (const bool muted : {false, true}) {
        const OfflineRenderResult result = render(muted);
        CHECK(result.frameCount == 24000);
        checkVectorEquals(result.interleaved, reference);
        checkClose(leftAt(result, 10000), bentVoiceAt(10000, bendRatio(16383)), 1e-7);
    }
}

TEST_CASE(rendererPitchBendKeepsTotalFramesEnvelopeAndAmplitude) {
    // PitchBend does not touch totalFrames, the envelope shape or the voice amplitude.
    RenderSnapshot plain = singleTrackSnapshot({
        noteEvent(0, RenderEventKind::NoteOn, 0, 60, 127, 1),
        noteEvent(480, RenderEventKind::NoteOff, 0, 60, 127, 1),
    }, kPedalPreset);
    RenderSnapshot bent = plain;
    bent.events.push_back(bendEvent(240, 0, 0, 16383));
    bent.events.push_back(bendEvent(360, 0, 0, 0));
    Renderer plainRenderer(plain);
    plainRenderer.prepare({kSampleRate, kBlockSize});
    Renderer bentRenderer(bent);
    bentRenderer.prepare({kSampleRate, kBlockSize});
    CHECK(bentRenderer.totalFrames() == plainRenderer.totalFrames());
    CHECK(bentRenderer.totalFrames() == 12000 + kPedalReleaseSamples);

    const OfflineRenderResult plainOut = renderOffline(plain, {kSampleRate, kBlockSize});
    const OfflineRenderResult bentOut = renderOffline(bent, {kSampleRate, kBlockSize});
    CHECK(bentOut.frameCount == plainOut.frameCount);
    // Track the bent phase by hand; wherever both sines are away from zero the envelope
    // factor (including the release tail) equals the unbent voice's.
    const double delta = phaseIncrement(60, kSampleRate);
    double bentPhase = 0.0;
    for (std::size_t frame = 0; frame < bentOut.frameCount; ++frame) {
        double ratio = 1.0;
        if (frame >= 9000) {
            ratio = bendRatio(0);
        } else if (frame >= 6000) {
            ratio = bendRatio(16383);
        }
        const double bentSin = std::sin(bentPhase);
        const double plainSin = std::sin(static_cast<double>(frame) * delta);
        if (std::fabs(bentSin) > 0.2 && std::fabs(plainSin) > 0.2) {
            checkClose(leftAt(bentOut, frame) / (bentSin * 0.1),
                       leftAt(plainOut, frame) / (plainSin * 0.1), 1e-6);
        }
        bentPhase += delta * ratio;
    }
    // Frame 12600 is 600 samples into the release: the phase went 6000 frames unbent, 3000
    // at 16383 and 3600 at 0.
    const double releasePhase = 6000.0 * delta + 3000.0 * delta * bendRatio(16383) +
                                3600.0 * delta * bendRatio(0);
    checkClose(leftAt(bentOut, 12600),
               std::sin(releasePhase) * 0.1 * 0.70 * (1800.0 / 2400.0), 1e-7);

    // Flat preset: the bent voice peaks at the same velocity/127 * 0.1 amplitude.
    const OfflineRenderResult flatBent = renderOffline(
        singleTrackSnapshot({
            noteEvent(0, RenderEventKind::NoteOn, 0, 60, 127, 1),
            bendEvent(240, 0, 0, 16383),
            noteEvent(960, RenderEventKind::NoteOff, 0, 60, 127, 1),
        }),
        {kSampleRate, kBlockSize});
    double peak = 0.0;
    for (std::size_t frame = 0; frame < flatBent.frameCount; ++frame) {
        peak = std::max(peak, std::fabs(leftAt(flatBent, frame)));
    }
    checkClose(peak, 0.1, 1e-7);
}

TEST_CASE(rendererPitchBendLocateRestoresRatioStrictlyBeforePosition) {
    const double ratio = bendRatio(16383);
    const double delta = phaseIncrement(60, kSampleRate);
    // PitchBend 16383 at tick 240 (frame 6000), a note from tick 280 (frame 7000) to 960.
    // Locating at 7000 restores ratio 16383 for the voice that starts at 7000.
    RenderSnapshot snapshot = singleTrackSnapshot({
        bendEvent(240, 0, 0, 16383),
        noteEvent(280, RenderEventKind::NoteOn, 0, 60, 127, 1),
        noteEvent(960, RenderEventKind::NoteOff, 0, 60, 127, 1),
    });
    const std::vector<float> after = renderFrom(snapshot, 7000);
    CHECK(after.size() == static_cast<std::size_t>(24000 - 7000) * 2);
    CHECK(after[0] == 0.0f);
    checkClose(leftAt(after, 1), std::sin(delta * ratio) * 0.1, 1e-7);
    checkClose(leftAt(after, 100), std::sin(100.0 * delta * ratio) * 0.1, 1e-7);
    // A wrong restore to 1.0 would sound at the unbent phase.
    CHECK(std::fabs(leftAt(after, 100) - flatVoice(100, 60, 127, kSampleRate)) > 0.02);

    // Locating exactly at the bend sample 6000 restores the value before it (1.0); the
    // pending bend and NoteOn at 6000 are then applied by the next renderBlock, so the
    // slice from 6000 equals the offline render sliced at 6000 byte for byte.
    RenderSnapshot atBend = singleTrackSnapshot({
        bendEvent(240, 0, 0, 16383),
        noteEvent(240, RenderEventKind::NoteOn, 0, 60, 127, 1),
        noteEvent(960, RenderEventKind::NoteOff, 0, 60, 127, 1),
    });
    const OfflineRenderResult offline = renderOffline(atBend, {kSampleRate, kBlockSize});
    const std::vector<float> slice = renderFrom(atBend, 6000);
    const std::vector<float> expected(offline.interleaved.begin() + 6000 * 2,
                                      offline.interleaved.end());
    checkVectorEquals(slice, expected);
    CHECK(slice[0] == 0.0f);
    checkClose(leftAt(slice, 1), std::sin(delta * ratio) * 0.1, 1e-7);
    checkClose(leftAt(slice, 100), std::sin(100.0 * delta * ratio) * 0.1, 1e-7);

    // Locating one sample before the bend: the pending bend at 6000 is applied before the
    // pending NoteOn at 6000 advances out of its first sample.
    const std::vector<float> fromBefore = renderFrom(atBend, 5999);
    CHECK(fromBefore[0] == 0.0f);
    CHECK(fromBefore[2] == 0.0f);
    checkClose(leftAt(fromBefore, 2), std::sin(delta * ratio) * 0.1, 1e-7);
    checkClose(leftAt(fromBefore, 101), std::sin(100.0 * delta * ratio) * 0.1, 1e-7);
}

TEST_CASE(rendererPitchBendLocateAfterMultipleEventsUsesLastRatio) {
    // 16383 at 6000, 0 at 9000, 16383 at 12000. Each probe starts a note at the probe frame.
    const double delta = phaseIncrement(60, kSampleRate);
    const auto probe = [&delta](Tick noteOnTick, std::size_t position, int lastValue) {
        RenderSnapshot snapshot = singleTrackSnapshot({
            bendEvent(240, 0, 0, 16383),
            bendEvent(360, 0, 0, 0),
            bendEvent(480, 0, 0, 16383),
            noteEvent(noteOnTick, RenderEventKind::NoteOn, 0, 60, 127, 1),
            noteEvent(960, RenderEventKind::NoteOff, 0, 60, 127, 1),
        });
        const std::vector<float> out = renderFrom(snapshot, position);
        checkClose(leftAt(out, 1), std::sin(delta * bendRatio(lastValue)) * 0.1, 1e-7);
        checkClose(leftAt(out, 100), std::sin(100.0 * delta * bendRatio(lastValue)) * 0.1, 1e-7);
    };
    probe(400, 10000, 0);      // after the second bend, before the third
    probe(520, 13000, 16383);  // after the third bend

    // Exactly at the second bend sample 9000: the restored value is the first bend, and
    // the pending bend to 0 applies before the note starting at 9025 advances.
    {
        RenderSnapshot snapshot = singleTrackSnapshot({
            bendEvent(240, 0, 0, 16383),
            bendEvent(360, 0, 0, 0),
            noteEvent(361, RenderEventKind::NoteOn, 0, 60, 127, 1),
            noteEvent(960, RenderEventKind::NoteOff, 0, 60, 127, 1),
        });
        const std::vector<float> out = renderFrom(snapshot, 9000);
        // Note starts at 9025 (local 25): local 26 is its first advance after the bend.
        CHECK(out[25 * 2] == 0.0f);
        checkClose(leftAt(out, 26), std::sin(delta * bendRatio(0)) * 0.1, 1e-7);
        checkClose(leftAt(out, 125), std::sin(100.0 * delta * bendRatio(0)) * 0.1, 1e-7);
    }

    // Same-sample [16383, 0] at 6000 folds into one point holding the last ratio.
    {
        RenderSnapshot snapshot = singleTrackSnapshot({
            bendEvent(240, 0, 0, 16383),
            bendEvent(240, 0, 0, 0),
            noteEvent(241, RenderEventKind::NoteOn, 0, 60, 127, 1),
            noteEvent(960, RenderEventKind::NoteOff, 0, 60, 127, 1),
        });
        const std::vector<float> out = renderFrom(snapshot, 6001);
        // NoteOn at 6025 (tick 241) is local frame 24; local 25 is its first bent advance
        // (ratio 0, the last of the two same-sample bends).
        CHECK(out[24 * 2] == 0.0f);
        checkClose(leftAt(out, 25), std::sin(delta * bendRatio(0)) * 0.1, 1e-7);
        checkClose(leftAt(out, 124), std::sin(100.0 * delta * bendRatio(0)) * 0.1, 1e-7);
    }

    // No PitchBend at all: the ratio stays 1.0 after locate.
    {
        const RenderSnapshot snapshot = singleTrackSnapshot({
            noteEvent(480, RenderEventKind::NoteOn, 0, 60, 127, 1),
            noteEvent(960, RenderEventKind::NoteOff, 0, 60, 127, 1),
        });
        const std::vector<float> out = renderFrom(snapshot, 12000);
        for (std::size_t i = 0; i < 128; ++i) {
            checkClose(leftAt(out, i), flatVoice(i, 60, 127, kSampleRate), 1e-7);
        }
    }
}

TEST_CASE(rendererSnapshotSwitchRestoresNewSnapshotBendRatio) {
    // Old snapshot bends down (0) at tick 0; new snapshot has no bend and a note at the
    // switch frame 1200. locate restores 1.0, so the new voice sounds unbent.
    RenderSnapshot oldSnapshot = singleTrackSnapshot({
        bendEvent(0, 0, 0, 0),
        noteEvent(0, RenderEventKind::NoteOn, 0, 60, 127, 1),
        noteEvent(960, RenderEventKind::NoteOff, 0, 60, 127, 1),
    });
    RenderSnapshot newSnapshot = singleTrackSnapshot({
        noteEvent(48, RenderEventKind::NoteOn, 0, 69, 127, 2),
        noteEvent(960, RenderEventKind::NoteOff, 0, 69, 127, 2),
    });
    const RenderConfig config{kSampleRate, kBlockSize};
    PlaybackSession session(oldSnapshot, config);
    session.play();
    const std::vector<float> before = streamPlayback(session, 1200, 128);
    CHECK(session.positionFrames() == 1200);
    const double delta69 = phaseIncrement(69, kSampleRate);
    checkClose(leftAt(before, 1199),
               std::sin(1199.0 * phaseIncrement(60, kSampleRate) * bendRatio(0)) * 0.1, 1e-7);
    CHECK(std::fabs(leftAt(before, 1199) - flatVoice(1199, 60, 127, kSampleRate)) > 0.05);
    session.updateSnapshot(newSnapshot);
    const std::vector<float> after = renderSessionBlock(session, 512);
    CHECK(session.positionFrames() == 1200 + 512);
    checkClose(leftAt(after, 1), std::sin(delta69) * 0.1, 1e-7);
    checkClose(leftAt(after, 100), std::sin(100.0 * delta69) * 0.1, 1e-7);
    // A stale down-bend would still be audible at frame 100.
    CHECK(std::fabs(leftAt(after, 100) - std::sin(100.0 * delta69 * bendRatio(0)) * 0.1) > 0.01);
    checkClose(leftAt(after, 511), std::sin(511.0 * delta69) * 0.1, 1e-6);
}

TEST_CASE(rendererSnapshotSwitchFromPlainRestoresNewSnapshotBendRatio) {
    // Reverse: the old snapshot is unbent, the new one bends up (16383) at tick 0, before
    // the switch frame 1200. locate restores the new snapshot's ratio for its new note.
    RenderSnapshot oldSnapshot = singleTrackSnapshot({
        noteEvent(0, RenderEventKind::NoteOn, 0, 60, 127, 1),
        noteEvent(960, RenderEventKind::NoteOff, 0, 60, 127, 1),
    });
    RenderSnapshot newSnapshot = singleTrackSnapshot({
        bendEvent(0, 0, 0, 16383),
        noteEvent(48, RenderEventKind::NoteOn, 0, 69, 127, 2),
        noteEvent(960, RenderEventKind::NoteOff, 0, 69, 127, 2),
    });
    const RenderConfig config{kSampleRate, kBlockSize};
    PlaybackSession session(oldSnapshot, config);
    session.play();
    const std::vector<float> before = streamPlayback(session, 1200, 128);
    checkClose(leftAt(before, 1199), flatVoice(1199, 60, 127, kSampleRate), 1e-7);
    session.updateSnapshot(newSnapshot);
    const std::vector<float> after = streamPlayback(session, 1024, 256);
    CHECK(session.positionFrames() == 1200 + 1024);
    const double delta69 = phaseIncrement(69, kSampleRate);
    checkClose(leftAt(after, 1), std::sin(delta69 * bendRatio(16383)) * 0.1, 1e-7);
    checkClose(leftAt(after, 100), std::sin(100.0 * delta69 * bendRatio(16383)) * 0.1, 1e-7);
    CHECK(std::fabs(leftAt(after, 100) - std::sin(100.0 * delta69) * 0.1) > 0.05);
}

TEST_CASE(rendererFourControlKindsBlockSizeIndependentAndDeterministic) {
    // A built project with CC7, CC11, CC64 and PitchBend together renders sample-identically
    // at block sizes 32/64/512 and byte-identically across two runs.
    Project project;
    project.tempoMap = {{0, 500000}};
    project.timeSignatures = {{0, 4, 4}};
    Track track = makeCoreTrack("t1", "Track");
    Clip clip;
    clip.id = "c1";
    clip.lengthTicks = 1920;
    clip.notes = {
        Note{"n1", 60, 127, 0, 0, 480},
        Note{"n2", 67, 100, 0, 760, 200},
    };
    clip.controlEvents = {
        ControlEvent{"e1", 0, ControlEventType::ControlChange, 0, 7, 100, 0},
        ControlEvent{"e2", 120, ControlEventType::ControlChange, 0, 11, 90, 0},
        ControlEvent{"e3", 240, ControlEventType::ControlChange, 0, 64, 127, 0},
        ControlEvent{"e4", 300, ControlEventType::PitchBend, 0, 0, 16383, 0},
        ControlEvent{"e5", 360, ControlEventType::PitchBend, 0, 0, 9000, 0},
        ControlEvent{"e6", 540, ControlEventType::PitchBend, 0, 0, 0, 0},
        ControlEvent{"e7", 720, ControlEventType::ControlChange, 0, 64, 0, 0},
        ControlEvent{"e8", 800, ControlEventType::PitchBend, 0, 0, 8192, 0},
    };
    track.clips = {clip};
    project.tracks = {track};
    project.nextId = 12;
    const RenderSnapshot snapshot = buildRenderSnapshot(project);
    CHECK(snapshot.events.size() == 12);
    const OfflineRenderResult r32 = renderOffline(snapshot, {kSampleRate, 32});
    const OfflineRenderResult r64 = renderOffline(snapshot, {kSampleRate, 64});
    const OfflineRenderResult r512 = renderOffline(snapshot, {kSampleRate, 512});
    CHECK(r32.frameCount == 24000 + kPedalReleaseSamples);
    CHECK(r64.frameCount == r32.frameCount);
    CHECK(r512.frameCount == r32.frameCount);
    checkVectorEquals(r32.interleaved, r64.interleaved);
    checkVectorEquals(r64.interleaved, r512.interleaved);
    const OfflineRenderResult again = renderOffline(snapshot, {kSampleRate, 512});
    CHECK(std::memcmp(again.interleaved.data(), r512.interleaved.data(),
                      r512.interleaved.size() * sizeof(float)) == 0);
    // The bend is audible: the bent region differs from the same project with center bends.
    Project centered = project;
    for (ControlEvent& event : centered.tracks[0].clips[0].controlEvents) {
        if (event.type == ControlEventType::PitchBend) event.value = 8192;
    }
    const OfflineRenderResult flat =
        renderOffline(buildRenderSnapshot(centered), {kSampleRate, 512});
    CHECK(flat.frameCount == r512.frameCount);
    CHECK(std::fabs(leftAt(r512, 15000) - leftAt(flat, 15000)) > 0.01);
}

TEST_CASE(rendererPitchBendNoControlRegressionIsByteIdentical) {
    // A project without any control event renders identically twice and matches the
    // hand-written default-preset reference, as the v0.5.0 output did.
    Project project;
    project.tempoMap = {{0, 500000}};
    project.timeSignatures = {{0, 4, 4}};
    Track track = makeCoreTrack("t1", "Track");
    Clip clip;
    clip.id = "c1";
    clip.lengthTicks = 960;
    clip.notes = {Note{"n1", 69, 127, 0, 0, 480}};
    track.clips = {clip};
    project.tracks = {track};
    const RenderSnapshot snapshot = buildRenderSnapshot(project);
    CHECK(snapshot.events.size() == 2);
    const OfflineRenderResult first = renderOffline(snapshot, {kSampleRate, kBlockSize});
    const OfflineRenderResult second = renderOffline(snapshot, {kSampleRate, kBlockSize});
    CHECK(first.frameCount == 14400);
    CHECK(std::memcmp(first.interleaved.data(), second.interleaved.data(),
                      first.interleaved.size() * sizeof(float)) == 0);
    for (std::size_t frame = 0; frame < 12000; ++frame) {
        const double expected = flatVoice(frame, 69, 127, kSampleRate) * pedalEnvelope(frame);
        checkClose(leftAt(first, frame), expected, 1e-7);
        checkClose(rightAt(first, frame), expected, 1e-7);
    }
}

// Built project of docs/data-models.md 12.7: one track, clip 0..1920, note n3 pitch 60
// channel 0 0..480, CC64=127@240, CC7=64@480, CC64=0@720.
Project dataModel127Project() {
    Project project;
    project.tempoMap = {{0, 500000}};
    project.timeSignatures = {{0, 4, 4}};
    Track track = makeCoreTrack("t1", "Track");
    Clip clip;
    clip.id = "c2";
    clip.lengthTicks = 1920;
    clip.notes = {Note{"n3", 60, 127, 0, 0, 480}};
    clip.controlEvents = {
        ControlEvent{"e1", 240, ControlEventType::ControlChange, 0, 64, 127, 0},
        ControlEvent{"e2", 480, ControlEventType::ControlChange, 0, 7, 64, 0},
        ControlEvent{"e3", 720, ControlEventType::ControlChange, 0, 64, 0, 0},
    };
    track.clips = {clip};
    project.tracks = {track};
    project.nextId = 8;
    return project;
}

TEST_CASE(rendererDataModel127ExampleEventsFramesAndRelease) {
    const Project project = dataModel127Project();
    const RenderSnapshot snapshot = buildRenderSnapshot(project);
    CHECK(snapshot.events.size() == 5);
    CHECK(snapshot.endTick == 720);
    CHECK((snapshot.events[0] == RenderEvent{0, RenderEventKind::NoteOn, 0, 60, 127, 1, 0, 0, 0}));
    CHECK((snapshot.events[1] ==
           RenderEvent{240, RenderEventKind::ControlChange, 0, 0, 0, 0, 0, 64, 127}));
    CHECK((snapshot.events[2] ==
           RenderEvent{480, RenderEventKind::ControlChange, 0, 0, 0, 0, 0, 7, 64}));
    CHECK((snapshot.events[3] == RenderEvent{480, RenderEventKind::NoteOff, 0, 60, 127, 1, 0, 0, 0}));
    CHECK((snapshot.events[4] ==
           RenderEvent{720, RenderEventKind::ControlChange, 0, 0, 0, 0, 0, 64, 0}));

    Renderer renderer(snapshot);
    renderer.prepare({kSampleRate, kBlockSize});
    CHECK(renderer.totalFrames() == 20400);
    const OfflineRenderResult result = renderOffline(snapshot, {kSampleRate, kBlockSize});
    CHECK(result.frameCount == 20400);

    const double target = 64.0 / 127.0;
    const double a = gainSmoothing(kSampleRate);
    // CC7=64 at 12000: the NoteOff at 12000 was held by the pedal, so the voice keeps its
    // sustain envelope; frame 12000 takes the first gain step and 15000 has settled.
    checkClose(leftAt(result, 12000),
               flatVoice(12000, 60, 127, kSampleRate) * 0.70 * (1.0 + a * (target - 1.0)), 1e-7);
    checkClose(leftAt(result, 15000),
               flatVoice(15000, 60, 127, kSampleRate) * 0.70 *
                   gainAfter(1.0, target, 3001, kSampleRate),
               1e-7);
    CHECK(std::fabs(leftAt(result, 15000)) > 1e-3);
    checkClose(leftAt(result, 17000),
               flatVoice(17000, 60, 127, kSampleRate) * 0.70 *
                   gainAfter(1.0, target, 5001, kSampleRate),
               1e-7);
    // CC64=0 at 18000 releases the sustained voice for 2400 samples (to 20400), with the
    // gain settled at 64/127.
    checkClose(leftAt(result, 18000),
               flatVoice(18000, 60, 127, kSampleRate) * 0.70 * target, 1e-7);
    checkClose(leftAt(result, 18600),
               flatVoice(18600, 60, 127, kSampleRate) * 0.70 * 0.75 * target, 1e-7);
    checkClose(leftAt(result, 19200),
               flatVoice(19200, 60, 127, kSampleRate) * 0.70 * 0.50 * target, 1e-7);
    checkClose(leftAt(result, 20399),
               flatVoice(20399, 60, 127, kSampleRate) * 0.70 / 2400.0 * target, 1e-7);

    // Without the pedal the NoteOff at 12000 releases immediately: 12000..14399 decays to
    // zero and the run ends at 14400.
    Project unpedaled = project;
    unpedaled.tracks[0].clips[0].controlEvents = {
        ControlEvent{"e2", 480, ControlEventType::ControlChange, 0, 7, 64, 0},
    };
    const RenderSnapshot unpedaledSnapshot = buildRenderSnapshot(unpedaled);
    Renderer unpedaledRenderer(unpedaledSnapshot);
    unpedaledRenderer.prepare({kSampleRate, kBlockSize});
    CHECK(unpedaledRenderer.totalFrames() == 12000 + kPedalReleaseSamples);
    const OfflineRenderResult released = renderOffline(unpedaledSnapshot, {kSampleRate, kBlockSize});
    CHECK(released.frameCount == 14400);
    checkClose(leftAt(released, 12000),
               flatVoice(12000, 60, 127, kSampleRate) * 0.70 * (1.0 + a * (target - 1.0)), 1e-7);
    checkClose(leftAt(released, 13200),
               flatVoice(13200, 60, 127, kSampleRate) * 0.70 * 0.50 *
                   gainAfter(1.0, target, 1201, kSampleRate),
               1e-7);
    checkClose(leftAt(released, 14399),
               flatVoice(14399, 60, 127, kSampleRate) * 0.70 / 2400.0 *
                   gainAfter(1.0, target, 2400, kSampleRate),
               1e-7);
}

TEST_CASE(rendererDataModel127LocateRestoresGainPedalAndBend) {
    // locate(15000): no note chase (voices cleared, 15000..15999 silent); CC7=64@12000 and
    // CC64=127@6000 are restored, bendRatio stays 1.0. The restored state is observed by
    // a voice started after the locate.
    const Project project = dataModel127Project();
    const RenderSnapshot snapshot = buildRenderSnapshot(project);
    const double target = 64.0 / 127.0;

    // Modified project adds a note from tick 640 (16000) to tick 680 (17000): its NoteOff
    // is held by the restored pedal until CC64=0 at 18000 and released to 20400.
    Project modified = project;
    modified.tracks[0].clips[0].notes.push_back(Note{"n4", 67, 127, 0, 640, 40});
    const RenderSnapshot modifiedSnapshot = buildRenderSnapshot(modified);
    const OfflineRenderResult offline = renderOffline(modifiedSnapshot, {kSampleRate, kBlockSize});
    CHECK(offline.frameCount == 20400);
    const double delta67 = phaseIncrement(67, kSampleRate);
    // Offline: the original n3 voice is still held by the pedal until 18000, so 17500 is
    // the sum of n3 and n4, both at the settled 64/127 gain and both unbent.
    checkClose(leftAt(offline, 17500),
               flatVoice(17500, 60, 127, kSampleRate) * 0.70 * target +
                   std::sin(1500.0 * delta67) * 0.1 * pedalEnvelope(1500) * target,
               1e-7);

    const std::vector<float> after = renderFrom(modifiedSnapshot, 15000);
    CHECK(after.size() == static_cast<std::size_t>(20400 - 15000) * 2);
    for (std::size_t frame = 0; frame < 1000; ++frame) {
        CHECK(after[frame * 2] == 0.0f);
        CHECK(after[frame * 2 + 1] == 0.0f);
    }
    // New voice: age 1 at 16001. The restored gain applies immediately (64/127, not 1.0),
    // the bend ratio is 1.0 (unbent phase), and the NoteOff at 17000 is sustained.
    checkClose(leftAt(after, 16001 - 15000),
               std::sin(delta67) * 0.1 * pedalEnvelope(1) * target, 1e-7);
    checkClose(leftAt(after, 16500 - 15000),
               std::sin(500.0 * delta67) * 0.1 * pedalEnvelope(500) * target, 1e-7);
    checkClose(leftAt(after, 17000 - 15000),
               std::sin(1000.0 * delta67) * 0.1 * pedalEnvelope(1000) * target, 1e-7);
    const double at17500 = std::sin(1500.0 * delta67) * 0.1 * pedalEnvelope(1500) * target;
    checkClose(leftAt(after, 17500 - 15000), at17500, 1e-7);
    // A restored pedal that was up would have released the voice at 17000 instead: at
    // 17500 the release age would be 500, so the release envelope would be 1900/2400.
    const double ifReleased =
        std::sin(1500.0 * delta67) * 0.1 * pedalEnvelope(1000) * (1900.0 / 2400.0) * target;
    CHECK(std::fabs(at17500 - ifReleased) > 1e-3);
    checkClose(leftAt(after, 18500 - 15000),
               std::sin(2500.0 * delta67) * 0.1 * pedalEnvelope(2000) * (1900.0 / 2400.0) * target,
               1e-7);
    checkClose(leftAt(after, 20399 - 15000),
               std::sin(4399.0 * delta67) * 0.1 * pedalEnvelope(2000) / 2400.0 * target, 1e-7);

    // The unmodified example located at 15000: the pending CC64=0 at 18000 finds no voice,
    // and the rest of the run stays silent to 20400.
    const std::vector<float> silent = renderFrom(snapshot, 15000);
    CHECK(silent.size() == static_cast<std::size_t>(20400 - 15000) * 2);
    for (const float sample : silent) {
        CHECK(sample == 0.0f);
    }
}
