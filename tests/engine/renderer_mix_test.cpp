#include "test_framework.hpp"

#include "daw/core/document.hpp"
#include "daw/core/tempo_map.hpp"
#include "daw/engine/render_snapshot.hpp"
#include "daw/engine/renderer.hpp"
#include "daw/engine/synth_preset.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

using namespace daw::core;
using namespace daw::engine;
using namespace daw::test;

namespace {

// Constant 1.0 envelope with no release tail: keeps mix and automation math isolated
// from the envelope under test.
const SynthPreset kFlatPreset{Waveform::Sine, 0.0, 0.0, 1.0, 0.0, 0.0};
const SynthPreset kDefaultPreset{Waveform::Sine, 0.005, 0.080, 0.70, 0.050, 0.0};

void checkClose(double actual, double expected, double tolerance) {
    if (!(std::fabs(actual - expected) <= tolerance)) {
        throw Failure("expected " + std::to_string(expected) + ", got " +
                      std::to_string(actual) + " (tolerance " + std::to_string(tolerance) + ")");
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

RenderTrack makeTrack(double gain = 1.0, double pan = 0.0, bool audible = true,
                      SynthPreset preset = kFlatPreset) {
    RenderTrack track;
    track.gain = gain;
    track.pan = pan;
    track.audible = audible;
    track.preset = preset;
    return track;
}

RenderAutomationLane makeLane(std::string parameter, std::vector<AutomationPoint> points) {
    return RenderAutomationLane{std::move(parameter), std::move(points)};
}

RenderSnapshot makeSnapshot(std::vector<RenderTrack> tracks, std::vector<RenderEvent> events,
                            std::vector<TempoEvent> tempoMap = {{0, 500000}}) {
    RenderSnapshot snapshot;
    snapshot.tempoMap = std::move(tempoMap);
    snapshot.tracks = std::move(tracks);
    snapshot.events = std::move(events);
    return snapshot;
}

// One note on track 0: 12000 frames at 48 kHz for NoteOn@0 / NoteOff@480 with the flat preset.
RenderSnapshot singleNoteSnapshot(RenderTrack track, int pitch = 69, int velocity = 127,
                                  Tick noteOnTick = 0, Tick noteOffTick = 480) {
    return makeSnapshot(
        {std::move(track)},
        {noteEvent(noteOnTick, RenderEventKind::NoteOn, 0, pitch, velocity, 1),
         noteEvent(noteOffTick, RenderEventKind::NoteOff, 0, pitch, velocity, 1)});
}

double leftAt(const OfflineRenderResult& result, std::size_t frame) {
    return static_cast<double>(result.interleaved[frame * 2]);
}

double rightAt(const OfflineRenderResult& result, std::size_t frame) {
    return static_cast<double>(result.interleaved[frame * 2 + 1]);
}

// Curve per docs/data-models.md 9.3 evaluated independently, used as the expected multiplier.
double curveValue(const std::vector<AutomationPoint>& points, int sampleRate, std::uint64_t s) {
    const TempoMap tempo(std::vector<TempoEvent>{{0, 500000}});
    std::vector<std::pair<std::uint64_t, double>> frames;
    for (const AutomationPoint& point : points) {
        const std::uint64_t frame = tempo.framesForTick(point.tick, sampleRate);
        if (!frames.empty() && frames.back().first == frame) {
            frames.back().second = point.value;
        } else {
            frames.emplace_back(frame, point.value);
        }
    }
    if (s <= frames.front().first) return frames.front().second;
    if (s >= frames.back().first) return frames.back().second;
    for (std::size_t i = 0; i + 1 < frames.size(); ++i) {
        if (frames[i].first == s) return frames[i].second;
        if (frames[i].first < s && s < frames[i + 1].first) {
            const double t = static_cast<double>(s - frames[i].first) /
                             static_cast<double>(frames[i + 1].first - frames[i].first);
            return frames[i].second + (frames[i + 1].second - frames[i].second) * t;
        }
    }
    return frames.back().second;
}

double balanceLeft(double pan) {
    return pan <= 0.0 ? 1.0 : 1.0 - pan;
}

double balanceRight(double pan) {
    return pan >= 0.0 ? 1.0 : 1.0 + pan;
}

void checkEquals(const OfflineRenderResult& actual, const OfflineRenderResult& expected) {
    CHECK(actual.frameCount == expected.frameCount);
    CHECK(actual.interleaved.size() == expected.interleaved.size());
    for (std::size_t i = 0; i < actual.interleaved.size(); ++i) {
        if (!(actual.interleaved[i] == expected.interleaved[i])) {
            throw Failure("interleaved mismatch at " + std::to_string(i) + ": expected " +
                          std::to_string(expected.interleaved[i]) + ", got " +
                          std::to_string(actual.interleaved[i]));
        }
    }
}

}  // namespace

TEST_CASE(mixTwoTracksSumInterleavedGains) {
    // Same note on two tracks, gain 1.0 and 0.5: the track accumulators sum to 1.5x the
    // single-track reference, and the result is not clamped or limited.
    const OfflineRenderResult ref =
        renderOffline(singleNoteSnapshot(makeTrack(1.0)), {48000, 512});
    CHECK(ref.frameCount == 12000);

    const RenderSnapshot two = makeSnapshot(
        {makeTrack(1.0), makeTrack(0.5)},
        {noteEvent(0, RenderEventKind::NoteOn, 0, 69, 127, 1),
         noteEvent(0, RenderEventKind::NoteOn, 1, 69, 127, 2),
         noteEvent(480, RenderEventKind::NoteOff, 0, 69, 127, 1),
         noteEvent(480, RenderEventKind::NoteOff, 1, 69, 127, 2)});
    const OfflineRenderResult result = renderOffline(two, {48000, 512});
    CHECK(result.frameCount == 12000);
    for (std::size_t frame = 0; frame < result.frameCount; ++frame) {
        checkClose(leftAt(result, frame), leftAt(ref, frame) * 1.5, 1e-7);
        checkClose(rightAt(result, frame), rightAt(ref, frame) * 1.5, 1e-7);
    }
}

TEST_CASE(mixStaticGainTwentyIsNotClampedOrLimited) {
    const OfflineRenderResult unity =
        renderOffline(singleNoteSnapshot(makeTrack(1.0)), {48000, 512});
    const OfflineRenderResult loud =
        renderOffline(singleNoteSnapshot(makeTrack(20.0)), {48000, 512});
    CHECK(loud.frameCount == unity.frameCount);
    bool anyAboveUnity = false;
    for (std::size_t frame = 0; frame < loud.frameCount; ++frame) {
        checkClose(leftAt(loud, frame), leftAt(unity, frame) * 20.0, 1e-5);
        checkClose(rightAt(loud, frame), rightAt(unity, frame) * 20.0, 1e-5);
        if (std::fabs(leftAt(loud, frame)) > 1.0) anyAboveUnity = true;
    }
    CHECK(anyAboveUnity);
}

TEST_CASE(mixPanFollowsBalanceLaw) {
    const OfflineRenderResult center =
        renderOffline(singleNoteSnapshot(makeTrack(1.0, 0.0)), {48000, 512});
    for (std::size_t frame = 0; frame < center.frameCount; ++frame) {
        CHECK(leftAt(center, frame) == rightAt(center, frame));
    }

    const auto checkPan = [&center](double pan, double gain) {
        const OfflineRenderResult panned =
            renderOffline(singleNoteSnapshot(makeTrack(gain, pan)), {48000, 512});
        CHECK(panned.frameCount == center.frameCount);
        for (std::size_t frame = 0; frame < panned.frameCount; ++frame) {
            const double ref = leftAt(center, frame);
            checkClose(leftAt(panned, frame), ref * gain * balanceLeft(pan), 1e-7);
            checkClose(rightAt(panned, frame), ref * gain * balanceRight(pan), 1e-7);
        }
    };
    checkPan(-0.25, 1.0);
    checkPan(-1.0, 1.0);
    checkPan(0.25, 1.0);
    checkPan(1.0, 1.0);
    checkPan(-0.5, 2.0);
    checkPan(0.5, 2.0);

    // Ratios follow the balance law: pan<0 right/left = 1 + pan; pan>0 left/right = 1 - pan.
    const OfflineRenderResult leftBias =
        renderOffline(singleNoteSnapshot(makeTrack(1.0, -0.25)), {48000, 512});
    const OfflineRenderResult rightBias =
        renderOffline(singleNoteSnapshot(makeTrack(1.0, 0.25)), {48000, 512});
    const std::size_t frame = 100;
    CHECK(std::fabs(leftAt(leftBias, frame)) > 1e-3);
    CHECK(std::fabs(rightAt(rightBias, frame)) > 1e-3);
    checkClose(rightAt(leftBias, frame) / leftAt(leftBias, frame), 0.75, 1e-6);
    checkClose(leftAt(rightBias, frame) / rightAt(rightBias, frame), 0.75, 1e-6);
    checkClose(leftAt(renderOffline(singleNoteSnapshot(makeTrack(1.0, -1.0)), {48000, 512}), frame),
               leftAt(center, frame), 1e-7);
    CHECK(rightAt(renderOffline(singleNoteSnapshot(makeTrack(1.0, -1.0)), {48000, 512}), frame) ==
          0.0f);
    CHECK(leftAt(renderOffline(singleNoteSnapshot(makeTrack(1.0, 1.0)), {48000, 512}), frame) ==
          0.0f);
}

TEST_CASE(mixInaudibleTrackContributesZero) {
    const OfflineRenderResult alone =
        renderOffline(singleNoteSnapshot(makeTrack(1.0, 0.0, false)), {48000, 512});
    CHECK(alone.frameCount == 12000);
    for (const float sample : alone.interleaved) {
        CHECK(sample == 0.0f);
    }

    // An inaudible track next to an audible one must not change the audible output.
    const OfflineRenderResult audibleRef =
        renderOffline(singleNoteSnapshot(makeTrack(1.0, 0.0, true)), {48000, 512});
    const RenderSnapshot two = makeSnapshot(
        {makeTrack(1.0, 0.0, false), makeTrack(1.0, 0.0, true)},
        {noteEvent(0, RenderEventKind::NoteOn, 0, 69, 127, 1),
         noteEvent(0, RenderEventKind::NoteOn, 1, 69, 127, 2),
         noteEvent(480, RenderEventKind::NoteOff, 0, 69, 127, 1),
         noteEvent(480, RenderEventKind::NoteOff, 1, 69, 127, 2)});
    checkEquals(renderOffline(two, {48000, 512}), audibleRef);

    // Automation on an inaudible track still contributes nothing.
    RenderTrack silenced = makeTrack(1.0, 0.0, false);
    silenced.automation = {makeLane("gain", {{0, 5.0}})};
    const OfflineRenderResult automated =
        renderOffline(singleNoteSnapshot(silenced), {48000, 512});
    CHECK(automated.frameCount == 12000);
    for (const float sample : automated.interleaved) {
        CHECK(sample == 0.0f);
    }
}

TEST_CASE(mixGainAutomationLinearRisingAndFalling) {
    // Expected = reference (automation=[], gain=1, pan=0) * curve(s), sample by sample.
    RenderTrack track = makeTrack(1.0, 0.0);
    const OfflineRenderResult ref = renderOffline(singleNoteSnapshot(track), {48000, 512});

    const std::vector<AutomationPoint> rising{{0, 0.0}, {480, 1.0}};
    track.automation = {makeLane("gain", rising)};
    const OfflineRenderResult up = renderOffline(singleNoteSnapshot(track), {48000, 512});
    CHECK(up.frameCount == ref.frameCount);
    for (std::size_t frame = 0; frame < up.frameCount; ++frame) {
        const double curve = curveValue(rising, 48000, frame);
        checkClose(leftAt(up, frame), leftAt(ref, frame) * curve, 1e-6);
        checkClose(rightAt(up, frame), rightAt(ref, frame) * curve, 1e-6);
    }
    checkClose(leftAt(up, 6000), leftAt(ref, 6000) * 0.5, 1e-6);
    checkClose(leftAt(up, 11999), leftAt(ref, 11999) * (11999.0 / 12000.0), 1e-6);

    const std::vector<AutomationPoint> falling{{0, 1.0}, {480, 0.0}};
    track.automation = {makeLane("gain", falling)};
    const OfflineRenderResult down = renderOffline(singleNoteSnapshot(track), {48000, 512});
    for (std::size_t frame = 0; frame < down.frameCount; ++frame) {
        const double curve = curveValue(falling, 48000, frame);
        checkClose(leftAt(down, frame), leftAt(ref, frame) * curve, 1e-6);
    }
    checkClose(leftAt(down, 6000), leftAt(ref, 6000) * 0.5, 1e-6);
    checkClose(leftAt(down, 11999), leftAt(ref, 11999) * (1.0 / 12000.0), 1e-6);
}

TEST_CASE(mixPanAutomationMatchesBalanceLawCurve) {
    RenderTrack track = makeTrack(1.0, 0.0);
    const OfflineRenderResult ref = renderOffline(singleNoteSnapshot(track), {48000, 512});

    // -1 (full left) -> +1 (full right), crossing center at sample 6000.
    const std::vector<AutomationPoint> sweep{{0, -1.0}, {480, 1.0}};
    track.automation = {makeLane("pan", sweep)};
    const OfflineRenderResult panned = renderOffline(singleNoteSnapshot(track), {48000, 512});
    CHECK(panned.frameCount == ref.frameCount);
    bool sawNonZeroLeft = false;
    bool sawNonZeroRight = false;
    for (std::size_t frame = 0; frame < panned.frameCount; ++frame) {
        const double pan = std::clamp(curveValue(sweep, 48000, frame), -1.0, 1.0);
        const double refLeft = leftAt(ref, frame);
        const double refRight = rightAt(ref, frame);
        if (refLeft != 0.0) {
            checkClose(leftAt(panned, frame), refLeft * balanceLeft(pan), 1e-7);
            sawNonZeroLeft = true;
        }
        if (refRight != 0.0) {
            checkClose(rightAt(panned, frame), refRight * balanceRight(pan), 1e-7);
            sawNonZeroRight = true;
        }
    }
    CHECK(sawNonZeroLeft);
    CHECK(sawNonZeroRight);

    // Frame 1 is just right of full left: the right channel is tiny but non-zero, and
    // matches the balance law exactly.
    const double panAtOne = -1.0 + 2.0 * (1.0 / 12000.0);
    CHECK(std::fabs(leftAt(ref, 1)) > 0.0);
    checkClose(rightAt(panned, 1), rightAt(ref, 1) * balanceRight(panAtOne), 1e-9);
    // Center at sample 6000: both channels match the reference.
    checkClose(leftAt(panned, 6000), leftAt(ref, 6000), 1e-7);
    checkClose(rightAt(panned, 6000), rightAt(ref, 6000), 1e-7);
    // Final frame is just left of full right: left channel tiny, right matches reference.
    const double panAtEnd = -1.0 + 2.0 * (11999.0 / 12000.0);
    CHECK(std::fabs(rightAt(ref, 11999)) > 0.0);
    checkClose(leftAt(panned, 11999), leftAt(ref, 11999) * balanceLeft(panAtEnd), 1e-9);
    checkClose(rightAt(panned, 11999), rightAt(ref, 11999), 1e-7);
}

TEST_CASE(mixAutomationHoldsEndpointsAndControlPoints) {
    RenderTrack track = makeTrack(1.0, 0.0);
    const OfflineRenderResult ref = renderOffline(singleNoteSnapshot(track), {48000, 512});

    // Ticks 96 / 240 / 384 are frames 2400 / 6000 / 9600 at 48 kHz, 120 BPM.
    const std::vector<AutomationPoint> curved{{96, 0.25}, {240, 0.75}, {384, 0.25}};
    track.automation = {makeLane("gain", curved)};
    const OfflineRenderResult result = renderOffline(singleNoteSnapshot(track), {48000, 512});
    CHECK(result.frameCount == ref.frameCount);
    for (std::size_t frame = 0; frame < ref.frameCount; ++frame) {
        checkClose(leftAt(result, frame), leftAt(ref, frame) * curveValue(curved, 48000, frame),
                   1e-6);
    }
    // Before the first point: first point's value.
    checkClose(leftAt(result, 100), leftAt(ref, 100) * 0.25, 1e-7);
    checkClose(leftAt(result, 2399), leftAt(ref, 2399) * 0.25, 1e-7);
    // On a control point frame: exactly that point's value.
    checkClose(leftAt(result, 2400), leftAt(ref, 2400) * 0.25, 1e-7);
    checkClose(leftAt(result, 6000), leftAt(ref, 6000) * 0.75, 1e-7);
    checkClose(leftAt(result, 9600), leftAt(ref, 9600) * 0.25, 1e-7);
    // Midpoint between 2400 and 6000, and between 6000 and 9600.
    checkClose(leftAt(result, 4200), leftAt(ref, 4200) * 0.5, 1e-6);
    checkClose(leftAt(result, 7800), leftAt(ref, 7800) * 0.5, 1e-6);
    // After the last point: last point's value.
    checkClose(leftAt(result, 11999), leftAt(ref, 11999) * 0.25, 1e-7);

    // Single-point lane always uses that point's value.
    track.automation = {makeLane("gain", {{192, 0.6}})};
    const OfflineRenderResult single = renderOffline(singleNoteSnapshot(track), {48000, 512});
    CHECK(single.frameCount == ref.frameCount);
    for (std::size_t frame = 0; frame < single.frameCount; ++frame) {
        checkClose(leftAt(single, frame), leftAt(ref, frame) * 0.6, 1e-7);
        checkClose(rightAt(single, frame), rightAt(ref, frame) * 0.6, 1e-7);
    }

    // Endpoint hold for pan: full left before the first point, full right after the last.
    const std::vector<AutomationPoint> panHold{{96, -1.0}, {192, 1.0}};
    track.automation = {makeLane("pan", panHold)};
    const OfflineRenderResult panResult = renderOffline(singleNoteSnapshot(track), {48000, 512});
    for (std::size_t frame = 0; frame < panResult.frameCount; ++frame) {
        const double pan = curveValue(panHold, 48000, frame);
        checkClose(leftAt(panResult, frame), leftAt(ref, frame) * balanceLeft(pan), 1e-7);
        checkClose(rightAt(panResult, frame), rightAt(ref, frame) * balanceRight(pan), 1e-7);
    }
    CHECK(rightAt(panResult, 1000) == 0.0f);
    CHECK(leftAt(panResult, 11999) == 0.0f);
}

TEST_CASE(mixAutomationSameFrameDedupeKeepsLastTick) {
    // sampleRate 480 at 120 BPM / PPQ 960 is 0.25 frames per tick: ticks 0 and 1 both
    // convert to frame 0, and tick 2 is the first tick on frame 1. The default preset
    // releases in 24 frames, so a NoteOff at tick 1920 still yields a non-empty render.
    const int sampleRate = 480;
    const OfflineRenderResult ref = renderOffline(
        singleNoteSnapshot(makeTrack(1.0, 0.0, true, kDefaultPreset), 69, 127, 0, 1920),
        {sampleRate, 64});
    CHECK(ref.frameCount > 0);

    // Tick 0 -> 0.25, tick 1 -> 0.75: the last tick at frame 0 wins (0.75), and tick 1920
    // (frame 480) ends the interpolation.
    RenderTrack track = makeTrack(1.0, 0.0, true, kDefaultPreset);
    track.automation = {makeLane("gain", {{0, 0.25}, {1, 0.75}, {1920, 0.5}})};
    const OfflineRenderResult result = renderOffline(
        singleNoteSnapshot(track, 69, 127, 0, 1920), {sampleRate, 64});
    CHECK(result.frameCount == ref.frameCount);
    for (std::size_t frame = 0; frame < result.frameCount; ++frame) {
        const double curve =
            curveValue({{0, 0.25}, {1, 0.75}, {1920, 0.5}}, sampleRate, frame);
        checkClose(leftAt(result, frame), leftAt(ref, frame) * curve, 1e-6);
        checkClose(rightAt(result, frame), rightAt(ref, frame) * curve, 1e-6);
    }
    // First audible frame sits on the deduped first point (0.75), not on tick 0's 0.25.
    CHECK(std::fabs(leftAt(ref, 1)) > 0.0);
    checkClose(leftAt(result, 1), leftAt(ref, 1) * curveValue({{0, 0.25}, {1, 0.75}, {1920, 0.5}},
                                                              sampleRate, 1),
               1e-6);
    // Single-point lane after same-frame dedupe holds the surviving value from frame 0.
    RenderTrack singlePoint = makeTrack(1.0, 0.0, true, kDefaultPreset);
    singlePoint.automation = {makeLane("gain", {{0, 0.25}, {1, 0.75}})};
    const OfflineRenderResult held = renderOffline(
        singleNoteSnapshot(singlePoint, 69, 127, 0, 1920), {sampleRate, 64});
    for (std::size_t frame = 0; frame < held.frameCount; ++frame) {
        checkClose(leftAt(held, frame), leftAt(ref, frame) * 0.75, 1e-6);
    }

    // Two same-frame points keep the later tick whichever value is larger.
    RenderTrack descending = makeTrack(1.0, 0.0, true, kDefaultPreset);
    descending.automation = {makeLane("gain", {{0, 0.75}, {1, 0.25}})};
    const OfflineRenderResult desc = renderOffline(
        singleNoteSnapshot(descending, 69, 127, 0, 1920), {sampleRate, 64});
    for (std::size_t frame = 0; frame < desc.frameCount; ++frame) {
        checkClose(leftAt(desc, frame), leftAt(ref, frame) * 0.25, 1e-6);
    }

    // Same-frame dedupe also applies across a tempo change: with 240 BPM after tick 480,
    // ticks 480 and 481 both round to frame 120 (120 and 120.125). Tick 480 sets 0.75 and
    // the later tick 481 sets 0.25, so the surviving value is 0.25 (constant everywhere).
    // Keeping the earlier tick would instead ramp from 0.25 at frame 0 to 0.75 at 120.
    const std::vector<TempoEvent> fastMap{{0, 500000}, {480, 250000}};
    const std::vector<AutomationPoint> tempoPoints{{0, 0.25}, {480, 0.75}, {481, 0.25}};
    RenderTrack tempoTrack = makeTrack(1.0, 0.0, true, kDefaultPreset);
    tempoTrack.automation = {makeLane("gain", tempoPoints)};
    RenderSnapshot fastTempo = singleNoteSnapshot(tempoTrack, 69, 127, 0, 1920);
    fastTempo.tempoMap = fastMap;
    const TempoMap tempoMap(fastMap);
    CHECK(tempoMap.framesForTick(480, sampleRate) == 120);
    CHECK(tempoMap.framesForTick(481, sampleRate) == 120);
    const OfflineRenderResult tempoResult = renderOffline(fastTempo, {sampleRate, 64});
    RenderSnapshot fastRef = singleNoteSnapshot(makeTrack(1.0, 0.0, true, kDefaultPreset),
                                                69, 127, 0, 1920);
    fastRef.tempoMap = fastMap;
    const OfflineRenderResult tempoRef = renderOffline(fastRef, {sampleRate, 64});
    CHECK(tempoRef.frameCount > 120);
    for (std::size_t frame = 0; frame < tempoRef.frameCount; ++frame) {
        checkClose(leftAt(tempoResult, frame), leftAt(tempoRef, frame) * 0.25, 1e-6);
    }

    // Empty lane / no lane falls back to static gain and pan.
    RenderTrack emptyLane = makeTrack(0.5, -0.5);
    emptyLane.automation = {makeLane("gain", {}), makeLane("pan", {})};
    RenderTrack noLane = makeTrack(0.5, -0.5);
    const OfflineRenderResult staticRef =
        renderOffline(singleNoteSnapshot(noLane), {48000, 512});
    checkEquals(renderOffline(singleNoteSnapshot(emptyLane), {48000, 512}), staticRef);
}

TEST_CASE(mixAutomationOverridesStaticAndIgnoresUnknownParameter) {
    const OfflineRenderResult unity =
        renderOffline(singleNoteSnapshot(makeTrack(1.0, 0.0)), {48000, 512});

    // Static gain 0.5 + gain lane at 2.0: the lane wins.
    RenderTrack gainTrack = makeTrack(0.5, 0.0);
    gainTrack.automation = {makeLane("gain", {{0, 2.0}, {480, 2.0}})};
    const OfflineRenderResult gainResult = renderOffline(singleNoteSnapshot(gainTrack), {48000, 512});
    CHECK(gainResult.frameCount == unity.frameCount);
    for (std::size_t frame = 0; frame < gainResult.frameCount; ++frame) {
        checkClose(leftAt(gainResult, frame), leftAt(unity, frame) * 2.0, 1e-6);
        checkClose(rightAt(gainResult, frame), rightAt(unity, frame) * 2.0, 1e-6);
    }

    // Static pan -1 (full left) + pan lane at center: center wins.
    RenderTrack panTrack = makeTrack(1.0, -1.0);
    panTrack.automation = {makeLane("pan", {{0, 0.0}, {480, 0.0}})};
    checkEquals(renderOffline(singleNoteSnapshot(panTrack), {48000, 512}), unity);

    // A negative static gain is overridden by the lane instead of being clamped.
    RenderTrack negativeStatic = makeTrack(-3.0, 0.0);
    negativeStatic.automation = {makeLane("gain", {{0, 0.5}})};
    const OfflineRenderResult half = renderOffline(singleNoteSnapshot(negativeStatic), {48000, 512});
    for (std::size_t frame = 0; frame < half.frameCount; ++frame) {
        checkClose(leftAt(half, frame), leftAt(unity, frame) * 0.5, 1e-6);
    }

    // Unknown parameters are ignored defensively.
    RenderTrack unknown = makeTrack(0.5, -0.5);
    unknown.automation = {makeLane("vibrato", {{0, 4.5}}), makeLane("Gain", {{0, 0.1}})};
    RenderTrack staticOnly = makeTrack(0.5, -0.5);
    checkEquals(renderOffline(singleNoteSnapshot(unknown), {48000, 512}),
                renderOffline(singleNoteSnapshot(staticOnly), {48000, 512}));
}

TEST_CASE(mixAutomationClampsGainAndPan) {
    const OfflineRenderResult unity =
        renderOffline(singleNoteSnapshot(makeTrack(1.0, 0.0)), {48000, 512});

    // Gain interpolates from -1 to 1: negative values clamp to 0.
    RenderTrack gainTrack = makeTrack(1.0, 0.0);
    const std::vector<AutomationPoint> signedGain{{0, -1.0}, {480, 1.0}};
    gainTrack.automation = {makeLane("gain", signedGain)};
    const OfflineRenderResult gainResult = renderOffline(singleNoteSnapshot(gainTrack), {48000, 512});
    for (std::size_t frame = 0; frame < gainResult.frameCount; ++frame) {
        const double curve = std::max(0.0, curveValue(signedGain, 48000, frame));
        checkClose(leftAt(gainResult, frame), leftAt(unity, frame) * curve, 1e-6);
    }
    for (std::size_t frame = 0; frame < 6000; ++frame) {
        CHECK(leftAt(gainResult, frame) == 0.0);
        CHECK(rightAt(gainResult, frame) == 0.0);
    }
    // A negative point value clamps to 0 at every sample (not just the first).
    RenderTrack negative = makeTrack(1.0, 0.0);
    negative.automation = {makeLane("gain", {{0, -5.0}})};
    const OfflineRenderResult silent = renderOffline(singleNoteSnapshot(negative), {48000, 512});
    for (const float sample : silent.interleaved) {
        CHECK(sample == 0.0f);
    }

    // Pan interpolates from -3 to +3: clamp to [-1, 1].
    RenderTrack panTrack = makeTrack(1.0, 0.0);
    const std::vector<AutomationPoint> widePan{{0, -3.0}, {480, 3.0}};
    panTrack.automation = {makeLane("pan", widePan)};
    const OfflineRenderResult panResult = renderOffline(singleNoteSnapshot(panTrack), {48000, 512});
    for (std::size_t frame = 0; frame < panResult.frameCount; ++frame) {
        const double pan = std::clamp(curveValue(widePan, 48000, frame), -1.0, 1.0);
        checkClose(leftAt(panResult, frame), leftAt(unity, frame) * balanceLeft(pan), 1e-7);
        checkClose(rightAt(panResult, frame), rightAt(unity, frame) * balanceRight(pan), 1e-7);
    }
    for (std::size_t frame = 0; frame < 2000; ++frame) {
        CHECK(rightAt(panResult, frame) == 0.0);
    }
    for (std::size_t frame = 10000; frame < panResult.frameCount; ++frame) {
        CHECK(leftAt(panResult, frame) == 0.0);
    }
    // Out-of-range point values clamp as well.
    RenderTrack extremePan = makeTrack(1.0, 0.0);
    extremePan.automation = {makeLane("pan", {{0, -10.0}})};
    const OfflineRenderResult hardLeft = renderOffline(singleNoteSnapshot(extremePan), {48000, 512});
    for (std::size_t frame = 0; frame < hardLeft.frameCount; ++frame) {
        checkClose(leftAt(hardLeft, frame), leftAt(unity, frame), 1e-7);
        CHECK(rightAt(hardLeft, frame) == 0.0f);
    }

    // Gain has no upper clamp: a point value of 20 renders above unity.
    RenderTrack loud = makeTrack(1.0, 0.0);
    loud.automation = {makeLane("gain", {{0, 20.0}})};
    const OfflineRenderResult loudResult = renderOffline(singleNoteSnapshot(loud), {48000, 512});
    bool aboveUnity = false;
    for (std::size_t frame = 0; frame < loudResult.frameCount; ++frame) {
        checkClose(leftAt(loudResult, frame), leftAt(unity, frame) * 20.0, 1e-5);
        if (std::fabs(leftAt(loudResult, frame)) > 1.0) aboveUnity = true;
    }
    CHECK(aboveUnity);
}

TEST_CASE(mixAutomationPreservesTimingTotalFramesAndBlockSize) {
    const RenderTrack plainTrack = makeTrack(1.0, 0.0, true, kDefaultPreset);
    const RenderSnapshot plain = singleNoteSnapshot(plainTrack, 60, 100, 20, 480);

    RenderTrack automated = plainTrack;
    automated.automation = {
        makeLane("gain", {{0, 0.2}, {2000, 1.5}}),
        makeLane("pan", {{0, -0.7}, {500, 0.9}}),
    };
    const RenderSnapshot withAutomation = singleNoteSnapshot(automated, 60, 100, 20, 480);

    Renderer plainRenderer(plain);
    plainRenderer.prepare({48000, 512});
    Renderer automatedRenderer(withAutomation);
    automatedRenderer.prepare({48000, 512});
    CHECK(automatedRenderer.totalFrames() == plainRenderer.totalFrames());
    CHECK(automatedRenderer.totalFrames() == 14400);

    const OfflineRenderResult a32 = renderOffline(withAutomation, {48000, 32});
    const OfflineRenderResult a64 = renderOffline(withAutomation, {48000, 64});
    const OfflineRenderResult a512 = renderOffline(withAutomation, {48000, 512});
    CHECK(a32.frameCount == 14400);
    CHECK(a64.frameCount == 14400);
    CHECK(a512.frameCount == 14400);
    CHECK(a32.interleaved == a64.interleaved);
    CHECK(a32.interleaved == a512.interleaved);
    CHECK(a32.interleaved == renderOffline(withAutomation, {48000, 512}).interleaved);

    // Event timing is untouched: the NoteOn at tick 20 is sample 500.
    for (std::size_t frame = 0; frame <= 500; ++frame) {
        CHECK(leftAt(a512, frame) == 0.0);
        CHECK(rightAt(a512, frame) == 0.0);
    }
    CHECK(std::fabs(leftAt(a512, 501)) > 0.0);
    std::size_t firstAudible = 0;
    while (firstAudible < a512.frameCount && leftAt(a512, firstAudible) == 0.0 &&
           rightAt(a512, firstAudible) == 0.0) {
        ++firstAudible;
    }
    CHECK(firstAudible == 501);
}
