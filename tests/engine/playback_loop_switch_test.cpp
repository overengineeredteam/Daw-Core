#include "test_framework.hpp"

#include "daw/core/document.hpp"
#include "daw/engine/click_track.hpp"
#include "daw/engine/playback.hpp"
#include "daw/engine/render_snapshot.hpp"
#include "daw/engine/renderer.hpp"
#include "daw/engine/synth_preset.hpp"

#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using namespace daw::core;
using namespace daw::engine;
using namespace daw::test;

namespace {

constexpr int kSampleRate = 48000;
constexpr int kBlockSize = 512;
constexpr std::uint64_t kTotalFrames = 50400;  // docs/data-models.md 10.7 example.

// Poison value written before every render so a partial fill cannot sneak through.
constexpr float kPoison = 12345.0f;

const SynthPreset kFlatPreset{Waveform::Sine, 0.0, 0.0, 1.0, 0.0, 0.0};
const SynthPreset kDefaultPreset{Waveform::Sine, 0.005, 0.080, 0.70, 0.050, 0.0};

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

bool allZero(const std::vector<float>& interleaved) {
    for (const float sample : interleaved) {
        if (sample != 0.0f) return false;
    }
    return true;
}

bool hasNonZero(const std::vector<float>& interleaved) {
    for (const float sample : interleaved) {
        if (sample != 0.0f) return true;
    }
    return false;
}

std::vector<float> sliceOf(const std::vector<float>& interleaved, std::size_t startFrame,
                           std::size_t frames) {
    return std::vector<float>(
        interleaved.begin() + static_cast<std::ptrdiff_t>(startFrame * 2),
        interleaved.begin() + static_cast<std::ptrdiff_t>((startFrame + frames) * 2));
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

void checkClose(double actual, double expected, double tolerance, const std::string& what) {
    if (!(std::fabs(actual - expected) <= tolerance)) {
        throw Failure(what + ": expected " + std::to_string(expected) + ", got " +
                      std::to_string(actual));
    }
}

// Compares frames [actualOffset, actualOffset + frames) of actual against frames
// [expectedOffset, expectedOffset + frames) of expected.
void checkFrameMatches(const std::vector<float>& actual, std::size_t actualOffset,
                       const std::vector<float>& expected, std::size_t expectedOffset,
                       std::size_t frames, const std::string& what) {
    for (std::size_t frame = 0; frame < frames; ++frame) {
        for (std::size_t channel = 0; channel < 2; ++channel) {
            const float a = actual[(actualOffset + frame) * 2 + channel];
            const float e = expected[(expectedOffset + frame) * 2 + channel];
            if (a != e) {
                throw Failure(what + " frame " + std::to_string(frame) + " channel " +
                              std::to_string(channel) + ": expected " + std::to_string(e) +
                              ", got " + std::to_string(a));
            }
        }
    }
}

std::vector<float> renderOnce(PlaybackSession& session, std::size_t frames) {
    std::vector<float> buffer(frames * 2, kPoison);
    session.render(buffer.data(), frames);
    return buffer;
}

std::vector<float> streamCallbacks(PlaybackSession& session, std::size_t callbackFrames,
                                   std::size_t callbackCount) {
    std::vector<float> joined;
    joined.reserve(callbackFrames * callbackCount * 2);
    for (std::size_t i = 0; i < callbackCount; ++i) {
        const std::vector<float> one = renderOnce(session, callbackFrames);
        joined.insert(joined.end(), one.begin(), one.end());
    }
    return joined;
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

RenderTrack makeTrack(SynthPreset preset) {
    RenderTrack track;
    track.preset = preset;
    return track;
}

// docs/data-models.md 10.7 example: 120 BPM, PPQ 960, 4/4, one note startTick 0 duration
// 1920 with the default preset (release 2400 frames) -> 50400 frames.
RenderSnapshot makeExampleSnapshot() {
    RenderSnapshot snapshot;
    snapshot.tempoMap = {{0, 500000}};
    snapshot.timeSignatures = {{0, 4, 4}};
    snapshot.endTick = 1920;
    snapshot.tracks = {makeTrack(kDefaultPreset)};
    snapshot.events = {noteEvent(0, RenderEventKind::NoteOn, 0, 60, 100, 1),
                       noteEvent(1920, RenderEventKind::NoteOff, 0, 60, 100, 1)};
    return snapshot;
}

// Flat preset (no attack/release tail) so playback from a NoteOn boundary matches the
// offline slice exactly. One note starting at noteOnTick and ending at endTick.
RenderSnapshot makeFlatSnapshot(int microsecondsPerQuarter, Tick noteOnTick, Tick endTick,
                                std::uint32_t noteInstance = 1) {
    RenderSnapshot snapshot;
    snapshot.tempoMap = {{0, microsecondsPerQuarter}};
    snapshot.timeSignatures = {{0, 4, 4}};
    snapshot.endTick = endTick;
    snapshot.tracks = {makeTrack(kFlatPreset)};
    snapshot.events = {noteEvent(noteOnTick, RenderEventKind::NoteOn, 0, 69, 127, noteInstance),
                       noteEvent(endTick, RenderEventKind::NoteOff, 0, 69, 127, noteInstance)};
    return snapshot;
}

std::size_t clickFramesFor(int sampleRate) {
    return static_cast<std::size_t>(std::llround(kClickSeconds * static_cast<double>(sampleRate)));
}

// docs/data-models.md 10.5 click waveform.
double expectedClickSample(std::size_t i, double frequencyHz, int sampleRate) {
    const std::size_t clickFrames = clickFramesFor(sampleRate);
    const double phase = 2.0 * std::numbers::pi * frequencyHz * static_cast<double>(i) /
                         static_cast<double>(sampleRate);
    const double envelope = 1.0 - static_cast<double>(i) / static_cast<double>(clickFrames);
    return kClickAmplitude * std::sin(phase) * envelope;
}

std::uint64_t frameForTickOf(const RenderSnapshot& snapshot, Tick tick) {
    Renderer renderer(snapshot);
    renderer.prepare({kSampleRate, kBlockSize});
    return renderer.frameForTick(tick);
}

std::vector<float> streamUntilFinished(PlaybackSession& session, std::size_t callbackFrames) {
    std::vector<float> joined;
    while (!session.finished()) {
        const std::vector<float> one = renderOnce(session, callbackFrames);
        joined.insert(joined.end(), one.begin(), one.end());
    }
    return joined;
}

}  // namespace

TEST_CASE(loopWrapAtTick1920MatchesRestartFromZero) {
    const RenderSnapshot snapshot = makeExampleSnapshot();
    const OfflineRenderResult offline = renderOffline(snapshot, {kSampleRate, kBlockSize});
    CHECK(offline.frameCount == kTotalFrames);

    // setLoop(0, 1920) is [0, 48000) in frames: 1920 ticks * 25 frames per tick. The loop
    // ends before totalFrames (release tail 48000..50400 is outside the loop).
    PlaybackSession session(snapshot, {kSampleRate, kBlockSize});
    CHECK(session.setLoop(0, 1920));
    CHECK(session.loopEnabled());
    CHECK(session.loopStartTick() == 0);
    CHECK(session.loopEndTick() == 1920);
    CHECK(!session.playing());
    session.play();

    // 45 * 1056 = 47520 frames; the next callback covers 47520..48576, crossing 48000.
    const std::vector<float> beforeWrap = streamCallbacks(session, 1056, 45);
    CHECK(session.playing());
    CHECK(!session.finished());
    CHECK(session.positionFrames() == 47520);
    checkEquals(beforeWrap, sliceOf(offline.interleaved, 0, 47520), "before wrap");

    const std::vector<float> crossing = renderOnce(session, 1056);
    CHECK(session.playing());
    CHECK(!session.finished());
    CHECK(session.positionFrames() == 576);
    // 48000 - 47520 = 480 frames up to the loop end, then 576 frames after the wrap.
    checkFrameMatches(crossing, 0, offline.interleaved, 47520, 480, "tail of first pass");

    // The wrapped part is sample-identical to a fresh session streaming from frame 0: the
    // wrap cleared the voice pool (otherwise the frame-48000 release tail would still sound).
    PlaybackSession fresh(snapshot, {kSampleRate, kBlockSize});
    fresh.play();
    const std::vector<float> fromZero = renderOnce(fresh, 1056);
    checkFrameMatches(crossing, 480, fromZero, 0, 576, "after wrap equals fresh start");
    checkEquals(sliceOf(fromZero, 0, 576), sliceOf(offline.interleaved, 0, 576),
                "fresh start equals offline");
    CHECK(hasNonZero(sliceOf(fromZero, 0, 576)));

    // Streaming past another full lap keeps wrapping and never finishes.
    const std::vector<float> afterWrap = streamCallbacks(session, 1056, 2);
    checkFrameMatches(afterWrap, 0, offline.interleaved, 576, 2 * 1056,
                      "after wrap continues the stream from frame 576");
    const std::vector<float> many = streamCallbacks(session, 1056, 48);
    CHECK(session.playing());
    CHECK(!session.finished());
    CHECK(session.positionFrames() == (576 + 2 * 1056 + 48 * 1056) % 48000);
    CHECK(hasNonZero(many));

    // Metronome: wrapping resets the click cursor to the loop start, so the strong click at
    // frame 0 sounds again 480 frames into the crossing callback.
    PlaybackSession clicked(snapshot, {kSampleRate, kBlockSize});
    CHECK(clicked.setLoop(0, 1920));
    clicked.setMetronomeEnabled(true);
    clicked.play();
    const std::vector<float> clickedBefore = streamCallbacks(clicked, 1056, 45);
    checkFrameMatches(clickedBefore, 44 * 1056, offline.interleaved, 44 * 1056, 1056,
                      "clicked before wrap has no beat at 47520");
    const std::vector<float> clickedCrossing = renderOnce(clicked, 1056);
    CHECK(clicked.positionFrames() == 576);
    checkFrameMatches(clickedCrossing, 0, offline.interleaved, 47520, 480,
                      "clicked tail of first pass");
    for (std::size_t i = 0; i < 96; ++i) {
        const double expected = static_cast<double>(offline.interleaved[i * 2]) +
                                expectedClickSample(i, kClickStrongHz, kSampleRate);
        checkClose(static_cast<double>(clickedCrossing[(480 + i) * 2]), expected, 1e-6,
                   "wrapped click frame " + std::to_string(i));
    }
    // The click really restarted: the frame right after the wrap differs from music alone.
    CHECK(clickedCrossing[481 * 2] != offline.interleaved[1 * 2]);
}

TEST_CASE(shortLoopWrapsMultipleTimesInOneCallback) {
    const RenderSnapshot snapshot = makeExampleSnapshot();
    const OfflineRenderResult offline = renderOffline(snapshot, {kSampleRate, kBlockSize});

    // setLoop(0, 10) -> 250 frames per lap, shorter than the 1056-frame callback.
    {
        PlaybackSession session(snapshot, {kSampleRate, kBlockSize});
        CHECK(session.setLoop(0, 10));
        session.play();
        const std::vector<float> first = renderOnce(session, 1056);
        CHECK(session.playing());
        CHECK(!session.finished());
        // 1056 = 4 * 250 + 56: four full laps from frame 0, then 56 frames of the fifth.
        for (std::size_t lap = 0; lap < 4; ++lap) {
            checkFrameMatches(first, lap * 250, offline.interleaved, 0, 250,
                              "short loop lap " + std::to_string(lap));
        }
        checkFrameMatches(first, 1000, offline.interleaved, 0, 56, "short loop tail");
        CHECK(session.positionFrames() == 56);
        CHECK(hasNonZero(first));

        // The next callback continues from frame 56 and wraps several more times.
        const std::vector<float> second = renderOnce(session, 1056);
        checkFrameMatches(second, 0, offline.interleaved, 56, 194, "second callback start");
        checkFrameMatches(second, 194, offline.interleaved, 0, 250, "second callback lap 1");
        checkFrameMatches(second, 444, offline.interleaved, 0, 250, "second callback lap 2");
        checkFrameMatches(second, 694, offline.interleaved, 0, 250, "second callback lap 3");
        checkFrameMatches(second, 944, offline.interleaved, 0, 112, "second callback tail");
        CHECK(session.positionFrames() == (56 + 1056) % 250);
        CHECK(session.playing());
        CHECK(!session.finished());
    }

    // setLoop(0, 40) -> 1000 frames per lap: exactly one wrap inside a 1056-frame callback.
    {
        PlaybackSession session(snapshot, {kSampleRate, kBlockSize});
        CHECK(session.setLoop(0, 40));
        session.play();
        const std::vector<float> first = renderOnce(session, 1056);
        CHECK(session.playing());
        CHECK(!session.finished());
        CHECK(session.positionFrames() == 56);
        checkFrameMatches(first, 0, offline.interleaved, 0, 1000, "one wrap first lap");
        checkFrameMatches(first, 1000, offline.interleaved, 0, 56, "one wrap second lap");
    }
}

TEST_CASE(outOfRangePositionJumpsToLoopStartAtBlockBoundary) {
    const RenderSnapshot snapshot = makeExampleSnapshot();
    const OfflineRenderResult offline = renderOffline(snapshot, {kSampleRate, kBlockSize});

    // Playing inside loop [0, 48000), then locateFrame(50000) (< total 50400): the locate is
    // applied at the boundary, then step 7 moves the out-of-range position to the loop start.
    PlaybackSession session(snapshot, {kSampleRate, kBlockSize});
    CHECK(session.setLoop(0, 1920));
    session.play();
    (void)streamCallbacks(session, 1056, 10);
    CHECK(session.positionFrames() == 10560);

    session.locateFrame(50000);
    CHECK(session.positionFrames() == 10560);
    const std::vector<float> jumped = renderOnce(session, 1056);
    CHECK(session.playing());
    CHECK(!session.finished());
    CHECK(session.positionFrames() == 1056);
    // The output starts from loop start 0 with cleared voices, i.e. the offline stream.
    checkEquals(jumped, sliceOf(offline.interleaved, 0, 1056), "jump from 50000 to loop start");

    // locateFrame below total but outside loop [24000, 48000): boundary jumps to 24000.
    PlaybackSession inLoop(snapshot, {kSampleRate, kBlockSize});
    CHECK(inLoop.setLoop(960, 1920));
    inLoop.play();
    // Position 0 is before startFrame 24000, so the first boundary jumps there.
    (void)streamCallbacks(inLoop, 1056, 5);
    CHECK(inLoop.positionFrames() == 24000 + 5 * 1056);
    inLoop.locateFrame(1000);
    const std::vector<float> toStart = renderOnce(inLoop, 512);
    CHECK(inLoop.playing());
    CHECK(!inLoop.finished());
    CHECK(inLoop.positionFrames() == 24000 + 512);
    // At 24000 there are no events after the cleared voice pool: silence.
    CHECK(allZero(toStart));

    // locateFrame above total while playing: clamped to total, then loop start (not finished).
    inLoop.locateFrame(kTotalFrames + 5000);
    const std::vector<float> pastEnd = renderOnce(inLoop, 512);
    CHECK(inLoop.playing());
    CHECK(!inLoop.finished());
    CHECK(inLoop.positionFrames() == 24000 + 512);
    CHECK(allZero(pastEnd));
}

TEST_CASE(locatePastTotalUsesLoopOrFinishes) {
    const RenderSnapshot snapshot = makeExampleSnapshot();
    const OfflineRenderResult offline = renderOffline(snapshot, {kSampleRate, kBlockSize});

    // No loop: locating at/past total finishes. With loop [0, 48000): jumps to startFrame and
    // stays unfinished, playing unchanged.
    {
        PlaybackSession session(snapshot, {kSampleRate, kBlockSize});
        session.play();
        (void)renderOnce(session, 512);
        session.locateFrame(kTotalFrames);
        const std::vector<float> end = renderOnce(session, 512);
        CHECK(allZero(end));
        CHECK(session.finished());
        CHECK(!session.playing());
        CHECK(session.positionFrames() == kTotalFrames);

        // Finished state, then a valid loop is installed and a locate to total is requested:
        // block boundary jumps to the loop start and clears finished, but playing stays false
        // because locate never changes playing (it was cleared when playback finished).
        CHECK(session.setLoop(0, 1920));
        session.locateFrame(kTotalFrames + 100);
        const std::vector<float> looped = renderOnce(session, 512);
        CHECK(allZero(looped));
        CHECK(!session.finished());
        CHECK(!session.playing());
        CHECK(session.positionFrames() == 0);

        // play() now resumes from the loop start (finished is false, so no restart logic).
        session.play();
        const std::vector<float> replay = renderOnce(session, 512);
        CHECK(session.playing());
        CHECK(!session.finished());
        CHECK(session.positionFrames() == 512);
        checkEquals(replay, sliceOf(offline.interleaved, 0, 512), "replay from loop start");
    }

    // Loop [24000, 48000), locate past total: locate(startFrame = 24000), finished false.
    {
        PlaybackSession session(snapshot, {kSampleRate, kBlockSize});
        CHECK(session.setLoop(960, 1920));
        session.play();
        (void)streamCallbacks(session, 1056, 3);
        session.locateFrame(kTotalFrames + 1234);
        const std::vector<float> buffer = renderOnce(session, 256);
        CHECK(session.playing());
        CHECK(!session.finished());
        CHECK(session.positionFrames() == 24000 + 256);
        CHECK(allZero(buffer));
    }

    // While stopped, locate past total with a valid loop: position becomes startFrame,
    // finished is cleared, playing stays false.
    {
        PlaybackSession session(snapshot, {kSampleRate, kBlockSize});
        CHECK(session.setLoop(960, 1920));
        session.play();
        (void)streamCallbacks(session, 1056, 2);
        session.stop();
        CHECK(allZero(renderOnce(session, 512)));
        CHECK(!session.playing());
        session.locateFrame(kTotalFrames + 1);
        const std::vector<float> stopped = renderOnce(session, 512);
        CHECK(allZero(stopped));
        CHECK(!session.playing());
        CHECK(!session.finished());
        CHECK(session.positionFrames() == 24000);
    }
}

TEST_CASE(playAfterFinishedRestartsFromLoopStartOrZero) {
    // Flat snapshot: note starts at tick 80 (frame 2000), ends at tick 1920 (frame 48000),
    // no release tail, so 48000 total frames.
    const RenderSnapshot snapshot = makeFlatSnapshot(500000, 80, 1920);
    const OfflineRenderResult offline = renderOffline(snapshot, {kSampleRate, kBlockSize});
    CHECK(offline.frameCount == 48000);
    CHECK(frameForTickOf(snapshot, 80) == 2000);
    CHECK(frameForTickOf(snapshot, 1920) == 48000);

    PlaybackSession session(snapshot, {kSampleRate, kBlockSize});
    session.play();
    (void)streamCallbacks(session, 1056, 3);
    (void)streamUntilFinished(session, 1056);
    CHECK(session.finished());
    CHECK(!session.playing());
    CHECK(session.positionFrames() == 48000);

    // Rendering while finished stays silent.
    CHECK(allZero(renderOnce(session, 512)));

    // Loop [2000, 48000) installed after finishing: play() restarts at the loop start.
    CHECK(session.setLoop(80, 1920));
    CHECK(!session.playing());
    CHECK(session.finished());
    session.play();
    CHECK(session.finished());  // play() only posts a request
    const std::vector<float> restarted = renderOnce(session, 512);
    CHECK(session.playing());
    CHECK(!session.finished());
    CHECK(session.positionFrames() == 2000 + 512);
    checkEquals(restarted, sliceOf(offline.interleaved, 2000, 512), "restart at loop start");
    CHECK(hasNonZero(restarted));
    // The loop end is the track end, so streaming wraps back to the loop start instead of
    // finishing: 48000 - 2512 = 45488 frames later the next frames are from 2000 again.
    const std::vector<float> after = streamCallbacks(session, 1056, 44);  // 46464 frames
    CHECK(session.playing());
    CHECK(!session.finished());
    CHECK(session.positionFrames() == 2000 + (46464 - 45488));
    checkFrameMatches(after, 0, offline.interleaved, 2512, 45488, "through the loop end");
    checkFrameMatches(after, 45488, offline.interleaved, 2000, 46464 - 45488, "after loop wrap");
    CHECK(hasNonZero(after));
}

TEST_CASE(clearLoopDuringPlayEndsNormallyAndPlayRestartsFromZero) {
    const RenderSnapshot snapshot = makeExampleSnapshot();
    const OfflineRenderResult offline = renderOffline(snapshot, {kSampleRate, kBlockSize});

    PlaybackSession session(snapshot, {kSampleRate, kBlockSize});
    CHECK(session.setLoop(0, 1920));
    session.play();
    (void)streamCallbacks(session, 1056, 10);
    CHECK(session.positionFrames() == 10560);
    CHECK(session.playing());

    // Clearing mid-play takes effect at the next block boundary; the track then ends at
    // totalFrames as usual.
    session.clearLoop();
    CHECK(!session.loopEnabled());
    CHECK(session.loopStartTick() == 0);
    CHECK(session.loopEndTick() == 0);
    CHECK(session.playing());  // control method only publishes the loop state

    std::vector<float> tail = streamCallbacks(session, 1056, 1);
    CHECK(session.playing());
    CHECK(!session.finished());
    const std::vector<float> rest = streamUntilFinished(session, 1056);
    tail.insert(tail.end(), rest.begin(), rest.end());
    CHECK(session.finished());
    CHECK(!session.playing());
    CHECK(session.positionFrames() == kTotalFrames);
    const std::size_t remaining = kTotalFrames - 10560;
    CHECK(tail.size() >= remaining * 2);
    checkEquals(sliceOf(tail, 0, remaining), sliceOf(offline.interleaved, 10560, remaining),
                "clearLoop tail equals offline");
    for (std::size_t i = remaining * 2; i < tail.size(); ++i) {
        CHECK(tail[i] == 0.0f);
    }

    // After finishing with the loop cleared, play() restarts from frame 0.
    session.play();
    const std::vector<float> restarted = renderOnce(session, 512);
    CHECK(session.playing());
    CHECK(!session.finished());
    CHECK(session.positionFrames() == 512);
    checkEquals(restarted, sliceOf(offline.interleaved, 0, 512), "restart from zero");
    CHECK(hasNonZero(restarted));
}

TEST_CASE(invalidLoopBehavesAsNormalEndAndEndFrameIsTruncatedToTotal) {
    const RenderSnapshot snapshot = makeExampleSnapshot();
    const OfflineRenderResult offline = renderOffline(snapshot, {kSampleRate, kBlockSize});

    // setLoop(3000, 3100): frameForTick gives [75000, 77500); endFrame truncates to 50400,
    // so startFrame >= endFrame and the loop is invalid.
    {
        PlaybackSession session(snapshot, {kSampleRate, kBlockSize});
        CHECK(session.setLoop(3000, 3100));
        CHECK(session.loopEnabled());
        CHECK(session.loopStartTick() == 3000);
        CHECK(session.loopEndTick() == 3100);
        session.play();
        const std::vector<float> streamed = streamUntilFinished(session, 1056);
        CHECK(session.finished());
        CHECK(!session.playing());
        CHECK(session.positionFrames() == kTotalFrames);
        const std::size_t frames = streamed.size() / 2;
        checkEquals(sliceOf(streamed, 0, kTotalFrames), offline.interleaved,
                    "invalid loop equals offline");
        CHECK(allZero(sliceOf(streamed, kTotalFrames, frames - kTotalFrames)));
    }

    // setLoop(2500, 3000): frameForTick(start) = 62500 > total, invalid the same way.
    {
        PlaybackSession session(snapshot, {kSampleRate, kBlockSize});
        CHECK(session.setLoop(2500, 3000));
        session.play();
        const std::vector<float> streamed = streamUntilFinished(session, 1056);
        CHECK(session.finished());
        CHECK(!session.playing());
        CHECK(session.positionFrames() == kTotalFrames);
        checkEquals(sliceOf(streamed, 0, kTotalFrames), offline.interleaved,
                    "invalid loop past total equals offline");
    }

    // setLoop(0, 5000): startFrame = 0, endFrame = min(125000, 50400) = 50400 -> valid loop
    // [0, 50400). Reaching 50400 wraps instead of finishing; the last 288 frames of the
    // 48th callback are the first 288 frames of the track again, with voices cleared.
    {
        PlaybackSession session(snapshot, {kSampleRate, kBlockSize});
        CHECK(session.setLoop(0, 5000));
        session.play();
        const std::vector<float> callbacks = streamCallbacks(session, 1056, 47);
        checkEquals(callbacks, sliceOf(offline.interleaved, 0, 47 * 1056),
                    "before truncated loop end");
        CHECK(session.positionFrames() == 47 * 1056);

        const std::vector<float> crossing = renderOnce(session, 1056);
        CHECK(session.playing());
        CHECK(!session.finished());
        // 50400 - 49632 = 768 frames to the loop end, then wrap to 0 and fill 288 more.
        CHECK(session.positionFrames() == 288);
        checkEquals(sliceOf(crossing, 0, 768), sliceOf(offline.interleaved, 49632, 768),
                    "truncated loop end tail");
        checkEquals(sliceOf(crossing, 768, 288), sliceOf(offline.interleaved, 0, 288),
                    "after wrap to zero");

        // Next callback runs 288..1344 (the note retriggered at the loop start) and stays
        // inside the loop.
        const std::vector<float> inside = renderOnce(session, 1056);
        CHECK(session.positionFrames() == 288 + 1056);
        CHECK(session.playing());
        CHECK(!session.finished());
        checkEquals(inside, sliceOf(offline.interleaved, 288, 1056), "inside wrapped loop");
    }
}

TEST_CASE(loopTickConversionMatchesRendererFrameForTickAcrossTempos) {
    // 60 BPM at tick 0, 240 BPM from tick 960: frameForTick(480) = 24000,
    // frameForTick(1440) = 48000 + 6000 = 54000, frameForTick(2880) = 72000.
    RenderSnapshot snapshot;
    snapshot.tempoMap = {{0, 1000000}, {960, 250000}};
    snapshot.timeSignatures = {{0, 4, 4}};
    snapshot.endTick = 2880;
    snapshot.tracks = {makeTrack(kFlatPreset)};
    snapshot.events = {noteEvent(480, RenderEventKind::NoteOn, 0, 69, 127, 1),
                       noteEvent(2880, RenderEventKind::NoteOff, 0, 69, 127, 1)};

    CHECK(frameForTickOf(snapshot, 480) == 24000);
    CHECK(frameForTickOf(snapshot, 1440) == 54000);
    CHECK(frameForTickOf(snapshot, 2880) == 72000);
    const OfflineRenderResult offline = renderOffline(snapshot, {kSampleRate, kBlockSize});
    CHECK(offline.frameCount == 72000);

    // Loop [frameForTick(480), frameForTick(1440)) = [24000, 54000). Starting at 0 is before
    // the loop, so the first boundary jumps to 24000 (where the note starts).
    PlaybackSession session(snapshot, {kSampleRate, kBlockSize});
    CHECK(session.setLoop(480, 1440));
    session.play();
    const std::vector<float> first = renderOnce(session, 1056);
    CHECK(session.playing());
    CHECK(!session.finished());
    CHECK(session.positionFrames() == 24000 + 1056);
    checkEquals(first, sliceOf(offline.interleaved, 24000, 1056), "jump to tempo-crossing start");
    CHECK(hasNonZero(first));

    // 27 more callbacks: 24000 + 28 * 1056 = 53568 < 54000.
    const std::vector<float> next27 = streamCallbacks(session, 1056, 27);
    checkFrameMatches(next27, 0, offline.interleaved, 25056, 27 * 1056,
                      "inside tempo-crossing loop");
    CHECK(session.positionFrames() == 24000 + 28 * 1056);
    CHECK(session.positionFrames() == 53568);

    const std::vector<float> crossing = renderOnce(session, 1056);
    CHECK(session.playing());
    CHECK(!session.finished());
    // 54000 - 53568 = 432 frames to the loop end, then wrap to 24000 and fill 624 more; the
    // note retriggers at 24000 because the flat NoteOn sits exactly on the loop start.
    CHECK(session.positionFrames() == 24000 + 624);
    checkFrameMatches(crossing, 0, offline.interleaved, 53568, 432, "tempo-crossing tail");
    checkFrameMatches(crossing, 432, offline.interleaved, 24000, 624,
                      "tempo-crossing after wrap");
}

TEST_CASE(snapshotSwitchRecomputesLoopWithNewTempo) {
    const RenderSnapshot original = makeExampleSnapshot();

    struct Case {
        int microsecondsPerQuarter;
        std::uint64_t noteOnFrame;   // tick 480
        std::uint64_t noteOffFrame;  // tick 1920 == totalFrames (flat preset)
    };
    const Case cases[] = {{1000000, 24000, 96000}, {250000, 6000, 24000}};

    for (const Case& testCase : cases) {
        const RenderSnapshot next = makeFlatSnapshot(testCase.microsecondsPerQuarter, 480, 1920);
        CHECK(frameForTickOf(next, 480) == testCase.noteOnFrame);
        CHECK(frameForTickOf(next, 1920) == testCase.noteOffFrame);
        const OfflineRenderResult nextOffline = renderOffline(next, {kSampleRate, kBlockSize});
        CHECK(nextOffline.frameCount == testCase.noteOffFrame);

        PlaybackSession session(original, {kSampleRate, kBlockSize});
        CHECK(session.setLoop(0, 1920));
        session.play();
        // Advance the original session to the new snapshot's NoteOn frame (which is also
        // its frameForTick(480), i.e. where a fresh locate in the new program starts a note).
        const std::size_t fullCallbacks =
            static_cast<std::size_t>((testCase.noteOnFrame - 1056) / 1056);
        (void)streamCallbacks(session, 1056, fullCallbacks);
        const std::size_t rest = static_cast<std::size_t>(testCase.noteOnFrame) -
                                 fullCallbacks * 1056;
        (void)renderOnce(session, rest);
        CHECK(session.positionFrames() == testCase.noteOnFrame);

        // Switch: position is kept, totalFrames updates at the boundary, the note starts
        // because the new program was located at the current position.
        session.updateSnapshot(next);
        CHECK(session.totalFrames() == kTotalFrames);  // audio thread has not switched yet
        const std::vector<float> first = renderOnce(session, 1056);
        CHECK(session.totalFrames() == testCase.noteOffFrame);
        CHECK(session.playing());
        CHECK(!session.finished());
        CHECK(session.positionFrames() == testCase.noteOnFrame + 1056);
        checkEquals(first, sliceOf(nextOffline.interleaved, testCase.noteOnFrame, 1056),
                    "new tempo snapshot at loop position");

        // Stream until the loop end (the new snapshot's total): it wraps to frameForTick(0) =
        // 0 instead of finishing, proving endFrame follows the new tempo's frameForTick.
        const std::uint64_t loopLength = testCase.noteOffFrame;
        while (session.positionFrames() + 1056 < loopLength) {
            (void)renderOnce(session, 1056);
        }
        const std::uint64_t beforeWrap = session.positionFrames();
        CHECK(beforeWrap + 1056 >= loopLength);
        const std::size_t toEnd = static_cast<std::size_t>(loopLength - beforeWrap);
        const std::vector<float> crossing = renderOnce(session, 1056);
        CHECK(session.playing());
        CHECK(!session.finished());
        CHECK(session.positionFrames() == 1056 - toEnd);
        checkFrameMatches(crossing, 0, nextOffline.interleaved, beforeWrap, toEnd,
                          "new tempo tail before wrap");
        // After the wrap the voice pool is cleared; the NoteOn at tick 480 is still ahead.
        checkFrameMatches(crossing, toEnd, nextOffline.interleaved, 0, 1056 - toEnd,
                          "new tempo after wrap");
    }
}

TEST_CASE(stoppedStateLoopChangesDoNotChangePlaying) {
    const RenderSnapshot snapshot = makeExampleSnapshot();
    const OfflineRenderResult offline = renderOffline(snapshot, {kSampleRate, kBlockSize});

    PlaybackSession session(snapshot, {kSampleRate, kBlockSize});
    CHECK(!session.playing());
    CHECK(!session.finished());

    // Loop changes while stopped: playing stays false and the stopped state writes silence
    // without advancing or jumping.
    CHECK(session.setLoop(0, 1920));
    CHECK(session.loopEnabled());
    CHECK(!session.playing());
    CHECK(!session.finished());
    CHECK(allZero(renderOnce(session, 512)));
    CHECK(!session.playing());
    CHECK(session.positionFrames() == 0);

    session.clearLoop();
    CHECK(!session.loopEnabled());
    CHECK(!session.playing());
    CHECK(allZero(renderOnce(session, 512)));
    CHECK(session.positionFrames() == 0);

    // A loop set while stopped is used by the following play().
    CHECK(session.setLoop(0, 1920));
    session.play();
    const std::vector<float> started = renderOnce(session, 512);
    CHECK(session.playing());
    CHECK(!session.finished());
    CHECK(session.positionFrames() == 512);
    checkEquals(started, sliceOf(offline.interleaved, 0, 512), "play uses stopped-state loop");

    // Stop mid-play, set a loop elsewhere: while stopped the position does not jump.
    session.stop();
    CHECK(allZero(renderOnce(session, 512)));
    CHECK(!session.playing());
    CHECK(session.positionFrames() == 512);
    CHECK(session.setLoop(960, 1920));
    CHECK(!session.playing());
    CHECK(allZero(renderOnce(session, 512)));
    CHECK(!session.playing());
    CHECK(session.positionFrames() == 512);

    // clearLoop while stopped keeps playing false; setting a loop again and playing jumps to
    // startFrame at the block boundary because the position is outside [24000, 48000).
    session.clearLoop();
    CHECK(!session.playing());
    CHECK(session.setLoop(960, 1920));
    CHECK(!session.playing());
    session.play();
    const std::vector<float> jumped = renderOnce(session, 512);
    CHECK(session.playing());
    CHECK(!session.finished());
    CHECK(session.positionFrames() == 24000 + 512);
    CHECK(allZero(jumped));

    // Finished + stopped: loop changes do not clear finished or start playback.
    PlaybackSession finished(snapshot, {kSampleRate, kBlockSize});
    finished.play();
    (void)streamUntilFinished(finished, 1056);
    CHECK(finished.finished());
    CHECK(!finished.playing());
    const std::uint64_t endPosition = finished.positionFrames();
    CHECK(finished.setLoop(0, 1920));
    CHECK(finished.finished());
    CHECK(!finished.playing());
    finished.clearLoop();
    CHECK(finished.finished());
    CHECK(!finished.playing());
    CHECK(finished.positionFrames() == endPosition);
    CHECK(allZero(renderOnce(finished, 512)));
}

TEST_CASE(setLoopValidationAndGetters) {
    const RenderSnapshot snapshot = makeExampleSnapshot();
    PlaybackSession session(snapshot, {kSampleRate, kBlockSize});

    CHECK(!session.loopEnabled());
    CHECK(session.loopStartTick() == 0);
    CHECK(session.loopEndTick() == 0);

    // Invalid inputs return false and leave the (disabled) loop untouched.
    CHECK(!session.setLoop(-1, 1920));
    CHECK(!session.setLoop(1920, 1920));
    CHECK(!session.setLoop(1920, 100));
    CHECK(!session.setLoop(0, -5));
    CHECK(!session.setLoop(kMaxTick, kMaxTick + 10));  // clamp makes end == start
    CHECK(!session.loopEnabled());
    CHECK(session.loopStartTick() == 0);
    CHECK(session.loopEndTick() == 0);

    // Valid loop stored. endTick > kMaxTick is clamped to kMaxTick, so start <= kMaxTick is
    // accepted and reported at the clamped end.
    CHECK(session.setLoop(kMaxTick - 10, kMaxTick + 100000));
    CHECK(session.loopEnabled());
    CHECK(session.loopStartTick() == kMaxTick - 10);
    CHECK(session.loopEndTick() == kMaxTick);
    // start > kMaxTick is rejected even though the end clamps to kMaxTick.
    CHECK(!session.setLoop(kMaxTick + 1, kMaxTick + 2));
    CHECK(session.loopStartTick() == kMaxTick - 10);
    CHECK(session.loopEndTick() == kMaxTick);

    // A valid loop is stored, then failed calls keep it unchanged.
    CHECK(session.setLoop(0, 1920));
    CHECK(session.loopEnabled());
    CHECK(session.loopStartTick() == 0);
    CHECK(session.loopEndTick() == 1920);
    CHECK(!session.setLoop(-1, 500));
    CHECK(!session.setLoop(kMaxTick + 1, kMaxTick + 2));
    CHECK(!session.setLoop(5000, 4000));
    CHECK(!session.setLoop(5000, 5000));
    CHECK(!session.setLoop(5000, 4999));
    CHECK(!session.setLoop(0, 0));
    CHECK(!session.setLoop(-100, -50));
    CHECK(session.loopEnabled());
    CHECK(session.loopStartTick() == 0);
    CHECK(session.loopEndTick() == 1920);

    // clearLoop: disabled and both ticks zeroed.
    session.clearLoop();
    CHECK(!session.loopEnabled());
    CHECK(session.loopStartTick() == 0);
    CHECK(session.loopEndTick() == 0);
    // clearLoop is idempotent.
    session.clearLoop();
    CHECK(!session.loopEnabled());
    CHECK(session.loopStartTick() == 0);
    CHECK(session.loopEndTick() == 0);
    // An invalid setLoop after clearLoop keeps the cleared state.
    CHECK(!session.setLoop(10, 5));
    CHECK(!session.loopEnabled());
    CHECK(session.loopStartTick() == 0);
    CHECK(session.loopEndTick() == 0);
}

TEST_CASE(snapshotSwitchKeepsPositionAndStreamsNewSnapshot) {
    // Original session: 120 BPM example, 50400 frames, default preset with release tail.
    const RenderSnapshot original = makeExampleSnapshot();
    // New snapshot: 120 BPM, flat preset, NoteOn at tick 400 (frame 10000) and NoteOff at
    // tick 1600 (frame 40000) -> 40000 total frames (shorter than the original's 50400).
    const RenderSnapshot next = makeFlatSnapshot(500000, 400, 1600);
    CHECK(frameForTickOf(next, 400) == 10000);
    CHECK(frameForTickOf(next, 1600) == 40000);
    const OfflineRenderResult nextOffline = renderOffline(next, {kSampleRate, kBlockSize});
    CHECK(nextOffline.frameCount == 40000);

    PlaybackSession session(original, {kSampleRate, kBlockSize});
    session.play();
    // Advance to frame 10000: 9 * 1056 = 9504, then 496 more.
    (void)streamCallbacks(session, 1056, 9);
    (void)renderOnce(session, 496);
    CHECK(session.positionFrames() == 10000);

    // Switch with position 10000 < new total 40000: kept, new note starts at the NoteOn
    // position, and streaming equals the new snapshot's offline slice from 10000.
    session.updateSnapshot(next);
    CHECK(session.totalFrames() == kTotalFrames);
    CHECK(session.positionFrames() == 10000);
    const std::vector<float> first = renderOnce(session, 1056);
    CHECK(session.totalFrames() == 40000);
    CHECK(session.playing());
    CHECK(!session.finished());
    CHECK(session.positionFrames() == 11056);
    checkEquals(first, sliceOf(nextOffline.interleaved, 10000, 1056), "first callback after switch");
    CHECK(hasNonZero(first));

    const std::vector<float> rest = streamCallbacks(session, 1056, 20);
    checkFrameMatches(rest, 0, nextOffline.interleaved, 11056, 20 * 1056,
                      "after switch matches new snapshot offline");
    CHECK(session.positionFrames() == 11056 + 20 * 1056);
    CHECK(session.playing());
    CHECK(!session.finished());

    // Finish on the new snapshot: ends at the new totalFrames, not the old one.
    const std::vector<float> tail = streamUntilFinished(session, 1056);
    CHECK(session.finished());
    CHECK(!session.playing());
    CHECK(session.positionFrames() == 40000);
    const std::uint64_t from = 11056 + 20 * 1056;
    const std::size_t valid = static_cast<std::size_t>(40000 - from);
    CHECK(tail.size() >= valid * 2);
    checkEquals(sliceOf(tail, 0, valid), sliceOf(nextOffline.interleaved, from, valid),
                "new snapshot tail");
    for (std::size_t i = valid * 2; i < tail.size(); ++i) {
        CHECK(tail[i] == 0.0f);
    }

    // No loop in the new snapshot: loop state is session state and survives the switch.
    CHECK(!session.loopEnabled());
}

TEST_CASE(snapshotSwitchToShorterWithPositionPastNewTotal) {
    const RenderSnapshot original = makeExampleSnapshot();  // 50400 frames
    const RenderSnapshot shorter = makeFlatSnapshot(500000, 400, 1600);  // 40000 frames

    // No loop: position 45000 >= new total 40000 -> finished, positionFrames kept untruncated,
    // and the next render is silent with finished still true.
    {
        PlaybackSession session(original, {kSampleRate, kBlockSize});
        session.play();
        // 42 * 1056 = 44352, then 648 more -> 45000.
        (void)streamCallbacks(session, 1056, 42);
        (void)renderOnce(session, 648);
        CHECK(session.positionFrames() == 45000);

        session.updateSnapshot(shorter);
        const std::vector<float> buffer = renderOnce(session, 512);
        CHECK(allZero(buffer));
        CHECK(session.totalFrames() == 40000);
        CHECK(session.finished());
        CHECK(!session.playing());
        CHECK(session.positionFrames() == 45000);  // not truncated to the new total
        CHECK(session.playing() == false);

        // Renders stay silent and keep finished.
        CHECK(allZero(renderOnce(session, 512)));
        CHECK(session.finished());
        CHECK(!session.playing());
        CHECK(session.positionFrames() == 45000);
    }

    // Same switch while stopped: finished becomes true and playing stays false.
    {
        PlaybackSession session(original, {kSampleRate, kBlockSize});
        session.play();
        (void)streamCallbacks(session, 1056, 42);
        (void)renderOnce(session, 648);
        session.stop();
        CHECK(allZero(renderOnce(session, 512)));
        CHECK(!session.playing());
        session.updateSnapshot(shorter);
        CHECK(allZero(renderOnce(session, 512)));
        CHECK(session.totalFrames() == 40000);
        CHECK(session.finished());
        CHECK(!session.playing());
        CHECK(session.positionFrames() == 45000);
    }

    // Valid loop in the new snapshot: switch jumps to the loop start and clears finished;
    // playing is unchanged (stays false while stopped, stays true while playing). The loop
    // [tick 400, tick 1600) is installed right before the switch, so it is evaluated with
    // the new snapshot's tempo: [10000, 40000). Position 45000 >= 40000 -> jump to 10000.
    const RenderSnapshot looped = makeFlatSnapshot(500000, 400, 1600);
    const OfflineRenderResult loopedOffline = renderOffline(looped, {kSampleRate, kBlockSize});
    {
        PlaybackSession session(original, {kSampleRate, kBlockSize});
        session.play();
        (void)streamCallbacks(session, 1056, 42);
        (void)renderOnce(session, 648);
        CHECK(session.positionFrames() == 45000);
        CHECK(session.setLoop(400, 1600));
        session.updateSnapshot(looped);
        const std::vector<float> buffer = renderOnce(session, 512);
        CHECK(session.totalFrames() == 40000);
        CHECK(session.playing());
        CHECK(!session.finished());
        CHECK(session.positionFrames() == 10000 + 512);
        checkEquals(buffer, sliceOf(loopedOffline.interleaved, 10000, 512),
                    "switch past total jumps to loop start");
        CHECK(hasNonZero(buffer));
    }
    {
        PlaybackSession session(original, {kSampleRate, kBlockSize});
        session.play();
        (void)streamCallbacks(session, 1056, 42);
        (void)renderOnce(session, 648);
        session.stop();
        CHECK(allZero(renderOnce(session, 512)));
        CHECK(!session.playing());
        CHECK(session.positionFrames() == 45000);
        CHECK(session.setLoop(400, 1600));
        session.updateSnapshot(looped);
        const std::vector<float> buffer = renderOnce(session, 512);
        CHECK(allZero(buffer));
        CHECK(session.totalFrames() == 40000);
        CHECK(!session.finished());
        CHECK(!session.playing());
        CHECK(session.positionFrames() == 10000);

        // play() resumes from the loop start.
        session.play();
        const std::vector<float> replay = renderOnce(session, 512);
        CHECK(session.playing());
        CHECK(session.positionFrames() == 10000 + 512);
        checkEquals(replay, sliceOf(loopedOffline.interleaved, 10000, 512),
                    "stopped switch then play");
    }
}

TEST_CASE(updateSnapshotCoalescesPendingAndFreesReplacedProgram) {
    const RenderSnapshot original = makeExampleSnapshot();
    PlaybackSession session(original, {kSampleRate, kBlockSize});
    const int baseline = detail::liveRenderProgramCount();
    CHECK(baseline >= 1);

    // Two updates before the audio thread consumes: the first becomes pending, the second
    // replaces and frees it before updateSnapshot returns.
    session.updateSnapshot(makeFlatSnapshot(500000, 400, 1600));  // 40000 frames
    CHECK(detail::liveRenderProgramCount() == baseline + 1);
    session.updateSnapshot(makeFlatSnapshot(1000000, 480, 1920));  // 96000 frames
    CHECK(detail::liveRenderProgramCount() == baseline + 1);  // replaced pending freed

    // Only the last one takes effect.
    const std::vector<float> buffer = renderOnce(session, 512);
    CHECK(session.totalFrames() == 96000);
    CHECK(detail::liveRenderProgramCount() == baseline + 1);  // old active retired, not freed
    CHECK(session.playing() == false);
    CHECK(allZero(buffer));
}

TEST_CASE(updateSnapshotPrepareFailureKeepsOldProgramAndPending) {
    const RenderSnapshot original = makeExampleSnapshot();
    PlaybackSession session(original, {kSampleRate, kBlockSize});
    session.play();
    const std::vector<float> first = renderOnce(session, 512);
    CHECK(session.playing());

    // Snapshot that makes ClickTrack::prepare throw: endTick is huge and the denominator
    // makes beatTicks 1, so the projected click count exceeds kMaxClicks.
    RenderSnapshot bad;
    bad.tempoMap = {{0, 500000}};
    bad.timeSignatures = {{0, 4, 4000}};  // beatTicks = max(1, 3840 / 4000) = 1
    bad.endTick = 2000000;                // 2,000,000 beats > kMaxClicks (1,000,000)
    bad.tracks = {makeTrack(kFlatPreset)};
    bad.events = {noteEvent(0, RenderEventKind::NoteOn, 0, 60, 100, 1),
                  noteEvent(1920, RenderEventKind::NoteOff, 0, 60, 100, 1)};

    const int beforeFailure = detail::liveRenderProgramCount();
    CHECK(throwsInvalidArgument([&] { session.updateSnapshot(bad); }));
    CHECK(detail::liveRenderProgramCount() == beforeFailure);  // no leak from the failed build
    CHECK(session.totalFrames() == kTotalFrames);

    // A good pending installed first survives a later failed update.
    const RenderSnapshot pending = makeFlatSnapshot(500000, 400, 1600);  // 40000 frames
    session.updateSnapshot(pending);
    CHECK(detail::liveRenderProgramCount() == beforeFailure + 1);
    CHECK(throwsInvalidArgument([&] { session.updateSnapshot(bad); }));
    CHECK(detail::liveRenderProgramCount() == beforeFailure + 1);

    // The original snapshot keeps playing until the pending switch; then the good pending
    // snapshot takes effect (not the failed update).
    const std::vector<float> second = renderOnce(session, 512);
    CHECK(session.totalFrames() == 40000);
    CHECK(session.playing());
    CHECK(!session.finished());
    CHECK(session.positionFrames() == 1024);
    CHECK(hasNonZero(first));
    // The good pending snapshot is a flat note starting at frame 10000; frames 512..1024
    // (where the old snapshot's release tail would still sound) are silent under it.
    CHECK(allZero(second));
    // The note starts a few callbacks later, so the good snapshot really is rendering.
    CHECK(hasNonZero(streamCallbacks(session, 1056, 10)));
}

TEST_CASE(retiredProgramsLifetimeAndCollectRetired) {
    const RenderSnapshot original = makeExampleSnapshot();
    const RenderSnapshot next = makeFlatSnapshot(500000, 400, 1600);

    PlaybackSession session(original, {kSampleRate, kBlockSize});
    const int baseline = detail::liveRenderProgramCount();
    CHECK(baseline >= 1);

    // Pending, not yet switched: two live programs (active + pending).
    session.updateSnapshot(next);
    CHECK(detail::liveRenderProgramCount() == baseline + 1);

    // Rendering switches at the boundary: old active goes to the retired stack and stays
    // alive (the audio thread never deletes), so the count does not drop.
    (void)renderOnce(session, 512);
    CHECK(session.totalFrames() == 40000);
    CHECK(detail::liveRenderProgramCount() == baseline + 1);

    // collectRetired frees the retired old active; the new active stays, so the count
    // drops back to baseline.
    session.collectRetired();
    CHECK(detail::liveRenderProgramCount() == baseline);
    // collectRetired with an empty stack is harmless.
    session.collectRetired();
    CHECK(detail::liveRenderProgramCount() == baseline);

    // Two switches without collecting in between accumulate on the retired chain.
    session.updateSnapshot(makeFlatSnapshot(500000, 400, 1600));
    (void)renderOnce(session, 512);
    CHECK(detail::liveRenderProgramCount() == baseline + 1);
    session.updateSnapshot(makeFlatSnapshot(1000000, 480, 1920));
    (void)renderOnce(session, 512);
    CHECK(detail::liveRenderProgramCount() == baseline + 2);
    CHECK(session.totalFrames() == 96000);
    session.collectRetired();
    CHECK(detail::liveRenderProgramCount() == baseline);
    CHECK(session.totalFrames() == 96000);
}

TEST_CASE(sessionDestructorReleasesAllPrograms) {
    const RenderSnapshot original = makeExampleSnapshot();
    const RenderSnapshot next = makeFlatSnapshot(500000, 400, 1600);
    const int baseline = detail::liveRenderProgramCount();
    {
        PlaybackSession session(original, {kSampleRate, kBlockSize});
        CHECK(detail::liveRenderProgramCount() == baseline + 1);
        session.play();
        (void)renderOnce(session, 512);

        // Retired chain node + pending node both alive at destruction.
        session.updateSnapshot(next);
        (void)renderOnce(session, 512);  // old active retired, next active
        CHECK(detail::liveRenderProgramCount() == baseline + 2);
        session.updateSnapshot(original);  // pending, never consumed
        CHECK(detail::liveRenderProgramCount() == baseline + 3);
        session.collectRetired();
        CHECK(detail::liveRenderProgramCount() == baseline + 2);  // active + pending
    }
    CHECK(detail::liveRenderProgramCount() == baseline);

    // Destructor with only a non-empty retired chain (no pending).
    {
        PlaybackSession session(original, {kSampleRate, kBlockSize});
        session.updateSnapshot(next);
        (void)renderOnce(session, 512);
        CHECK(detail::liveRenderProgramCount() == baseline + 2);
    }
    CHECK(detail::liveRenderProgramCount() == baseline);
}

TEST_CASE(concurrentRenderLoopAndControlCallsSmoke) {
    const RenderSnapshot originals[] = {
        makeExampleSnapshot(),
        makeFlatSnapshot(500000, 400, 1600),
        makeFlatSnapshot(1000000, 480, 1920),
    };

    const int baseline = detail::liveRenderProgramCount();
    {
        PlaybackSession session(originals[0], {kSampleRate, kBlockSize});
        session.play();

        std::atomic<bool> stop{false};
        std::atomic<int> rendered{0};
        std::vector<float> buffer(1056 * 2, 0.0f);

        std::thread audio([&] {
            while (!stop.load(std::memory_order_acquire)) {
                session.render(buffer.data(), 1056);
                rendered.fetch_add(1, std::memory_order_relaxed);
            }
        });

        std::size_t index = 0;
        for (int i = 0; i < 400; ++i) {
            switch (i % 5) {
                case 0:
                    session.setLoop(0, 1920);
                    break;
                case 1:
                    session.setLoop(960, 1920);
                    break;
                case 2:
                    session.clearLoop();
                    break;
                case 3:
                    session.updateSnapshot(originals[index++ % 3]);
                    break;
                default:
                    session.collectRetired();
                    break;
            }
            if (i % 7 == 0) {
                session.play();
            }
            if (i % 11 == 0) {
                session.stop();
            }
            if (i % 64 == 0) {
                std::this_thread::yield();
            }
            // Queries are atomic reads and must be safe while the audio thread renders.
            (void)session.playing();
            (void)session.finished();
            (void)session.positionFrames();
            (void)session.totalFrames();
            (void)session.loopEnabled();
        }
        stop.store(true, std::memory_order_release);
        audio.join();
        CHECK(rendered.load() > 0);
        session.collectRetired();
    }
    CHECK(detail::liveRenderProgramCount() == baseline);
}
