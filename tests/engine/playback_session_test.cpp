#include "test_framework.hpp"

#include "daw/core/document.hpp"
#include "daw/engine/click_track.hpp"
#include "daw/engine/playback.hpp"
#include "daw/engine/render_snapshot.hpp"
#include "daw/engine/renderer.hpp"
#include "daw/engine/synth_preset.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using namespace daw::core;
using namespace daw::engine;
using namespace daw::test;

namespace {

constexpr int kSampleRate = 48000;
constexpr int kBlockSize = 512;
constexpr std::size_t kTotalFrames = 50400;  // docs/data-models.md 10.7 example.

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

void checkClose(double actual, double expected, double tolerance, const char* what = "") {
    if (!(std::fabs(actual - expected) <= tolerance)) {
        throw Failure(std::string(what) + " expected " + std::to_string(expected) + ", got " +
                      std::to_string(actual) + " (tolerance " + std::to_string(tolerance) + ")");
    }
}

bool allZero(const std::vector<float>& interleaved) {
    for (const float sample : interleaved) {
        if (sample != 0.0f) return false;
    }
    return true;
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
// 1920 with the default preset (release 2400 frames) -> 50400 frames, beats at frame 0 and
// frame 24000.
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

// Expected click contribution at an absolute frame of the 10.7 example: strong at 0 and
// weak at 24000.
double exampleClickAt(std::uint64_t frame, int sampleRate) {
    const std::size_t clickFrames = clickFramesFor(sampleRate);
    double value = 0.0;
    if (frame < clickFrames) {
        value += expectedClickSample(static_cast<std::size_t>(frame), kClickStrongHz, sampleRate);
    }
    if (frame >= 24000 && frame - 24000 < clickFrames) {
        value += expectedClickSample(static_cast<std::size_t>(frame - 24000), kClickWeakHz,
                                     sampleRate);
    }
    return value;
}

void checkClickDiff(const std::vector<float>& streamed, const std::vector<float>& music,
                    std::uint64_t startFrame, double (*clickAt)(std::uint64_t, int),
                    const char* what) {
    CHECK(streamed.size() == music.size());
    const std::size_t frames = streamed.size() / 2;
    for (std::size_t i = 0; i < frames; ++i) {
        const std::uint64_t frame = startFrame + i;
        const double expectedClick = clickAt(frame, kSampleRate);
        const double expectedLeft = static_cast<double>(music[i * 2]) + expectedClick;
        const double expectedRight = static_cast<double>(music[i * 2 + 1]) + expectedClick;
        checkClose(streamed[i * 2], expectedLeft, 1e-6, what);
        checkClose(streamed[i * 2 + 1], expectedRight, 1e-6, what);
    }
}

}  // namespace

TEST_CASE(playbackSessionStreamsOfflineIdenticalAndSilencesTail) {
    const RenderSnapshot snapshot = makeExampleSnapshot();
    const RenderConfig config{kSampleRate, kBlockSize};
    const OfflineRenderResult offline = renderOffline(snapshot, config);
    CHECK(offline.frameCount == kTotalFrames);

    PlaybackSession session(snapshot, config);
    CHECK(session.sampleRate() == kSampleRate);
    CHECK(session.totalFrames() == kTotalFrames);
    CHECK(session.positionFrames() == 0);
    CHECK(!session.playing());
    CHECK(!session.finished());
    CHECK(!session.metronomeEnabled());

    // play() only posts a request: the block-boundary state does not change until render().
    session.play();
    CHECK(!session.playing());
    CHECK(!session.finished());
    CHECK(session.positionFrames() == 0);

    // 10.7: bufferFrames 1056 -> 47 full callbacks, the 48th writes 768 valid frames and
    // zeroes the remaining 288.
    const std::vector<float> first47 = streamCallbacks(session, 1056, 47);
    CHECK(session.playing());
    CHECK(!session.finished());
    CHECK(session.positionFrames() == 47 * 1056);
    checkEquals(first47, sliceOf(offline.interleaved, 0, 47 * 1056), "first 47 callbacks");

    const std::vector<float> last = renderOnce(session, 1056);
    CHECK(session.finished());
    CHECK(!session.playing());
    CHECK(session.positionFrames() == kTotalFrames);
    // Valid frames 49632..50399 (768 frames) match the offline tail; the rest is silence.
    checkEquals(sliceOf(last, 0, 768),
                sliceOf(offline.interleaved, 47 * 1056, kTotalFrames - 47 * 1056), "last 768");
    for (std::size_t frame = 768; frame < 1056; ++frame) {
        CHECK(last[frame * 2] == 0.0f);
        CHECK(last[frame * 2 + 1] == 0.0f);
    }

    // Every sample of the stream up to totalFrames matches renderOffline exactly.
    std::vector<float> joined = first47;
    joined.insert(joined.end(), last.begin(), last.begin() + static_cast<std::ptrdiff_t>(768 * 2));
    checkEquals(joined, offline.interleaved, "full stream");

    // Calling render after the end keeps writing silence and leaves the position alone.
    const std::vector<float> afterEnd = renderOnce(session, 1056);
    CHECK(allZero(afterEnd));
    CHECK(session.finished());
    CHECK(!session.playing());
    CHECK(session.positionFrames() == kTotalFrames);
}

TEST_CASE(playbackSessionCallbackSizesMatchOfflineWithBlockSize512) {
    const RenderSnapshot snapshot = makeExampleSnapshot();
    const RenderConfig config{kSampleRate, 512};
    const OfflineRenderResult offline = renderOffline(snapshot, config);
    CHECK(offline.frameCount == kTotalFrames);

    // Expected output is the offline result followed by silence up to the comparison length.
    const std::size_t comparisonFrames = kTotalFrames + 1056;
    std::vector<float> expected = offline.interleaved;
    expected.resize(comparisonFrames * 2, 0.0f);

    std::vector<float> reference;
    for (const std::size_t callbackFrames : {std::size_t{64}, std::size_t{256},
                                             std::size_t{1056}}) {
        PlaybackSession session(snapshot, config);
        session.play();
        std::vector<float> collected;
        while (collected.size() < comparisonFrames * 2) {
            const std::vector<float> one = renderOnce(session, callbackFrames);
            collected.insert(collected.end(), one.begin(), one.end());
        }
        collected.resize(comparisonFrames * 2);
        checkEquals(collected, expected, "callback " + std::to_string(callbackFrames));
        if (reference.empty()) {
            reference = collected;
        } else {
            checkEquals(collected, reference, "across callback sizes");
        }
        CHECK(session.finished());
        CHECK(!session.playing());
        CHECK(session.positionFrames() == kTotalFrames);
    }
}

TEST_CASE(playbackSessionRenderCallbackForwardsToRender) {
    const RenderSnapshot snapshot = makeExampleSnapshot();
    const OfflineRenderResult offline = renderOffline(snapshot, {kSampleRate, 512});

    PlaybackSession session(snapshot, {kSampleRate, 512});
    session.play();
    std::vector<float> buffer(256 * 2, kPoison);
    PlaybackSession::renderCallback(&session, buffer.data(), 256);
    checkEquals(buffer, sliceOf(offline.interleaved, 0, 256), "renderCallback");
    CHECK(session.playing());
    CHECK(session.positionFrames() == 256);
}

TEST_CASE(playbackSessionStopHaltsAndPlayResumesKeepingVoices) {
    const RenderSnapshot snapshot = makeExampleSnapshot();
    const OfflineRenderResult offline = renderOffline(snapshot, {kSampleRate, 512});

    PlaybackSession session(snapshot, {kSampleRate, 512});
    session.play();
    const std::vector<float> before = streamCallbacks(session, 512, 10);
    CHECK(session.playing());
    CHECK(session.positionFrames() == 5120);
    checkEquals(before, sliceOf(offline.interleaved, 0, 5120), "before stop");

    // stop() is deferred: the current state still reads playing until the next render.
    session.stop();
    CHECK(session.playing());
    const std::vector<float> stopped = renderOnce(session, 512);
    CHECK(allZero(stopped));
    CHECK(!session.playing());
    CHECK(!session.finished());
    CHECK(session.positionFrames() == 5120);

    // Repeated renders while stopped stay silent and never advance.
    const std::vector<float> stillStopped = renderOnce(session, 512);
    CHECK(allZero(stillStopped));
    CHECK(session.positionFrames() == 5120);

    // Resuming keeps the voice state at the stop position, so the samples continue the
    // offline stream sample for sample (there is no fade or re-trigger).
    session.play();
    CHECK(!session.playing());
    const std::vector<float> resumed = streamCallbacks(session, 512, 4);
    CHECK(session.playing());
    CHECK(!session.finished());
    CHECK(session.positionFrames() == 5120 + 2048);
    checkEquals(resumed, sliceOf(offline.interleaved, 5120, 2048), "resumed");
    bool audible = false;
    for (const float sample : resumed) {
        if (sample != 0.0f) audible = true;
    }
    CHECK(audible);
}

TEST_CASE(playbackSessionEmptyProjectFinishesOnPlayBoundary) {
    RenderSnapshot empty;
    empty.tempoMap = {{0, 500000}};
    empty.timeSignatures = {{0, 4, 4}};
    empty.endTick = 0;

    PlaybackSession session(empty, {kSampleRate, 512});
    CHECK(session.totalFrames() == 0);
    CHECK(session.positionFrames() == 0);

    session.play();
    CHECK(!session.finished());
    CHECK(!session.playing());
    const std::vector<float> buffer = renderOnce(session, 512);
    CHECK(allZero(buffer));
    CHECK(session.finished());
    CHECK(!session.playing());
    CHECK(session.positionFrames() == 0);

    // Playing again on an empty project finishes again immediately.
    session.play();
    const std::vector<float> again = renderOnce(session, 64);
    CHECK(allZero(again));
    CHECK(session.finished());
    CHECK(!session.playing());
    CHECK(session.positionFrames() == 0);

    // Enabled metronome does not change the empty-project outcome.
    session.setMetronomeEnabled(true);
    session.play();
    const std::vector<float> withClick = renderOnce(session, 64);
    CHECK(allZero(withClick));
    CHECK(session.finished());
    CHECK(!session.playing());
}

TEST_CASE(playbackSessionFinishedStaysSilentAndPlayRestarts) {
    RenderSnapshot snapshot;
    snapshot.tempoMap = {{0, 500000}};
    snapshot.timeSignatures = {{0, 4, 4}};
    snapshot.endTick = 960;
    snapshot.tracks = {makeTrack(kDefaultPreset)};
    snapshot.events = {noteEvent(0, RenderEventKind::NoteOn, 0, 69, 127, 1),
                       noteEvent(960, RenderEventKind::NoteOff, 0, 69, 127, 1)};
    const OfflineRenderResult offline = renderOffline(snapshot, {kSampleRate, 512});
    CHECK(offline.frameCount == 26400);

    PlaybackSession session(snapshot, {kSampleRate, 512});
    session.play();
    std::vector<float> collected;
    while (!session.finished()) {
        const std::vector<float> one = renderOnce(session, 512);
        collected.insert(collected.end(), one.begin(), one.end());
    }
    CHECK(session.finished());
    CHECK(!session.playing());
    CHECK(session.positionFrames() == offline.frameCount);
    checkEquals(sliceOf(collected, 0, offline.frameCount), offline.interleaved, "to the end");
    for (std::size_t i = offline.frameCount * 2; i < collected.size(); ++i) {
        CHECK(collected[i] == 0.0f);
    }

    // Renders after finishing stay silent and keep reporting finished.
    const std::vector<float> afterEnd = renderOnce(session, 512);
    CHECK(allZero(afterEnd));
    CHECK(session.finished());
    CHECK(!session.playing());
    CHECK(session.positionFrames() == offline.frameCount);

    // play() does not clear finished; the next render restarts from 0.
    session.play();
    CHECK(session.finished());
    CHECK(!session.playing());
    const std::vector<float> restarted = renderOnce(session, 512);
    CHECK(session.playing());
    CHECK(!session.finished());
    CHECK(session.positionFrames() == 512);
    checkEquals(restarted, sliceOf(offline.interleaved, 0, 512), "restarted");

    // play() on a session that has not finished keeps the position (no restart).
    session.play();
    const std::vector<float> continued = renderOnce(session, 512);
    CHECK(session.positionFrames() == 1024);
    checkEquals(continued, sliceOf(offline.interleaved, 512, 512), "continued");
}

TEST_CASE(playbackSessionLocateMidPlayClearsOldVoiceAndStartsAtFrame) {
    // fromScratch has only the late note; withPrior adds a note whose release tail is still
    // sounding at frame 24000. Both share last NoteOff@1920 so totalFrames match (50400).
    RenderSnapshot fromScratch;
    fromScratch.tempoMap = {{0, 500000}};
    fromScratch.timeSignatures = {{0, 4, 4}};
    fromScratch.endTick = 1920;
    fromScratch.tracks = {makeTrack(kDefaultPreset)};
    fromScratch.events = {noteEvent(1200, RenderEventKind::NoteOn, 0, 72, 100, 2),
                          noteEvent(1920, RenderEventKind::NoteOff, 0, 72, 100, 2)};
    RenderSnapshot withPrior = fromScratch;
    withPrior.events.insert(withPrior.events.begin(),
                            {noteEvent(0, RenderEventKind::NoteOn, 0, 60, 127, 1),
                             noteEvent(920, RenderEventKind::NoteOff, 0, 60, 127, 1)});
    const OfflineRenderResult offlineFromScratch = renderOffline(fromScratch, {kSampleRate, 512});
    const OfflineRenderResult offlineWithPrior = renderOffline(withPrior, {kSampleRate, 512});
    CHECK(offlineFromScratch.frameCount == kTotalFrames);
    CHECK(offlineWithPrior.frameCount == kTotalFrames);
    // Self-check: without clearing, the old tail would be audible at 24000.
    CHECK(offlineWithPrior.interleaved[24000 * 2] != offlineFromScratch.interleaved[24000 * 2]);

    PlaybackSession session(withPrior, {kSampleRate, 512});
    session.play();
    const std::vector<float> before = streamCallbacks(session, 512, 20);
    checkEquals(before, sliceOf(offlineWithPrior.interleaved, 0, 10240), "before locate");
    CHECK(session.playing());
    CHECK(session.positionFrames() == 10240);

    // The request is stored, not applied, until the next render boundary.
    session.locateFrame(24000);
    CHECK(session.positionFrames() == 10240);

    std::vector<float> after;
    while (!session.finished()) {
        const std::vector<float> one = renderOnce(session, 512);
        after.insert(after.end(), one.begin(), one.end());
    }
    CHECK(!session.playing());
    CHECK(session.positionFrames() == kTotalFrames);
    const std::size_t remaining = kTotalFrames - 24000;
    CHECK(after.size() >= remaining * 2);
    checkEquals(sliceOf(after, 0, remaining), sliceOf(offlineFromScratch.interleaved, 24000, remaining),
                "after locate");
    for (std::size_t i = remaining * 2; i < after.size(); ++i) {
        CHECK(after[i] == 0.0f);
    }
    // The slice after 24000 is not silent: the late note sounds from frame 30000.
    bool audible = false;
    for (std::size_t i = (30000 - 24000) * 2; i < remaining * 2; ++i) {
        if (after[i] != 0.0f) audible = true;
    }
    CHECK(audible);
}

TEST_CASE(playbackSessionLocateAtOrPastEndFinishesAndLocateZeroRecovers) {
    const RenderSnapshot snapshot = makeExampleSnapshot();
    const OfflineRenderResult offline = renderOffline(snapshot, {kSampleRate, 512});
    CHECK(offline.frameCount == kTotalFrames);

    // locateFrame(totalFrames) -> next render finishes with silence.
    PlaybackSession session(snapshot, {kSampleRate, 512});
    session.play();
    (void)renderOnce(session, 512);
    session.locateFrame(kTotalFrames);
    const std::vector<float> endBuffer = renderOnce(session, 512);
    CHECK(allZero(endBuffer));
    CHECK(session.finished());
    CHECK(!session.playing());
    CHECK(session.positionFrames() == kTotalFrames);

    // locateFrame(0) clears finished on the next boundary without starting playback.
    session.locateFrame(0);
    const std::vector<float> zeroBuffer = renderOnce(session, 512);
    CHECK(allZero(zeroBuffer));
    CHECK(!session.finished());
    CHECK(!session.playing());
    CHECK(session.positionFrames() == 0);
    session.play();
    const std::vector<float> replay = renderOnce(session, 512);
    CHECK(session.playing());
    CHECK(!session.finished());
    CHECK(session.positionFrames() == 512);
    checkEquals(replay, sliceOf(offline.interleaved, 0, 512), "locate 0 replay");

    // locateFrame past totalFrames clamps to totalFrames and finishes.
    PlaybackSession past(snapshot, {kSampleRate, 512});
    past.play();
    (void)renderOnce(past, 512);
    past.locateFrame(kTotalFrames + 5000);
    const std::vector<float> pastBuffer = renderOnce(past, 512);
    CHECK(allZero(pastBuffer));
    CHECK(past.finished());
    CHECK(!past.playing());
    CHECK(past.positionFrames() == kTotalFrames);

    // locateFrame(0) while playing jumps to the start and keeps playing.
    PlaybackSession back(snapshot, {kSampleRate, 512});
    back.play();
    (void)streamCallbacks(back, 512, 5);
    back.locateFrame(0);
    const std::vector<float> fromZero = renderOnce(back, 512);
    CHECK(back.playing());
    CHECK(!back.finished());
    CHECK(back.positionFrames() == 512);
    checkEquals(fromZero, sliceOf(offline.interleaved, 0, 512), "locate 0 while playing");
}

TEST_CASE(playbackSessionLocateUsesLastRequestAndWorksWhenStopped) {
    // The note starts at tick 80 (frame 2000) so a locate to 2000 triggers it at the
    // locate frame and the output equals the offline slice from 2000 (no chase needed).
    RenderSnapshot snapshot;
    snapshot.tempoMap = {{0, 500000}};
    snapshot.timeSignatures = {{0, 4, 4}};
    snapshot.endTick = 960;
    snapshot.tracks = {makeTrack(kFlatPreset)};
    snapshot.events = {noteEvent(80, RenderEventKind::NoteOn, 0, 69, 127, 1),
                       noteEvent(960, RenderEventKind::NoteOff, 0, 69, 127, 1)};
    const OfflineRenderResult offline = renderOffline(snapshot, {kSampleRate, 512});
    CHECK(offline.frameCount == 24000);

    PlaybackSession session(snapshot, {kSampleRate, 512});
    session.play();
    (void)renderOnce(session, 512);
    // Two consecutive requests before the boundary: only the last one (2000) takes effect.
    session.locateFrame(1000);
    session.locateFrame(2000);
    const std::vector<float> located = renderOnce(session, 512);
    CHECK(session.playing());
    CHECK(session.positionFrames() == 2512);
    checkEquals(located, sliceOf(offline.interleaved, 2000, 512), "last locate wins");

    // A locate request in the stopped state moves the position without starting playback.
    session.stop();
    const std::vector<float> stopped = renderOnce(session, 512);
    CHECK(allZero(stopped));
    CHECK(!session.playing());
    session.locateFrame(2000);
    const std::vector<float> stillStopped = renderOnce(session, 512);
    CHECK(allZero(stillStopped));
    CHECK(!session.playing());
    CHECK(!session.finished());
    CHECK(session.positionFrames() == 2000);

    session.play();
    const std::vector<float> resumed = renderOnce(session, 512);
    CHECK(session.playing());
    CHECK(session.positionFrames() == 2512);
    checkEquals(resumed, sliceOf(offline.interleaved, 2000, 512), "resume after stopped locate");
}

TEST_CASE(playbackSessionLocateFrameNoLocateSentinelIsRemapped) {
    CHECK(kNoLocate == std::numeric_limits<std::uint64_t>::max());
    const RenderSnapshot snapshot = makeExampleSnapshot();

    // Without any locateFrame the sentinel means "no request": playback advances normally.
    {
        PlaybackSession session(snapshot, {kSampleRate, 512});
        session.play();
        (void)renderOnce(session, 512);
        CHECK(session.playing());
        CHECK(!session.finished());
        CHECK(session.positionFrames() == 512);
    }

    // locateFrame(kNoLocate) must not store the sentinel itself, or the request would be
    // silently treated as "no request". It stores kNoLocate - 1 instead, which the block
    // boundary clamps to totalFrames and applies as a locate to the end.
    {
        PlaybackSession session(snapshot, {kSampleRate, 512});
        session.play();
        (void)renderOnce(session, 512);
        session.locateFrame(kNoLocate);
        const std::vector<float> buffer = renderOnce(session, 512);
        CHECK(allZero(buffer));
        CHECK(session.finished());
        CHECK(!session.playing());
        CHECK(session.positionFrames() == kTotalFrames);
    }
}

TEST_CASE(playbackSessionMetronomeOffMatchesOfflineAndOnAddsClicks) {
    CHECK(clickFramesFor(kSampleRate) == 960);
    const RenderSnapshot snapshot = makeExampleSnapshot();
    const RenderConfig config{kSampleRate, 512};
    const OfflineRenderResult offline = renderOffline(snapshot, config);
    CHECK(offline.frameCount == kTotalFrames);

    // Default off: no click is mixed, stream equals the offline render.
    {
        PlaybackSession session(snapshot, config);
        CHECK(!session.metronomeEnabled());
        session.play();
        const std::vector<float> streamed = streamCallbacks(session, 1056, 48);
        checkEquals(sliceOf(streamed, 0, kTotalFrames), offline.interleaved, "metronome off");
        CHECK(allZero(sliceOf(streamed, kTotalFrames, 288)));
    }

    // Metronome on from the start: strong click at frame 0, weak click at frame 24000, and
    // nothing else; totalFrames and the offline render are unaffected.
    {
        PlaybackSession session(snapshot, config);
        session.setMetronomeEnabled(true);
        CHECK(session.metronomeEnabled());
        CHECK(session.totalFrames() == kTotalFrames);
        const OfflineRenderResult again = renderOffline(snapshot, config);
        checkEquals(again.interleaved, offline.interleaved, "offline unaffected");

        session.play();
        const std::vector<float> streamed = streamCallbacks(session, 1056, 48);
        const std::vector<float> valid = sliceOf(streamed, 0, kTotalFrames);
        const std::vector<float> music = offline.interleaved;
        checkClickDiff(valid, music, 0, &exampleClickAt, "metronome on");
        CHECK(allZero(sliceOf(streamed, kTotalFrames, 288)));

        // The click is really there at frame 1 (strong) and frame 24001 (weak), and absent
        // after the 960-frame click length.
        CHECK(std::fabs(valid[1 * 2] - music[1 * 2]) > 0.0f);
        CHECK(std::fabs(valid[24001 * 2] - music[24001 * 2]) > 0.0f);
        CHECK(valid[960 * 2] == music[960 * 2]);
        CHECK(valid[24960 * 2] == music[24960 * 2]);
        CHECK(session.finished());
        CHECK(!session.playing());
        CHECK(session.positionFrames() == kTotalFrames);
    }
}

TEST_CASE(playbackSessionMetronomeEnableMidPlayAlignsCursor) {
    const RenderSnapshot snapshot = makeExampleSnapshot();
    const OfflineRenderResult offline = renderOffline(snapshot, {kSampleRate, 512});

    PlaybackSession session(snapshot, {kSampleRate, 512});
    session.play();
    // 10240 frames with the metronome off.
    const std::vector<float> before = streamCallbacks(session, 512, 20);
    checkEquals(before, sliceOf(offline.interleaved, 0, 10240), "before enabling");
    CHECK(session.positionFrames() == 10240);

    // Enabling realigns the cursor to the current position at the next boundary: the beat
    // at frame 0 is skipped, only the weak beat at 24000 sounds.
    session.setMetronomeEnabled(true);
    CHECK(session.metronomeEnabled());
    const std::vector<float> after = streamCallbacks(session, 512, 30);  // frames 10240..25600
    const std::vector<float> music = sliceOf(offline.interleaved, 10240, 15360);
    for (std::size_t i = 0; i < 15360; ++i) {
        const std::uint64_t frame = 10240 + i;
        double expectedClick = 0.0;
        if (frame >= 24000 && frame - 24000 < clickFramesFor(kSampleRate)) {
            expectedClick = expectedClickSample(static_cast<std::size_t>(frame - 24000), kClickWeakHz,
                                                kSampleRate);
        }
        checkClose(after[i * 2], static_cast<double>(music[i * 2]) + expectedClick, 1e-6,
                   "mid-play enable");
        checkClose(after[i * 2 + 1], static_cast<double>(music[i * 2 + 1]) + expectedClick, 1e-6,
                   "mid-play enable");
    }
    CHECK(after[0] == music[0]);
    CHECK(after[(24000 - 10240) * 2] == music[(24000 - 10240) * 2]);
    CHECK(std::fabs(after[(24001 - 10240) * 2] - music[(24001 - 10240) * 2]) > 0.0f);
}

TEST_CASE(playbackSessionStopClearsRingingClickAndDisableStopsMixing) {
    const RenderSnapshot snapshot = makeExampleSnapshot();
    const OfflineRenderResult offline = renderOffline(snapshot, {kSampleRate, 512});

    // stop() clears a click that is currently sounding; resuming before the next beat
    // contains music only.
    {
        PlaybackSession session(snapshot, {kSampleRate, 512});
        session.setMetronomeEnabled(true);
        session.play();
        const std::vector<float> first = renderOnce(session, 256);
        checkClose(first[1 * 2] - offline.interleaved[1 * 2],
                   expectedClickSample(1, kClickStrongHz, kSampleRate), 1e-6, "click at 0");
        CHECK(session.positionFrames() == 256);

        session.stop();
        const std::vector<float> stopped = renderOnce(session, 512);
        CHECK(allZero(stopped));
        CHECK(!session.playing());
        CHECK(session.positionFrames() == 256);

        session.play();
        const std::vector<float> resumed = renderOnce(session, 512);
        CHECK(session.playing());
        CHECK(session.positionFrames() == 768);
        // Frames 256..767 would still carry the tail of the frame-0 click if stop() had not
        // reset the metronome; the resumed buffer must be pure music.
        checkEquals(resumed, sliceOf(offline.interleaved, 256, 512), "resume after stop");
        CHECK(std::fabs(offline.interleaved[300 * 2] - offline.interleaved[300 * 2 + 1]) < 1e-9);
    }

    // Disabling the metronome immediately stops mixing, even while a click is still ringing.
    {
        PlaybackSession session(snapshot, {kSampleRate, 512});
        session.setMetronomeEnabled(true);
        session.play();
        const std::vector<float> withClick = renderOnce(session, 512);
        CHECK(std::fabs(withClick[1 * 2] - offline.interleaved[1 * 2]) > 0.0f);

        session.setMetronomeEnabled(false);
        CHECK(!session.metronomeEnabled());
        const std::vector<float> afterDisable = streamCallbacks(session, 512, 2);
        CHECK(session.positionFrames() == 512 + 1024);
        checkEquals(afterDisable, sliceOf(offline.interleaved, 512, 1024), "after disable");
    }
}

TEST_CASE(playbackSessionConstructorRejectsInvalidInputsAndOwnsPrograms) {
    const RenderSnapshot valid = makeExampleSnapshot();

    CHECK(throwsInvalidArgument([&] { (void)PlaybackSession(valid, {0, 512}); }));
    CHECK(throwsInvalidArgument([&] { (void)PlaybackSession(valid, {-48000, 512}); }));
    CHECK(throwsInvalidArgument([&] { (void)PlaybackSession(valid, {48000, 0}); }));
    CHECK(throwsInvalidArgument([&] { (void)PlaybackSession(valid, {48000, -8}); }));

    RenderSnapshot badTempo = valid;
    badTempo.tempoMap = {{480, 500000}};
    CHECK(throwsInvalidArgument([&] { (void)PlaybackSession(badTempo, {48000, 512}); }));

    RenderSnapshot badTempoValue = valid;
    badTempoValue.tempoMap = {{0, 0}};
    CHECK(throwsInvalidArgument([&] { (void)PlaybackSession(badTempoValue, {48000, 512}); }));

    RenderSnapshot badNumerator = valid;
    badNumerator.timeSignatures = {{0, 0, 4}};
    CHECK(throwsInvalidArgument([&] { (void)PlaybackSession(badNumerator, {48000, 512}); }));

    RenderSnapshot badDenominator = valid;
    badDenominator.timeSignatures = {{0, 4, 0}};
    CHECK(throwsInvalidArgument([&] { (void)PlaybackSession(badDenominator, {48000, 512}); }));

    RenderSnapshot badTrack = valid;
    badTrack.events[0].trackIndex = 3;
    CHECK(throwsInvalidArgument([&] { (void)PlaybackSession(badTrack, {48000, 512}); }));

    // Sessions are independent and the destructor releases every program, including one
    // still mid-playback.
    PlaybackSession first(valid, {kSampleRate, 512});
    first.play();
    (void)renderOnce(first, 512);
    CHECK(first.positionFrames() == 512);
    {
        PlaybackSession second(valid, {kSampleRate, 512});
        CHECK(second.positionFrames() == 0);
        CHECK(!second.finished());
        second.setMetronomeEnabled(true);
        second.play();
        (void)renderOnce(second, 256);
        CHECK(second.positionFrames() == 256);
    }
    CHECK(first.positionFrames() == 512);
    CHECK(first.playing());
}
