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
#include <chrono>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using namespace daw::core;
using namespace daw::engine;
using namespace daw::test;

namespace {

// Constant 1.0 envelope with no release tail; keeps expectations isolated from the
// envelope where it is not under test.
const SynthPreset kFlatPreset{Waveform::Sine, 0.0, 0.0, 1.0, 0.0, 0.0};
const SynthPreset kDefaultPreset{Waveform::Sine, 0.005, 0.080, 0.70, 0.050, 0.0};

template <typename Fn>
bool throwsInvalidArgument(Fn&& fn) {
    try {
        fn();
    } catch (const std::invalid_argument&) {
        return true;
    }
    return false;
}

// std::invalid_argument derives from std::logic_error, so catch it first: this helper only
// accepts the plain std::logic_error frameForTick throws before prepare().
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

void checkClose(double actual, double expected, double tolerance) {
    const double allowed = tolerance * (1.0 + std::fabs(expected));
    if (!(std::fabs(actual - expected) <= allowed)) {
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

// One note on track 0: NoteOn@noteOnTick / NoteOff@noteOffTick at 120 BPM, 48 kHz (25
// frames per tick).
RenderSnapshot singleNoteSnapshot(RenderTrack track, int pitch = 69, int velocity = 127,
                                  Tick noteOnTick = 0, Tick noteOffTick = 960) {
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

std::vector<float> sliceInterleaved(const OfflineRenderResult& result, std::size_t startFrame) {
    CHECK(startFrame <= result.frameCount);
    return std::vector<float>(result.interleaved.begin() +
                                  static_cast<std::ptrdiff_t>(startFrame * 2),
                              result.interleaved.end());
}

// Renders the renderer from its current position to totalFrames, one block at a time.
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

// Curve per docs/data-models.md 9.3 evaluated independently on the frame domain.
double curveAtFrames(const std::vector<std::pair<std::uint64_t, double>>& frames,
                     std::uint64_t s) {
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

// Renders exactly `frames` frames from the renderer's current position.
std::vector<float> renderFrames(Renderer& renderer, std::size_t frames) {
    std::vector<float> buffer(frames * 2, 0.0f);
    const std::size_t produced = renderer.renderBlock(std::span<float>(buffer), frames);
    CHECK(produced == frames);
    return buffer;
}

}  // namespace

TEST_CASE(locateZeroMatchesRenderingFromStart) {
    RenderTrack track = makeTrack(1.0, 0.25, true, kDefaultPreset);
    track.automation = {makeLane("gain", {{0, 0.8}, {480, 1.0}, {960, 0.6}})};
    const RenderSnapshot snapshot = singleNoteSnapshot(track);
    const RenderConfig config{48000, 512};
    const OfflineRenderResult expected = renderOffline(snapshot, config);
    CHECK(expected.frameCount == 26400);

    Renderer renderer(snapshot);
    renderer.prepare(config);
    // Play partway, then jump back to the start.
    (void)renderFrames(renderer, 128);
    renderer.locate(0);
    CHECK(renderer.positionFrames() == 0);
    checkVectorEquals(drainRenderer(renderer, 512), expected.interleaved);

    // locate(0) from the very end also restarts cleanly.
    renderer.locate(renderer.totalFrames());
    renderer.locate(0);
    CHECK(renderer.positionFrames() == 0);
    checkVectorEquals(drainRenderer(renderer, 256), expected.interleaved);
}

TEST_CASE(locateMatchesOfflineSliceWithoutPriorTail) {
    // Flat preset: the first note ends at frame 24000 with no release tail, so nothing
    // started before 24000 sounds at or after it. The slice from 24000 therefore only
    // contains the second note and must match an offline render from 0 sample for sample.
    RenderTrack track = makeTrack(1.0, 0.0, true, kFlatPreset);
    track.automation = {makeLane("gain", {{0, 0.5}, {960, 1.0}})};
    RenderSnapshot snapshot = singleNoteSnapshot(track);
    // A second note after 24000 keeps the slice non-silent.
    snapshot.events.push_back(noteEvent(1200, RenderEventKind::NoteOn, 0, 72, 100, 2));
    snapshot.events.push_back(noteEvent(1440, RenderEventKind::NoteOff, 0, 72, 100, 2));
    const RenderConfig config{48000, 512};
    const OfflineRenderResult offline = renderOffline(snapshot, config);
    CHECK(offline.frameCount > 24000);

    Renderer renderer(snapshot);
    renderer.prepare(config);
    renderer.locate(24000);
    CHECK(renderer.positionFrames() == 24000);
    const std::vector<float> actual = drainRenderer(renderer, 512);
    checkVectorEquals(actual, sliceInterleaved(offline, 24000));
    // The slice is non-trivial: the second note starts at tick 1200 (frame 30000).
    bool anyNonZero = false;
    for (const float sample : actual) {
        if (sample != 0.0f) anyNonZero = true;
    }
    CHECK(anyNonZero);
}

TEST_CASE(locateClearsPriorVoiceTail) {
    // The note that started at 0 is still in its release tail at frame 24000 (NoteOff at
    // frame 23000, 2400-frame release). locate(24000) must clear that voice, so after the
    // locate the output equals a snapshot that never had the first note (no chase, no old
    // tail). Both snapshots share last NoteOff@1920, so their totalFrames match.
    const RenderSnapshot fromScratch = makeSnapshot(
        {makeTrack(1.0, 0.0, true, kDefaultPreset)},
        {noteEvent(1200, RenderEventKind::NoteOn, 0, 72, 100, 2),
         noteEvent(1920, RenderEventKind::NoteOff, 0, 72, 100, 2)});
    RenderSnapshot withPrior = fromScratch;
    withPrior.events.insert(withPrior.events.begin(),
                            {noteEvent(0, RenderEventKind::NoteOn, 0, 60, 127, 1),
                             noteEvent(920, RenderEventKind::NoteOff, 0, 60, 127, 1)});
    const RenderConfig config{48000, 256};
    const OfflineRenderResult expected = renderOffline(fromScratch, config);
    CHECK(expected.frameCount > 24000);
    // The first note alone would still be sounding at frame 24000 without the clear.
    CHECK(leftAt(renderOffline(withPrior, config), 24000) != 0.0);

    Renderer renderer(withPrior);
    renderer.prepare(config);
    CHECK(renderer.totalFrames() == expected.frameCount);
    renderer.locate(24000);
    CHECK(renderer.positionFrames() == 24000);
    checkVectorEquals(drainRenderer(renderer, 256), sliceInterleaved(expected, 24000));

    // Direct play-then-locate path: render up to 24000 while the tail is sounding, locate
    // back to 24000, and confirm the old voice is gone.
    Renderer second(withPrior);
    second.prepare(config);
    std::vector<float> scratch(256 * 2);
    while (second.positionFrames() < 24000) {
        second.renderBlock(std::span<float>(scratch), 256);
    }
    second.locate(24000);
    checkVectorEquals(drainRenderer(second, 256), sliceInterleaved(expected, 24000));
}

TEST_CASE(locateAtOrPastTotalFramesClampsAndReturnsZero) {
    const RenderSnapshot snapshot = singleNoteSnapshot(makeTrack(1.0), 69, 127, 0, 960);
    const RenderConfig config{48000, 512};
    Renderer renderer(snapshot);
    renderer.prepare(config);
    const std::size_t total = renderer.totalFrames();
    CHECK(total == 24000);

    renderer.locate(total);
    CHECK(renderer.positionFrames() == total);
    std::vector<float> buffer(1024, 9.0f);
    CHECK(renderer.renderBlock(std::span<float>(buffer), 512) == 0);
    CHECK(renderer.positionFrames() == total);

    renderer.locate(total + 5000);
    CHECK(renderer.positionFrames() == total);
    CHECK(renderer.renderBlock(std::span<float>(buffer), 512) == 0);
    CHECK(renderer.positionFrames() == total);

    // Near the end: only the remaining frames are produced, then 0.
    renderer.locate(total - 100);
    CHECK(renderer.positionFrames() == total - 100);
    CHECK(renderer.renderBlock(std::span<float>(buffer), 512) == 100);
    CHECK(renderer.positionFrames() == total);
    CHECK(renderer.renderBlock(std::span<float>(buffer), 512) == 0);

    // A mid-track locate continues to be capped by blockSize and remaining frames.
    renderer.locate(20000);
    CHECK(renderer.positionFrames() == 20000);
    CHECK(renderer.renderBlock(std::span<float>(buffer), 512) == 512);
    CHECK(renderer.positionFrames() == 20512);
}

TEST_CASE(locateAtEventSamplesProcessesEventsDirectly) {
    // NoteOn@480 -> frame 12000, NoteOff@960 -> frame 24000 at 48 kHz / 120 BPM.
    const RenderSnapshot snapshot = singleNoteSnapshot(makeTrack(1.0), 69, 127, 480, 960);
    const RenderConfig config{48000, 512};
    const OfflineRenderResult offline = renderOffline(snapshot, config);

    Renderer renderer(snapshot);
    renderer.prepare(config);
    const std::uint64_t noteOnFrame = renderer.frameForTick(480);
    const std::uint64_t noteOffFrame = renderer.frameForTick(960);
    CHECK(noteOnFrame == 12000);
    CHECK(noteOffFrame == 24000);

    // Locating exactly at the NoteOn sample triggers it on that same output frame: the
    // first frame is the phase-0 sine (zero) and the second frame is already the note.
    renderer.locate(noteOnFrame);
    std::vector<float> firstBlock(512 * 2, 0.0f);
    CHECK(renderer.renderBlock(std::span<float>(firstBlock), 512) == 512);
    checkClose(firstBlock[0], 0.0, 1e-9);
    checkClose(firstBlock[2], offline.interleaved[noteOnFrame * 2 + 2], 1e-6);
    CHECK(std::fabs(firstBlock[2]) > 0.0f);
    CHECK(renderer.positionFrames() == noteOnFrame + 512);
    const std::vector<float> fromNoteOn = drainRenderer(renderer, 512);
    for (std::size_t i = 0; i < fromNoteOn.size(); ++i) {
        checkClose(fromNoteOn[i], offline.interleaved[(noteOnFrame + 512) * 2 + i], 1e-6);
    }
    CHECK(renderer.positionFrames() == 24000);

    // Locating exactly at the NoteOff sample has no sounding voice to release; it must
    // not throw, must not chase the note, and the render stops at totalFrames.
    renderer.locate(noteOffFrame);
    std::vector<float> quiet(64 * 2, 7.0f);
    CHECK(renderer.renderBlock(std::span<float>(quiet), 64) == 0);
    CHECK(renderer.positionFrames() == 24000);

    // Locating one frame before the NoteOff sample has no active voice yet (no note
    // chase), so the NoteOff finds nothing to release and is consumed harmlessly; only that
    // single remaining frame is rendered before totalFrames.
    renderer.locate(noteOffFrame - 1);
    std::vector<float> tail(16 * 2, 7.0f);
    CHECK(renderer.renderBlock(std::span<float>(tail), 16) == 1);
    CHECK(tail[0] == 0.0f);
    CHECK(tail[1] == 0.0f);
    CHECK(renderer.positionFrames() == noteOffFrame);
}

TEST_CASE(frameForTickMatchesTempoMapAndPositionBeforePrepare) {
    RenderSnapshot snapshot = singleNoteSnapshot(makeTrack(1.0), 69, 127, 0, 960);
    const std::vector<TempoEvent> multiTempo{{0, 500000}, {960, 250000}, {1920, 400000}};
    snapshot.tempoMap = multiTempo;
    snapshot.events = {noteEvent(0, RenderEventKind::NoteOn, 0, 60, 100, 1),
                       noteEvent(2400, RenderEventKind::NoteOff, 0, 60, 100, 1)};

    Renderer renderer(snapshot);
    CHECK(renderer.positionFrames() == 0);
    CHECK(throwsPureLogicError([&] { (void)renderer.frameForTick(0); }));
    CHECK(throwsPureLogicError([&] { (void)renderer.frameForTick(960); }));

    // locate() before prepare() is a defensive no-op that touches no state.
    renderer.locate(5000);
    CHECK(renderer.positionFrames() == 0);
    CHECK(renderer.totalFrames() == 0);

    const int sampleRate = 48000;
    renderer.prepare({sampleRate, 512});
    const TempoMap tempoMap(multiTempo);
    for (const Tick tick : {Tick{0}, Tick{240}, Tick{960}, Tick{961}, Tick{1200}, Tick{1920},
                            Tick{2500}, Tick{-10}}) {
        CHECK(renderer.frameForTick(tick) == tempoMap.framesForTick(tick, sampleRate));
    }
    // The segments really differ: ticks 0..960 take 25000 frames per 960 ticks, the next
    // segment takes 12000 frames per 960 ticks.
    CHECK(renderer.frameForTick(960) == 24000);
    CHECK(renderer.frameForTick(1920) == 36000);

    // A different sample rate re-derives the map on the next prepare().
    renderer.prepare({24000, 256});
    for (const Tick tick : {Tick{0}, Tick{960}, Tick{1920}, Tick{2400}}) {
        CHECK(renderer.frameForTick(tick) == tempoMap.framesForTick(tick, 24000));
    }
}

// Each automation test places its note so that the NoteOn tick lands at the locate frame:
// locate() does not chase notes, so a note that started before f stays silent after
// locating. NoteOn@tick -> frame = tick * 25 at 48 kHz / 120 BPM.
TEST_CASE(locateResetsAutomationToClosedFormBeforeFirstPoint) {
    // points[0].frame = 12000 > 0; f = 9600 sits before it, exercising the
    // previousFrame = 0 / previousValue = points.front().value branch. The note starts at
    // tick 384 (frame 9600) so it sounds from f onward; the curves still begin at tick 480.
    RenderTrack track = makeTrack(1.0, 0.0, true, kDefaultPreset);
    const std::vector<AutomationPoint> gainPoints{{480, 0.25}, {960, 0.75}};
    const std::vector<AutomationPoint> panPoints{{480, -1.0}, {960, 1.0}};
    track.automation = {makeLane("gain", gainPoints), makeLane("pan", panPoints)};

    const RenderSnapshot snapshot =
        singleNoteSnapshot(track, 69, 127, 384, 1920);
    const RenderConfig config{48000, 512};

    const OfflineRenderResult full = renderOffline(snapshot, config);
    const OfflineRenderResult reference =
        renderOffline(singleNoteSnapshot(makeTrack(1.0, 0.0, true, kDefaultPreset), 69, 127,
                                         384, 1920),
                      config);
    CHECK(full.frameCount == reference.frameCount);
    const std::vector<std::pair<std::uint64_t, double>> gainFrames{{12000, 0.25}, {24000, 0.75}};
    const std::vector<std::pair<std::uint64_t, double>> panFrames{{12000, -1.0}, {24000, 1.0}};
    const std::uint64_t f = 9600;
    CHECK(f < 12000);

    Renderer renderer(snapshot);
    renderer.prepare(config);
    renderer.locate(f);
    const std::vector<float> actual = drainRenderer(renderer, 512);
    checkVectorEquals(actual, sliceInterleaved(full, f));
    for (std::size_t frame = f; frame < f + 128; ++frame) {
        const double gain = curveAtFrames(gainFrames, frame);
        const double pan = curveAtFrames(panFrames, frame);
        checkClose(actual[(frame - f) * 2], leftAt(reference, frame) * gain * balanceLeft(pan),
                   1e-6);
        checkClose(actual[(frame - f) * 2 + 1],
                   rightAt(reference, frame) * gain * balanceRight(pan), 1e-6);
    }

    // Located one frame early then consuming that frame: at f the curve must still hold
    // points[0].value (the previousFrame = 0 branch), not interpolate from it.
    renderer.locate(f - 1);
    const std::vector<float> early = renderFrames(renderer, 64);
    for (std::size_t frame = f; frame < f + 63; ++frame) {
        const double gain = curveAtFrames(gainFrames, frame);
        const double pan = curveAtFrames(panFrames, frame);
        checkClose(early[(frame - (f - 1)) * 2],
                   leftAt(reference, frame) * gain * balanceLeft(pan), 1e-6);
        checkClose(early[(frame - (f - 1)) * 2 + 1],
                   rightAt(reference, frame) * gain * balanceRight(pan), 1e-6);
    }
    // The pan control value at f is -1 (full left): right stays silent while the left
    // channel becomes non-zero once the envelope attack has advanced a few frames.
    CHECK(early[3] == 0.0f);
    bool leftNonZero = false;
    for (std::size_t frame = f + 4; frame < f + 32; ++frame) {
        if (std::fabs(early[(frame - (f - 1)) * 2]) > 0.0f) leftNonZero = true;
    }
    CHECK(leftNonZero);
}

TEST_CASE(locateResetsAutomationToClosedFormBetweenPoints) {
    // Curve points at frames 0 and 48000 (tick 1920), so f in 12000..15000 sits strictly
    // between them. Each f gets a snapshot whose NoteOn is at exactly that frame (tick
    // f/25), since locate() does not chase notes that started earlier.
    const std::vector<AutomationPoint> gainBetween{{0, 0.25}, {1920, 1.25}};
    const std::vector<AutomationPoint> panBetween{{0, -1.0}, {1920, 1.0}};
    const std::vector<std::pair<std::uint64_t, double>> gainFrames{{0, 0.25}, {48000, 1.25}};
    const std::vector<std::pair<std::uint64_t, double>> panFrames{{0, -1.0}, {48000, 1.0}};
    const RenderConfig config{48000, 512};

    for (const std::uint64_t f : {std::uint64_t{12000}, std::uint64_t{14000},
                                  std::uint64_t{15000}}) {
        RenderTrack track = makeTrack(1.0, 0.0, true, kDefaultPreset);
        track.automation = {makeLane("gain", gainBetween), makeLane("pan", panBetween)};
        const Tick noteOnTick = static_cast<Tick>(f / 25);
        CHECK(static_cast<std::uint64_t>(noteOnTick) * 25 == f);
        const RenderSnapshot snapshot = singleNoteSnapshot(track, 69, 127, noteOnTick, 1920);
        const OfflineRenderResult full = renderOffline(snapshot, config);
        const OfflineRenderResult reference =
            renderOffline(singleNoteSnapshot(makeTrack(1.0, 0.0, true, kDefaultPreset), 69, 127,
                                             noteOnTick, 1920),
                          config);

        Renderer renderer(snapshot);
        renderer.prepare(config);
        renderer.locate(f);
        const std::vector<float> actual = drainRenderer(renderer, 512);
        checkVectorEquals(actual, sliceInterleaved(full, f));
        for (std::size_t frame = f; frame < f + 64 && frame < reference.frameCount; ++frame) {
            const double gain = curveAtFrames(gainFrames, frame);
            const double pan = curveAtFrames(panFrames, frame);
            checkClose(actual[(frame - f) * 2],
                       leftAt(reference, frame) * gain * balanceLeft(pan), 1e-6);
            checkClose(actual[(frame - f) * 2 + 1],
                       rightAt(reference, frame) * gain * balanceRight(pan), 1e-6);
        }

        // Located one frame early then consuming that frame: the first interpolated sample
        // at f must match the closed form too. Frame f is the note's first sample (phase 0,
        // so it is silent); the next frames are non-zero and must match.
        renderer.locate(f - 1);
        const std::vector<float> early = renderFrames(renderer, 64);
        for (std::size_t frame = f; frame < f + 63 && frame < reference.frameCount; ++frame) {
            const double gain = curveAtFrames(gainFrames, frame);
            const double pan = curveAtFrames(panFrames, frame);
            checkClose(early[(frame - (f - 1)) * 2],
                       leftAt(reference, frame) * gain * balanceLeft(pan), 1e-6);
            checkClose(early[(frame - (f - 1)) * 2 + 1],
                       rightAt(reference, frame) * gain * balanceRight(pan), 1e-6);
        }
        CHECK(std::fabs(early[4]) > 0.0f || std::fabs(early[5]) > 0.0f);
    }
}

TEST_CASE(locateResetsAutomationToClosedFormAtControlPoint) {
    // Middle point at tick 400 -> frame 10000; the note starts at exactly that frame so
    // it sounds after locate(10000). Locating on the control point must take 0.9, not
    // interpolate from the previous point.
    RenderTrack track = makeTrack(1.0, 0.0, true, kDefaultPreset);
    const std::vector<AutomationPoint> gainPoints{{0, 0.25}, {400, 0.9}, {960, 0.5}};
    track.automation = {makeLane("gain", gainPoints)};
    RenderSnapshot snapshot = singleNoteSnapshot(track, 69, 127, 400, 1920);
    const RenderConfig config{48000, 512};

    const OfflineRenderResult full = renderOffline(snapshot, config);
    const OfflineRenderResult reference =
        renderOffline(singleNoteSnapshot(makeTrack(1.0, 0.0, true, kDefaultPreset), 69, 127,
                                         400, 1920),
                      config);
    const std::vector<std::pair<std::uint64_t, double>> frames{{0, 0.25}, {10000, 0.9},
                                                               {24000, 0.5}};
    const std::uint64_t f = 10000;
    Renderer renderer(snapshot);
    renderer.prepare(config);
    renderer.locate(f);
    const std::vector<float> actual = drainRenderer(renderer, 512);
    checkVectorEquals(actual, sliceInterleaved(full, f));

    for (std::size_t frame = f; frame < f + 64; ++frame) {
        checkClose(actual[(frame - f) * 2],
                   leftAt(reference, frame) * curveAtFrames(frames, frame), 1e-6);
    }
    // Right after the control point the curve descends towards 0.5. The first sample at
    // f is the note's phase-0 sine (still silent), so check f + 1 onwards.
    checkClose(actual[2], leftAt(reference, f + 1) * curveAtFrames(frames, f + 1), 1e-6);
    CHECK(leftAt(reference, f + 1) != 0.0);

    // Located one frame early then consuming that frame: the NoteOn at f still triggers,
    // and at the control point sample the curve is exactly 0.9, not a blend towards it.
    renderer.locate(f - 1);
    const std::vector<float> early = renderFrames(renderer, 64);
    checkClose(early[2], leftAt(reference, f) * 0.9, 1e-6);
    checkClose(early[4], leftAt(reference, f + 1) * curveAtFrames(frames, f + 1), 1e-6);
    // The point is a peak: the closed form just before it is strictly below 0.9, so the
    // check above distinguishes the exact control-point value from interpolation.
    CHECK(curveAtFrames(frames, f - 1) < 0.9);
    CHECK(std::fabs(early[4]) > 0.0f);
}

TEST_CASE(locateResetsAutomationToClosedFormAfterLastPoint) {
    // Points at frames 0 and 12000 (tick 480); f = 18000 is past the last point. The note
    // starts at tick 720 (frame 18000), so it sounds after locate(18000). The last value
    // (gain 0.75, pan +1) must hold across every block and through the tail.
    RenderTrack track = makeTrack(1.0, 0.0, true, kDefaultPreset);
    const std::vector<AutomationPoint> gainPoints{{0, 0.25}, {480, 0.75}};
    const std::vector<AutomationPoint> panPoints{{0, 0.0}, {480, 1.0}};
    track.automation = {makeLane("gain", gainPoints), makeLane("pan", panPoints)};
    RenderSnapshot snapshot = singleNoteSnapshot(track, 69, 127, 720, 1920);
    const RenderConfig config{48000, 512};

    const OfflineRenderResult full = renderOffline(snapshot, config);
    const OfflineRenderResult reference =
        renderOffline(singleNoteSnapshot(makeTrack(1.0, 0.0, true, kDefaultPreset), 69, 127,
                                         720, 1920),
                      config);
    const std::uint64_t f = 18000;
    CHECK(f > 12000);
    Renderer renderer(snapshot);
    renderer.prepare(config);
    renderer.locate(f);

    // Render several separate blocks and confirm the last value holds across all of them.
    std::vector<float> joined;
    for (int block = 0; block < 4; ++block) {
        const std::vector<float> part = renderFrames(renderer, 128);
        joined.insert(joined.end(), part.begin(), part.end());
    }
    const std::vector<float> rest = drainRenderer(renderer, 512);
    joined.insert(joined.end(), rest.begin(), rest.end());
    checkVectorEquals(joined, sliceInterleaved(full, f));

    // After the last point, pan is clamped to +1 (full right) so left is silent and the
    // held gain 0.75 applies to the right channel across every block and at the tail.
    for (std::size_t frame = f; frame < f + 128 && frame < reference.frameCount; ++frame) {
        const std::size_t index = (frame - f) * 2;
        checkClose(joined[index], 0.0, 1e-9);
        checkClose(joined[index + 1],
                   rightAt(reference, frame) * 0.75 * balanceRight(1.0), 1e-6);
    }
    CHECK(std::fabs(joined[3]) > 0.0f);
    for (std::size_t frame = reference.frameCount - 64; frame < reference.frameCount; ++frame) {
        const std::size_t index = (frame - f) * 2;
        checkClose(joined[index], 0.0, 1e-9);
        checkClose(joined[index + 1],
                   rightAt(reference, frame) * 0.75 * balanceRight(1.0), 1e-6);
    }

    // Locate exactly at the last point frame (tick 480 -> frame 12000) on a snapshot whose
    // NoteOn is also there: the last value applies immediately and stays held.
    RenderTrack atLastTrack = makeTrack(1.0, 0.0, true, kDefaultPreset);
    atLastTrack.automation = {makeLane("gain", gainPoints), makeLane("pan", panPoints)};
    const RenderSnapshot atLastSnapshot =
        singleNoteSnapshot(atLastTrack, 69, 127, 480, 1920);
    Renderer atLastRenderer(atLastSnapshot);
    atLastRenderer.prepare(config);
    atLastRenderer.locate(12000);
    const std::vector<float> atLast = renderFrames(atLastRenderer, 64);
    const OfflineRenderResult atLastFull = renderOffline(atLastSnapshot, config);
    for (std::size_t i = 0; i < atLast.size(); ++i) {
        checkClose(atLast[i], atLastFull.interleaved[12000 * 2 + i], 1e-6);
    }
    const OfflineRenderResult atLastReference =
        renderOffline(singleNoteSnapshot(makeTrack(1.0, 0.0, true, kDefaultPreset), 69, 127,
                                         480, 1920),
                      config);
    for (std::size_t frame = 12000; frame < 12000 + 64; ++frame) {
        const std::size_t index = (frame - 12000) * 2;
        checkClose(atLast[index], 0.0, 1e-9);
        checkClose(atLast[index + 1],
                   rightAt(atLastReference, frame) * 0.75 * balanceRight(1.0), 1e-6);
    }
}

TEST_CASE(locateKeepsIgnoredNoteOnsAndPrepareResetsState) {
    // 70 NoteOns at tick 0 fill all 64 voices; the remaining 6 are ignored and counted.
    // locate() must not clear that counter, while prepare() resets it and the position.
    const std::uint32_t count = 70;
    std::vector<RenderEvent> events;
    for (std::uint32_t i = 1; i <= count; ++i) {
        events.push_back(noteEvent(0, RenderEventKind::NoteOn, 0, 60, 100, i));
    }
    for (std::uint32_t i = 1; i <= count; ++i) {
        events.push_back(noteEvent(960, RenderEventKind::NoteOff, 0, 60, 100, i));
    }
    const RenderSnapshot snapshot =
        makeSnapshot({makeTrack(1.0, 0.0, true, kFlatPreset)}, std::move(events));
    const RenderConfig config{48000, 512};
    Renderer renderer(snapshot);
    renderer.prepare(config);
    std::vector<float> buffer(512 * 2);
    CHECK(renderer.renderBlock(std::span<float>(buffer), 512) == 512);
    CHECK(renderer.ignoredNoteOns() == 6);
    CHECK(renderer.positionFrames() == 512);

    renderer.locate(240);
    CHECK(renderer.ignoredNoteOns() == 6);
    CHECK(renderer.positionFrames() == 240);

    renderer.prepare(config);
    CHECK(renderer.positionFrames() == 0);
    CHECK(renderer.ignoredNoteOns() == 0);
    CHECK(renderer.renderBlock(std::span<float>(buffer), 512) == 512);
    CHECK(renderer.ignoredNoteOns() == 6);
}

TEST_CASE(prepareInvalidTempoMapKeepsPriorState) {
    // The renderer keeps a reference to the snapshot, so mutating the snapshot's tempoMap
    // between prepares exercises a failing prepare() on an already-prepared renderer.
    RenderSnapshot snapshot = singleNoteSnapshot(makeTrack(1.0), 69, 127, 0, 960);
    snapshot.tempoMap = {{0, 500000}};
    Renderer renderer(snapshot);
    renderer.prepare({48000, 512});
    renderer.locate(20000);
    const std::size_t totalBefore = renderer.totalFrames();
    const std::uint64_t tickFrameBefore = renderer.frameForTick(960);
    CHECK(renderer.positionFrames() == 20000);
    CHECK(totalBefore == 24000);
    CHECK(tickFrameBefore == 24000);

    // Invalid config and invalid tempoMap both throw std::invalid_argument without
    // touching position, totalFrames, frameForTick or ignoredNoteOns.
    CHECK(throwsInvalidArgument([&] { renderer.prepare({0, 512}); }));
    CHECK(throwsInvalidArgument([&] { renderer.prepare({48000, 0}); }));
    snapshot.tempoMap = {{480, 500000}};
    CHECK(throwsInvalidArgument([&] { renderer.prepare({48000, 512}); }));
    CHECK(renderer.positionFrames() == 20000);
    CHECK(renderer.totalFrames() == totalBefore);
    CHECK(renderer.frameForTick(960) == tickFrameBefore);

    // Rendering still continues from the preserved position with the preserved schedule.
    std::vector<float> buffer(512 * 2);
    CHECK(renderer.renderBlock(std::span<float>(buffer), 512) == 512);
    CHECK(renderer.positionFrames() == 20512);

    // Once the tempoMap is valid again, prepare() succeeds and resets the position.
    snapshot.tempoMap = {{0, 500000}};
    renderer.prepare({48000, 512});
    CHECK(renderer.positionFrames() == 0);
    CHECK(renderer.totalFrames() == totalBefore);
    CHECK(renderer.frameForTick(960) == tickFrameBefore);

    // A renderer constructed with an invalid tempoMap never prepares and reports 0.
    RenderSnapshot invalid = singleNoteSnapshot(makeTrack(1.0), 69, 127, 0, 960);
    invalid.tempoMap = {{480, 500000}};
    Renderer invalidRenderer(invalid);
    CHECK(throwsInvalidArgument([&] { invalidRenderer.prepare({48000, 512}); }));
    CHECK(invalidRenderer.positionFrames() == 0);
    CHECK(invalidRenderer.totalFrames() == 0);
    CHECK(throwsPureLogicError([&] { (void)invalidRenderer.frameForTick(0); }));
}

TEST_CASE(rendererRealtimeExtensionsKeepCoreBehavior) {
    const RenderSnapshot snapshot = singleNoteSnapshot(makeTrack(1.0), 69, 127, 0, 960);
    Renderer renderer(snapshot);
    CHECK(renderer.totalFrames() == 0);
    CHECK(renderer.ignoredNoteOns() == 0);
    renderer.prepare({48000, 512});
    CHECK(renderer.totalFrames() == 24000);
    CHECK(renderer.positionFrames() == 0);
    renderer.locate(23800);
    CHECK(renderer.positionFrames() == 23800);
    std::vector<float> tail(512 * 2);
    CHECK(renderer.renderBlock(std::span<float>(tail), 512) == 200);
    CHECK(renderer.positionFrames() == 24000);
    CHECK(renderer.renderBlock(std::span<float>(tail), 512) == 0);
    CHECK(renderer.totalFrames() == 24000);
    CHECK(renderer.ignoredNoteOns() == 0);
}

// ---------------------------------------------------------------------------
// v0.9.2 FR-11: bypassed effects skip reset() on locate

namespace {

Effect makeLocateEffect(std::string id, EffectKind kind, bool enabled,
                        std::initializer_list<std::pair<const char*, double>> overrides = {}) {
    Effect effect;
    effect.id = std::move(id);
    effect.kind = kind;
    effect.enabled = enabled;
    for (const EffectParameterSpec& spec : effectParameterSpecs(kind)) {
        effect.parameters.push_back(EffectParameter{std::string(spec.name), spec.defaultValue});
    }
    for (const auto& overrideValue : overrides) {
        for (EffectParameter& parameter : effect.parameters) {
            if (parameter.name == overrideValue.first) {
                parameter.value = overrideValue.second;
                break;
            }
        }
    }
    return effect;
}

}  // namespace

TEST_CASE(locateBypassedEffectsMatchEmptyChain) {
    // A flat note on track 0 (frames 0..24000) plus a gain automation lane so locate()
    // also exercises the non-effect resets alongside the bypassed chain.
    RenderTrack baseTrack = makeTrack(1.0, 0.0, true, kFlatPreset);
    baseTrack.automation = {makeLane("gain", {{0, 0.8}, {480, 1.0}})};
    const std::vector<RenderEvent> events = {
        noteEvent(0, RenderEventKind::NoteOn, 0, 69, 127, 1),
        noteEvent(960, RenderEventKind::NoteOff, 0, 69, 127, 1)};
    const RenderSnapshot emptySnapshot = makeSnapshot({baseTrack}, events);

    RenderSnapshot delaySnapshot = emptySnapshot;
    delaySnapshot.tracks[0].effects = {
        makeLocateEffect("f1", EffectKind::Delay, false, {{"delayMs", 2000.0}, {"mix", 1.0}})};
    RenderSnapshot reverbSnapshot = emptySnapshot;
    reverbSnapshot.tracks[0].effects = {makeLocateEffect("f2", EffectKind::Reverb, false)};
    RenderSnapshot comboSnapshot = emptySnapshot;
    comboSnapshot.tracks[0].effects = {
        makeLocateEffect("f1", EffectKind::Delay, false, {{"delayMs", 2000.0}}),
        makeLocateEffect("f2", EffectKind::Reverb, false)};

    const RenderConfig config{48000, 512};
    Renderer empty(emptySnapshot);
    empty.prepare(config);
    Renderer delay(delaySnapshot);
    delay.prepare(config);
    Renderer reverb(reverbSnapshot);
    reverb.prepare(config);
    Renderer combo(comboSnapshot);
    combo.prepare(config);

    for (Renderer* candidate : {&delay, &reverb, &combo}) {
        candidate->locate(0);
        empty.locate(0);
        (void)renderFrames(*candidate, 512);
        (void)renderFrames(empty, 512);
        checkVectorEquals(drainRenderer(*candidate, 512), drainRenderer(empty, 512));

        for (const std::uint64_t frame : {std::uint64_t{0}, std::uint64_t{10000},
                                          std::uint64_t{24000}, std::uint64_t{0}}) {
            candidate->locate(frame);
            empty.locate(frame);
            checkVectorEquals(drainRenderer(*candidate, 512), drainRenderer(empty, 512));
        }
    }

    // locate(f) matches a freshly prepared renderer located at the same frame.
    delay.locate(10000);
    Renderer fresh(delaySnapshot);
    fresh.prepare(config);
    fresh.locate(10000);
    checkVectorEquals(drainRenderer(delay, 512), drainRenderer(fresh, 512));
}

TEST_CASE(locateBypassedDelayChainWithinBudget) {
    // The docs example regression: 8 bypassed delays at 48 kHz (each with 2 * 48000
    // frames per channel). Without the bypass skip each locate zeroes ~12 MB.
    RenderSnapshot snapshot = makeSnapshot(
        {makeTrack(1.0, 0.0, true, kFlatPreset)},
        {noteEvent(0, RenderEventKind::NoteOn, 0, 69, 127, 1),
         noteEvent(960, RenderEventKind::NoteOff, 0, 69, 127, 1)});
    for (int i = 0; i < 8; ++i) {
        snapshot.tracks[0].effects.push_back(makeLocateEffect(
            "f" + std::to_string(i + 1), EffectKind::Delay, false, {{"delayMs", 2000.0}}));
    }
    const RenderConfig config{48000, 512};
    Renderer renderer(snapshot);
    renderer.prepare(config);

    const auto started = std::chrono::steady_clock::now();
    for (int i = 0; i < 1000; ++i) {
        renderer.locate(static_cast<std::uint64_t>((i * 17) % 24001));
    }
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now() - started)
                             .count();
    CHECK(elapsed < 200);

    // Repeated locate(0) is deterministic and equals a fresh render.
    renderer.locate(0);
    const std::vector<float> first = drainRenderer(renderer, 512);
    renderer.locate(0);
    const std::vector<float> second = drainRenderer(renderer, 512);
    checkVectorEquals(first, second);
    Renderer fresh(snapshot);
    fresh.prepare(config);
    checkVectorEquals(first, drainRenderer(fresh, 512));
}

TEST_CASE(locateEnabledDelayStillResetsState) {
    // The bypass skip must not affect enabled effects: locate(0) after a full pass replays
    // the enabled delay chain exactly like a fresh render.
    RenderTrack track = makeTrack(1.0, 0.0, true, kFlatPreset);
    track.effects = {
        makeLocateEffect("f1", EffectKind::Delay, true, {{"delayMs", 200.0}, {"mix", 0.5}}),
        makeLocateEffect("f2", EffectKind::Reverb, true)};
    const RenderSnapshot snapshot =
        makeSnapshot({track},
                     {noteEvent(0, RenderEventKind::NoteOn, 0, 69, 127, 1),
                      noteEvent(960, RenderEventKind::NoteOff, 0, 69, 127, 1)});
    const RenderConfig config{48000, 512};
    const OfflineRenderResult expected = renderOffline(snapshot, config);

    Renderer renderer(snapshot);
    renderer.prepare(config);
    (void)drainRenderer(renderer, 512);
    renderer.locate(0);
    checkVectorEquals(drainRenderer(renderer, 512), expected.interleaved);

    // locate(f) with enabled effects clears their state: output from f equals a fresh
    // renderer located at f and differs from the offline continuation at f.
    renderer.locate(10000);
    Renderer fresh(snapshot);
    fresh.prepare(config);
    fresh.locate(10000);
    const std::vector<float> located = drainRenderer(renderer, 512);
    checkVectorEquals(located, drainRenderer(fresh, 512));
    const std::vector<float> continuation(expected.interleaved.begin() + 10000 * 2,
                                          expected.interleaved.end());
    CHECK(located.size() == continuation.size());
    bool differs = false;
    for (std::size_t i = 0; i < located.size(); ++i) {
        if (located[i] != continuation[i]) differs = true;
    }
    CHECK(differs);
}
