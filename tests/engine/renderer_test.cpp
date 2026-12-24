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
#include <cstring>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using namespace daw::core;
using namespace daw::engine;
using namespace daw::test;

namespace {

constexpr double kPi = 3.14159265358979323846;
// Constant 1.0 envelope with no release tail; keeps expectations simple where the
// envelope itself is not under test.
const SynthPreset kFlatPreset{Waveform::Sine, 0.0, 0.0, 1.0, 0.0, 0.0};

template <typename Fn>
bool throwsInvalidArgument(Fn&& fn) {
    try {
        fn();
    } catch (const std::invalid_argument&) {
        return true;
    }
    return false;
}

void checkClose(double actual, double expected, double tolerance) {
    if (!(std::fabs(actual - expected) <= tolerance)) {
        throw Failure("expected " + std::to_string(expected) + ", got " +
                      std::to_string(actual) + " (tolerance " + std::to_string(tolerance) + ")");
    }
}

Project makeExampleProject() {
    Project project;
    project.tempoMap = {{0, 500000}};
    project.timeSignatures = {{0, 4, 4}};
    Track track;
    track.id = "t1";
    track.name = "Track";
    Clip clip;
    clip.id = "c2";
    clip.startTick = 0;
    clip.lengthTicks = 960;
    clip.notes = {Note{"n3", 60, 100, 0, 0, 480}};
    track.clips = {clip};
    project.tracks = {track};
    return project;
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

RenderSnapshot makeSnapshot(std::vector<RenderEvent> events,
                            std::vector<RenderTrack> tracks = {RenderTrack{}}) {
    RenderSnapshot snapshot;
    snapshot.tempoMap = {{0, 500000}};
    snapshot.tracks = std::move(tracks);
    snapshot.events = std::move(events);
    return snapshot;
}

RenderSnapshot flatSnapshot(std::vector<RenderEvent> events, SynthPreset preset = kFlatPreset) {
    RenderTrack track;
    track.preset = preset;
    return makeSnapshot(std::move(events), {track});
}

double phaseIncrement(int pitch, int sampleRate) {
    return 2.0 * kPi * 440.0 * std::exp2(static_cast<double>(pitch - 69) / 12.0) /
           static_cast<double>(sampleRate);
}

double expectedSine(std::size_t frame, int pitch, double amplitude, int sampleRate = 48000) {
    return std::sin(static_cast<double>(frame) * phaseIncrement(pitch, sampleRate)) * amplitude;
}

double leftAt(const OfflineRenderResult& result, std::size_t frame) {
    return static_cast<double>(result.interleaved[frame * 2]);
}

void checkStereoUnity(const OfflineRenderResult& result) {
    CHECK(result.interleaved.size() == result.frameCount * 2);
    for (std::size_t frame = 0; frame < result.frameCount; ++frame) {
        CHECK(result.interleaved[frame * 2] == result.interleaved[frame * 2 + 1]);
    }
}

// Envelope of the default preset (240/3840/2400 samples, sustain 0.7) for a note struck at
// frame 0 and released at frame 12000 (docs/data-models.md 9.6).
double exampleEnvelope(std::size_t frame) {
    if (frame < 240) return static_cast<double>(frame) / 240.0;
    if (frame < 4080) return 1.0 - 0.3 * static_cast<double>(frame - 240) / 3840.0;
    if (frame < 12000) return 0.7;
    return 0.7 * (2400.0 - static_cast<double>(frame - 12000)) / 2400.0;
}

Project makeNoteProject(int noteCount) {
    Project project;
    project.tempoMap = {{0, 500000}};
    project.timeSignatures = {{0, 4, 4}};
    Track track;
    track.id = "t1";
    track.name = "Track";
    Clip clip;
    clip.id = "c1";
    clip.startTick = 0;
    clip.lengthTicks = 480;
    for (int i = 0; i < noteCount; ++i) {
        clip.notes.push_back(
            Note{"n" + std::to_string(i), 40 + i, 100, 0, 0, 480});
    }
    track.clips = {clip};
    project.tracks = {track};
    return project;
}

}  // namespace

TEST_CASE(rendererWorkedExampleMatchesSpecNumbers) {
    const RenderSnapshot snapshot = buildRenderSnapshot(makeExampleProject());
    Renderer renderer(snapshot);
    renderer.prepare({48000, 512});
    CHECK(renderer.totalFrames() == 14400);
    CHECK(renderer.ignoredNoteOns() == 0);

    const OfflineRenderResult result = renderOffline(snapshot, {48000, 512});
    CHECK(result.sampleRate == 48000);
    CHECK(result.channels == 2);
    CHECK(result.frameCount == 14400);
    CHECK(result.interleaved.size() == 28800);
    checkStereoUnity(result);

    const double amplitude = 100.0 / 127.0 * 0.1;
    CHECK(leftAt(result, 0) == 0.0);

    // Envelope endpoints (docs/data-models.md 9.6) checked through output samples.
    checkClose(leftAt(result, 239), expectedSine(239, 60, amplitude) * (239.0 / 240.0), 1e-7);
    checkClose(leftAt(result, 240), expectedSine(240, 60, amplitude) * 1.0, 1e-7);
    checkClose(leftAt(result, 4079),
               expectedSine(4079, 60, amplitude) * (1.0 - 0.3 * 3839.0 / 3840.0), 1e-7);
    checkClose(leftAt(result, 4080), expectedSine(4080, 60, amplitude) * 0.7, 1e-7);
    checkClose(leftAt(result, 11999), expectedSine(11999, 60, amplitude) * 0.7, 1e-7);
    checkClose(leftAt(result, 12000), expectedSine(12000, 60, amplitude) * 0.7, 1e-7);
    checkClose(leftAt(result, 14399), expectedSine(14399, 60, amplitude) * (0.7 / 2400.0), 1e-7);

    for (std::size_t frame = 0; frame < result.frameCount; ++frame) {
        const double expected = expectedSine(frame, 60, amplitude) * exampleEnvelope(frame);
        checkClose(leftAt(result, frame), expected, 1e-7);
    }
}

TEST_CASE(rendererMultiTempoMatchesTempoMap) {
    RenderSnapshot snapshot = flatSnapshot({
        noteEvent(0, RenderEventKind::NoteOn, 0, 60, 127, 1),
        noteEvent(480, RenderEventKind::NoteOff, 0, 60, 127, 1),
        noteEvent(480, RenderEventKind::NoteOn, 0, 69, 127, 2),
        noteEvent(600, RenderEventKind::NoteOff, 0, 69, 127, 2),
    });
    snapshot.tempoMap = {{0, 500000}, {480, 250000}};
    const TempoMap tempo(snapshot.tempoMap);
    CHECK(tempo.framesForTick(480, 48000) == 12000);
    CHECK(tempo.framesForTick(600, 48000) == 13500);

    Renderer renderer(snapshot);
    renderer.prepare({48000, 512});
    CHECK(renderer.totalFrames() == tempo.framesForTick(600, 48000));

    const OfflineRenderResult result = renderOffline(snapshot, {48000, 512});
    CHECK(result.frameCount == 13500);
    checkStereoUnity(result);

    checkClose(leftAt(result, 0), 0.0, 1e-9);
    for (std::size_t frame = 1; frame < 12000; ++frame) {
        checkClose(leftAt(result, frame), expectedSine(frame, 60, 0.1), 1e-7);
    }
    // NoteOff of the first note frees it before the second NoteOn at the same tick; the
    // new voice starts at phase 0, so sample 12000 is silent.
    CHECK(leftAt(result, 12000) == 0.0);
    for (std::size_t frame = 12001; frame < 13500; ++frame) {
        checkClose(leftAt(result, frame),
                   expectedSine(frame - 12000, 69, 0.1), 1e-7);
    }
}

TEST_CASE(rendererMultiTempoEndToEndFromProject) {
    Project project = makeExampleProject();
    project.tempoMap = {{0, 500000}, {480, 250000}};
    project.tracks[0].clips[0].lengthTicks = 960;
    project.tracks[0].clips[0].notes = {Note{"n1", 60, 100, 0, 720, 240}};
    const RenderSnapshot snapshot = buildRenderSnapshot(project);
    const TempoMap tempo(snapshot.tempoMap);
    const std::size_t onset = tempo.framesForTick(720, 48000);
    const std::size_t off = tempo.framesForTick(960, 48000);
    CHECK(onset == 15000);
    CHECK(off == 18000);

    Renderer renderer(snapshot);
    renderer.prepare({48000, 512});
    CHECK(renderer.totalFrames() == off + 2400);
    CHECK(renderer.totalFrames() == 20400);

    const OfflineRenderResult result = renderOffline(snapshot, {48000, 512});
    CHECK(result.frameCount == 20400);
    for (std::size_t frame = 0; frame < onset; ++frame) {
        CHECK(leftAt(result, frame) == 0.0);
    }
    CHECK(leftAt(result, onset) == 0.0);
    const double amplitude = 100.0 / 127.0 * 0.1;
    for (std::size_t frame = onset; frame < result.frameCount; ++frame) {
        const std::size_t local = frame - onset;
        // The 3000-sample note is cut during decay, so release starts at the decay value
        // for local == 3000 instead of at sustain 0.7.
        const double releaseStart = 1.0 - 0.3 * static_cast<double>(3000 - 240) / 3840.0;
        double envelope;
        if (local < 240) {
            envelope = static_cast<double>(local) / 240.0;
        } else if (local < 3000) {
            envelope = 1.0 - 0.3 * static_cast<double>(local - 240) / 3840.0;
        } else {
            envelope = releaseStart * (2400.0 - static_cast<double>(local - 3000)) / 2400.0;
        }
        checkClose(leftAt(result, frame),
                   expectedSine(local, 60, amplitude) * envelope, 1e-7);
    }
}

TEST_CASE(rendererBlockSizeIndependentAndDeterministic) {
    const RenderSnapshot snapshot = buildRenderSnapshot(makeExampleProject());
    const OfflineRenderResult r32 = renderOffline(snapshot, {48000, 32});
    const OfflineRenderResult r64 = renderOffline(snapshot, {48000, 64});
    const OfflineRenderResult r512 = renderOffline(snapshot, {48000, 512});
    const OfflineRenderResult r1000 = renderOffline(snapshot, {48000, 1000});
    const OfflineRenderResult rDefault = renderOffline(snapshot, RenderConfig{});
    CHECK(r32.interleaved.size() == 28800);
    CHECK(r512.interleaved.size() == 28800);
    CHECK(r32.interleaved == r64.interleaved);
    CHECK(r32.interleaved == r512.interleaved);
    CHECK(r32.interleaved == r1000.interleaved);
    CHECK(rDefault.interleaved == r512.interleaved);
    CHECK(rDefault.sampleRate == 48000);
    CHECK(rDefault.frameCount == 14400);

    const OfflineRenderResult again = renderOffline(snapshot, {48000, 512});
    CHECK(again.interleaved.size() == r512.interleaved.size());
    CHECK(std::memcmp(again.interleaved.data(), r512.interleaved.data(),
                      r512.interleaved.size() * sizeof(float)) == 0);

    // Events given out of order in the snapshot are sorted by sample in prepare().
    RenderSnapshot reversed = snapshot;
    reversed.events = {snapshot.events[1], snapshot.events[0]};
    const OfflineRenderResult fromReversed = renderOffline(reversed, {48000, 512});
    CHECK(fromReversed.interleaved == r512.interleaved);

    // Block-size independence also holds with a tempo change mid-render.
    RenderSnapshot multi = flatSnapshot({
        noteEvent(0, RenderEventKind::NoteOn, 0, 60, 127, 1),
        noteEvent(480, RenderEventKind::NoteOff, 0, 60, 127, 1),
        noteEvent(480, RenderEventKind::NoteOn, 0, 69, 127, 2),
        noteEvent(600, RenderEventKind::NoteOff, 0, 69, 127, 2),
    });
    multi.tempoMap = {{0, 500000}, {480, 250000}};
    const OfflineRenderResult multi32 = renderOffline(multi, {48000, 32});
    const OfflineRenderResult multi512 = renderOffline(multi, {48000, 512});
    CHECK(multi32.interleaved == multi512.interleaved);
}

TEST_CASE(rendererRenderBlockCountsAndReset) {
    const RenderSnapshot snapshot = buildRenderSnapshot(makeExampleProject());
    Renderer renderer(snapshot);
    renderer.prepare({48000, 512});
    CHECK(renderer.totalFrames() == 14400);

    std::vector<float> buffer(2048, 7.0f);
    CHECK(renderer.renderBlock(std::span<float>(buffer), 0) == 0);
    CHECK(renderer.renderBlock(std::span<float>(buffer.data(), 2000), 1000) == 512);
    CHECK(renderer.renderBlock(std::span<float>(buffer), 100) == 100);

    std::size_t total = 612;
    std::size_t last = 0;
    while (true) {
        const std::size_t produced = renderer.renderBlock(std::span<float>(buffer), 512);
        if (produced == 0) break;
        CHECK(produced <= 512);
        total += produced;
        last = produced;
    }
    CHECK(total == 14400);
    CHECK(last == 476);
    CHECK(renderer.renderBlock(std::span<float>(), 512) == 0);
    CHECK(renderer.renderBlock(std::span<float>(buffer), 10) == 0);

    // prepare() resets cursor, voices and totalFrames so the same renderer can run again.
    const OfflineRenderResult expected = renderOffline(snapshot, {48000, 512});
    renderer.prepare({48000, 512});
    CHECK(renderer.totalFrames() == 14400);
    std::vector<float> rendered(expected.interleaved.size(), 0.0f);
    std::size_t written = 0;
    while (written < rendered.size() / 2) {
        const std::size_t produced = renderer.renderBlock(
            std::span<float>(rendered.data() + written * 2, rendered.size() - written * 2), 512);
        CHECK(produced > 0);
        written += produced;
    }
    CHECK(written == 14400);
    CHECK(rendered == expected.interleaved);
}

TEST_CASE(rendererEmptySnapshotProducesNoFrames) {
    RenderSnapshot empty;
    empty.tempoMap = {{0, 500000}};
    Renderer renderer(empty);
    renderer.prepare({48000, 512});
    CHECK(renderer.totalFrames() == 0);
    CHECK(renderer.ignoredNoteOns() == 0);
    float scratch[4] = {};
    CHECK(renderer.renderBlock(std::span<float>(scratch), 2) == 0);

    const OfflineRenderResult result = renderOffline(empty, {48000, 512});
    CHECK(result.sampleRate == 48000);
    CHECK(result.channels == 2);
    CHECK(result.frameCount == 0);
    CHECK(result.interleaved.empty());

    // Zero-duration and zero-velocity notes never reach the snapshot, so rendering yields
    // no frames at all.
    Project project = makeExampleProject();
    project.tracks[0].clips[0].notes = {
        Note{"n1", 60, 100, 0, 0, 0},
        Note{"n2", 62, 0, 0, 0, 480},
    };
    const RenderSnapshot filtered = buildRenderSnapshot(project);
    CHECK(filtered.events.empty());
    const OfflineRenderResult filteredResult = renderOffline(filtered, {48000, 512});
    CHECK(filteredResult.frameCount == 0);
    CHECK(filteredResult.interleaved.empty());

    // A snapshot with NoteOn events but no NoteOff has no duration (9.7 item 2).
    const RenderSnapshot noOff =
        flatSnapshot({noteEvent(0, RenderEventKind::NoteOn, 0, 60, 100, 1)});
    Renderer noOffRenderer(noOff);
    noOffRenderer.prepare({48000, 512});
    CHECK(noOffRenderer.totalFrames() == 0);
    const OfflineRenderResult noOffResult = renderOffline(noOff, {48000, 512});
    CHECK(noOffResult.frameCount == 0);
    CHECK(noOffResult.interleaved.empty());
}

TEST_CASE(rendererOverlappingSamePitchPairedByNoteInstance) {
    // Voice 1 starts first but ends last; a FIFO pairing by pitch would release it at the
    // wrong NoteOff.
    const RenderSnapshot snapshot = flatSnapshot({
        noteEvent(0, RenderEventKind::NoteOn, 0, 60, 127, 1),
        noteEvent(240, RenderEventKind::NoteOn, 0, 60, 64, 2),
        noteEvent(480, RenderEventKind::NoteOff, 0, 60, 64, 2),
        noteEvent(720, RenderEventKind::NoteOff, 0, 60, 127, 1),
    });
    Renderer renderer(snapshot);
    renderer.prepare({48000, 512});
    CHECK(renderer.totalFrames() == 18000);

    const OfflineRenderResult result = renderOffline(snapshot, {48000, 512});
    CHECK(result.frameCount == 18000);
    checkStereoUnity(result);
    const double amp1 = 127.0 / 127.0 * 0.1;
    const double amp2 = 64.0 / 127.0 * 0.1;
    for (std::size_t frame = 0; frame < result.frameCount; ++frame) {
        double expected = 0.0;
        if (frame < 18000) {
            expected += expectedSine(frame, 60, amp1);
        }
        if (frame >= 6000 && frame < 12000) {
            expected += expectedSine(frame - 6000, 60, amp2);
        }
        checkClose(leftAt(result, frame), expected, 1e-7);
    }
    checkClose(leftAt(result, 10000),
               expectedSine(10000, 60, amp1) + expectedSine(4000, 60, amp2), 1e-7);
    checkClose(leftAt(result, 12100), expectedSine(12100, 60, amp1), 1e-7);
    CHECK(std::fabs(leftAt(result, 12100) - expectedSine(6100, 60, amp2)) > 1e-3);
}

TEST_CASE(rendererVoicePoolFullIgnoresNewNotes) {
    const RenderSnapshot snapshot64 = buildRenderSnapshot(makeNoteProject(64));
    const RenderSnapshot snapshot65 = buildRenderSnapshot(makeNoteProject(65));
    CHECK(snapshot64.events.size() == 128);
    CHECK(snapshot65.events.size() == 130);

    Renderer renderer(snapshot65);
    renderer.prepare({48000, 512});
    CHECK(renderer.ignoredNoteOns() == 0);
    CHECK(renderer.totalFrames() == 14400);
    std::vector<float> block(1024);
    CHECK(renderer.renderBlock(std::span<float>(block), 512) == 512);
    CHECK(renderer.ignoredNoteOns() == 1);

    // The ignored 65th note must not disturb the 64 voices that already sound.
    const OfflineRenderResult full = renderOffline(snapshot65, {48000, 512});
    const OfflineRenderResult trimmed = renderOffline(snapshot64, {48000, 512});
    CHECK(full.frameCount == 14400);
    CHECK(trimmed.frameCount == 14400);
    CHECK(full.interleaved == trimmed.interleaved);
    double peak = 0.0;
    for (const float sample : full.interleaved) {
        peak = std::max(peak, static_cast<double>(std::fabs(sample)));
    }
    CHECK(peak > 0.01);

    // prepare() clears the ignored counter.
    renderer.prepare({48000, 512});
    CHECK(renderer.ignoredNoteOns() == 0);
    CHECK(renderer.renderBlock(std::span<float>(block), 512) == 512);
    CHECK(renderer.ignoredNoteOns() == 1);
}

TEST_CASE(rendererZeroReleaseFreesVoiceImmediately) {
    // 64 voices all released at sample 6000 with releaseSamples == 0; the 65th NoteOn at
    // the same sample must find a free slot because NoteOff is processed first.
    std::vector<RenderEvent> events;
    for (int i = 0; i < 64; ++i) {
        events.push_back(noteEvent(0, RenderEventKind::NoteOn, 0, 40 + i, 100,
                                   static_cast<std::uint32_t>(i + 1)));
    }
    for (int i = 0; i < 64; ++i) {
        events.push_back(noteEvent(240, RenderEventKind::NoteOff, 0, 40 + i, 100,
                                   static_cast<std::uint32_t>(i + 1)));
    }
    events.push_back(noteEvent(240, RenderEventKind::NoteOn, 0, 104, 100, 65));
    events.push_back(noteEvent(480, RenderEventKind::NoteOff, 0, 104, 100, 65));
    const RenderSnapshot snapshot = flatSnapshot(std::move(events));

    Renderer renderer(snapshot);
    renderer.prepare({48000, 512});
    CHECK(renderer.totalFrames() == 12000);
    const OfflineRenderResult result = renderOffline(snapshot, {48000, 512});
    CHECK(result.frameCount == 12000);
    checkStereoUnity(result);

    // Drive the same renderer through the NoteOn at sample 6000: the released voices must
    // have been returned so the counter stays at zero.
    std::vector<float> block(1024);
    while (renderer.renderBlock(std::span<float>(block), 512) > 0) {
    }
    CHECK(renderer.ignoredNoteOns() == 0);

    const double amplitude = 100.0 / 127.0 * 0.1;
    // The new note starts at phase 0 on sample 6000; older voices are gone.
    CHECK(leftAt(result, 6000) == 0.0);
    for (std::size_t frame = 6001; frame < 12000; ++frame) {
        checkClose(leftAt(result, frame),
                   expectedSine(frame - 6000, 104, amplitude), 1e-7);
    }

    // Single note with releaseSamples == 0: the NoteOff sample is the end, not rendered.
    const RenderSnapshot single = flatSnapshot({
        noteEvent(0, RenderEventKind::NoteOn, 0, 60, 127, 1),
        noteEvent(480, RenderEventKind::NoteOff, 0, 60, 127, 1),
    });
    const OfflineRenderResult singleResult = renderOffline(single, {48000, 512});
    CHECK(singleResult.frameCount == 12000);
    checkClose(leftAt(singleResult, 11999), expectedSine(11999, 60, 0.1), 1e-7);
}

TEST_CASE(rendererFrequencyA4AndC4) {
    const auto measureFrequency = [](int pitch) {
        const RenderSnapshot snapshot = flatSnapshot({
            noteEvent(0, RenderEventKind::NoteOn, 0, pitch, 127, 1),
            noteEvent(3840, RenderEventKind::NoteOff, 0, pitch, 127, 1),
        });
        const OfflineRenderResult result = renderOffline(snapshot, {48000, 512});
        CHECK(result.frameCount == 96000);
        int lastSign = 0;
        std::size_t flips = 0;
        for (std::size_t frame = 0; frame < result.frameCount; ++frame) {
            const float sample = result.interleaved[frame * 2];
            const int sign = sample > 0.0f ? 1 : (sample < 0.0f ? -1 : 0);
            if (sign == 0) continue;
            if (lastSign != 0 && sign != lastSign) ++flips;
            lastSign = sign;
        }
        return static_cast<double>(flips) * 48000.0 /
               (2.0 * static_cast<double>(result.frameCount - 1));
    };

    const double a4 = measureFrequency(69);
    const double c4 = measureFrequency(60);
    checkClose(a4, 440.0, 440.0 * 0.005);
    checkClose(c4, 261.63, 261.63 * 0.005);
    checkClose(c4, 440.0 * std::exp2(-9.0 / 12.0), 440.0 * std::exp2(-9.0 / 12.0) * 0.005);
}

TEST_CASE(rendererLowPassFilterActiveAndBypass) {
    const auto makeFilteredNote = [](double cutoffHz) {
        SynthPreset preset{Waveform::Sine, 0.0, 0.0, 1.0, 0.0, cutoffHz};
        return flatSnapshot({
            noteEvent(0, RenderEventKind::NoteOn, 0, 69, 127, 1),
            noteEvent(480, RenderEventKind::NoteOff, 0, 69, 127, 1),
        }, preset);
    };
    const double amplitude = 127.0 / 127.0 * 0.1;
    const double inc = phaseIncrement(69, 48000);

    const OfflineRenderResult unfiltered = renderOffline(makeFilteredNote(0.0), {48000, 512});
    CHECK(unfiltered.frameCount == 12000);

    const OfflineRenderResult filtered = renderOffline(makeFilteredNote(1000.0), {48000, 512});
    CHECK(filtered.frameCount == 12000);
    const double alpha = 1.0 - std::exp(-2.0 * kPi * 1000.0 / 48000.0);
    double state = 0.0;
    for (std::size_t frame = 0; frame < filtered.frameCount; ++frame) {
        const double x = std::sin(static_cast<double>(frame) * inc) * amplitude;
        state += alpha * (x - state);
        checkClose(leftAt(filtered, frame), state, 1e-8);
    }
    checkClose(leftAt(filtered, 1), alpha * std::sin(inc) * amplitude, 1e-8);
    CHECK(std::fabs(leftAt(filtered, 1) - leftAt(unfiltered, 1)) > 1e-4);

    // cutoffHz == 0 bypasses the filter and matches the plain sine exactly.
    CHECK(unfiltered.interleaved ==
          renderOffline(makeFilteredNote(0.0), {48000, 64}).interleaved);
    for (std::size_t frame = 0; frame < unfiltered.frameCount; ++frame) {
        checkClose(leftAt(unfiltered, frame),
                   std::sin(static_cast<double>(frame) * inc) * amplitude, 1e-7);
    }

    // cutoffHz >= 0.45 * sampleRate (21600 Hz at 48 kHz) bypasses as well.
    const OfflineRenderResult atEdge = renderOffline(makeFilteredNote(21600.0), {48000, 512});
    const OfflineRenderResult aboveEdge = renderOffline(makeFilteredNote(21601.0), {48000, 512});
    const OfflineRenderResult belowEdge = renderOffline(makeFilteredNote(21599.0), {48000, 512});
    CHECK(atEdge.interleaved == unfiltered.interleaved);
    CHECK(aboveEdge.interleaved == unfiltered.interleaved);
    CHECK(!(belowEdge.interleaved == unfiltered.interleaved));
    const double alphaBelow = 1.0 - std::exp(-2.0 * kPi * 21599.0 / 48000.0);
    checkClose(leftAt(belowEdge, 1), alphaBelow * std::sin(inc) * amplitude, 1e-8);
}

TEST_CASE(rendererMultiTrackIgnoresMixFieldsAndSumsTracks) {
    const double amp = 100.0 / 127.0 * 0.1;
    // Track 0 and track 2 play the same pitch from sample 0; track 1 plays another pitch
    // from sample 6000. gain/pan/audible are deliberately non-default: E-2 ignores them
    // and outputs every track at unity, including inaudible ones.
    std::vector<RenderTrack> tracks(3);
    tracks[0].preset = kFlatPreset;
    tracks[1].preset = kFlatPreset;
    tracks[2].preset = kFlatPreset;
    tracks[0].gain = 0.25;
    tracks[0].pan = -1.0;
    tracks[0].audible = false;
    tracks[1].gain = 2.0;
    tracks[1].pan = 1.0;
    tracks[1].audible = false;
    tracks[2].gain = 0.0;
    tracks[2].pan = 0.5;
    tracks[2].audible = false;
    const RenderSnapshot snapshot = makeSnapshot({
        noteEvent(0, RenderEventKind::NoteOn, 0, 60, 100, 1),
        noteEvent(0, RenderEventKind::NoteOn, 2, 60, 100, 2),
        noteEvent(240, RenderEventKind::NoteOff, 0, 60, 100, 1),
        noteEvent(240, RenderEventKind::NoteOff, 2, 60, 100, 2),
        noteEvent(240, RenderEventKind::NoteOn, 1, 69, 100, 3),
        noteEvent(480, RenderEventKind::NoteOff, 1, 69, 100, 3),
    }, tracks);

    Renderer renderer(snapshot);
    renderer.prepare({48000, 512});
    CHECK(renderer.totalFrames() == 12000);

    const OfflineRenderResult result = renderOffline(snapshot, {48000, 512});
    CHECK(result.frameCount == 12000);
    checkStereoUnity(result);
    for (std::size_t frame = 0; frame < result.frameCount; ++frame) {
        double expected = 0.0;
        if (frame < 6000) {
            expected += 2.0 * std::sin(static_cast<double>(frame) * phaseIncrement(60, 48000)) * amp;
        }
        if (frame >= 6000) {
            expected += std::sin(static_cast<double>(frame - 6000) * phaseIncrement(69, 48000)) * amp;
        }
        checkClose(leftAt(result, frame), expected, 1e-7);
    }
}

TEST_CASE(rendererTotalFramesUsesPerTrackLastNoteOffPlusRelease) {
    // Track 0: last NoteOff at 13000 + default release 2400 = 15400.
    // Track 1: last NoteOff at 20000 with a flat preset (release 0) = 20000.
    // Track 2: last NoteOff at 5000 + 2400 = 7400.
    RenderTrack defaultTrack;
    defaultTrack.preset = SynthPreset{Waveform::Sine, 0.005, 0.080, 0.70, 0.050, 0.0};
    RenderTrack flatTrack;
    flatTrack.preset = kFlatPreset;
    const RenderSnapshot snapshot = makeSnapshot({
        noteEvent(0, RenderEventKind::NoteOn, 0, 60, 100, 1),
        noteEvent(520, RenderEventKind::NoteOff, 0, 60, 100, 1),
        noteEvent(0, RenderEventKind::NoteOn, 2, 64, 100, 2),
        noteEvent(200, RenderEventKind::NoteOff, 2, 64, 100, 2),
        noteEvent(0, RenderEventKind::NoteOn, 1, 67, 100, 3),
        noteEvent(800, RenderEventKind::NoteOff, 1, 67, 100, 3),
    }, {defaultTrack, flatTrack, defaultTrack});

    Renderer renderer(snapshot);
    renderer.prepare({48000, 512});
    CHECK(renderer.totalFrames() == 20000);

    const OfflineRenderResult result = renderOffline(snapshot, {48000, 512});
    CHECK(result.frameCount == 20000);
    CHECK(result.interleaved.size() == 40000);
    checkStereoUnity(result);
    // From track 0's last release sample onward only track 1's note remains.
    const double amp = 100.0 / 127.0 * 0.1;
    for (std::size_t frame = 15400; frame < 20000; ++frame) {
        checkClose(leftAt(result, frame),
                   std::sin(static_cast<double>(frame) * phaseIncrement(67, 48000)) * amp, 1e-7);
    }
}

TEST_CASE(rendererEnvelopeStartsAtSustainWhenAttackAndDecayAreZero) {
    const SynthPreset preset{Waveform::Sine, 0.0, 0.0, 0.4, 0.0, 0.0};
    const RenderSnapshot snapshot = flatSnapshot({
        noteEvent(0, RenderEventKind::NoteOn, 0, 69, 127, 1),
        noteEvent(240, RenderEventKind::NoteOff, 0, 69, 127, 1),
    }, preset);
    Renderer renderer(snapshot);
    renderer.prepare({48000, 512});
    CHECK(renderer.totalFrames() == 6000);
    const OfflineRenderResult result = renderOffline(snapshot, {48000, 512});
    CHECK(result.frameCount == 6000);
    for (std::size_t frame = 0; frame < result.frameCount; ++frame) {
        checkClose(leftAt(result, frame),
                   expectedSine(frame, 69, 127.0 / 127.0 * 0.1) * 0.4, 1e-7);
    }
}

TEST_CASE(rendererNoteOffMidAttackReleasesFromCurrentAgeEnvelope) {
    // Tempo 400000 at 48 kHz is 20 samples per tick. NoteOff at tick 6 (sample 120) lands
    // on age 120 of the 240-sample attack: releaseStart = 120/240 = 0.5.
    RenderSnapshot snapshot;
    snapshot.tempoMap = {{0, 400000}};
    RenderTrack track;
    track.preset = SynthPreset{Waveform::Sine, 0.005, 0.080, 0.70, 0.050, 0.0};
    snapshot.tracks = {track};
    snapshot.events = {
        noteEvent(0, RenderEventKind::NoteOn, 0, 60, 127, 1),
        noteEvent(6, RenderEventKind::NoteOff, 0, 60, 127, 1),
    };
    Renderer renderer(snapshot);
    renderer.prepare({48000, 512});
    CHECK(renderer.totalFrames() == 120 + 2400);
    const OfflineRenderResult result = renderOffline(snapshot, {48000, 512});
    CHECK(result.frameCount == 2520);
    for (std::size_t frame = 0; frame < result.frameCount; ++frame) {
        const double envelope = frame < 120
                                    ? static_cast<double>(frame) / 240.0
                                    : 0.5 * (2400.0 - static_cast<double>(frame - 120)) / 2400.0;
        checkClose(leftAt(result, frame),
                   std::sin(static_cast<double>(frame) * phaseIncrement(60, 48000)) * 0.1 * envelope,
                   1e-7);
    }
    checkClose(leftAt(result, 2519),
               std::sin(2519.0 * phaseIncrement(60, 48000)) * 0.1 * (0.5 / 2400.0), 1e-7);
}

TEST_CASE(rendererNoteOffAtAttackBoundaryUsesDecaySegmentValue) {
    // Tempo 400000 at 48 kHz is 20 samples per tick. NoteOff at tick 12 (sample 240) lands
    // on age == attackSamples: releaseStart = 1.0 (not the stale attack value).
    RenderSnapshot snapshot;
    snapshot.tempoMap = {{0, 400000}};
    RenderTrack track;
    track.preset = SynthPreset{Waveform::Sine, 0.005, 0.080, 0.70, 0.050, 0.0};
    snapshot.tracks = {track};
    snapshot.events = {
        noteEvent(0, RenderEventKind::NoteOn, 0, 60, 127, 1),
        noteEvent(12, RenderEventKind::NoteOff, 0, 60, 127, 1),
    };
    const OfflineRenderResult result = renderOffline(snapshot, {48000, 512});
    CHECK(result.frameCount == 240 + 2400);
    checkClose(leftAt(result, 239),
               std::sin(239.0 * phaseIncrement(60, 48000)) * 0.1 * (239.0 / 240.0), 1e-7);
    checkClose(leftAt(result, 240),
               std::sin(240.0 * phaseIncrement(60, 48000)) * 0.1, 1e-7);
    checkClose(leftAt(result, 2639),
               std::sin(2639.0 * phaseIncrement(60, 48000)) * 0.1 * (1.0 / 2400.0), 1e-7);
}

TEST_CASE(rendererSampleRateScalesSamplesAndDurations) {
    const SynthPreset preset{Waveform::Sine, 0.005, 0.080, 0.70, 0.050, 0.0};
    const RenderSnapshot snapshot = flatSnapshot({
        noteEvent(0, RenderEventKind::NoteOn, 0, 60, 100, 1),
        noteEvent(480, RenderEventKind::NoteOff, 0, 60, 100, 1),
    }, preset);
    const TempoMap tempo(snapshot.tempoMap);
    Renderer renderer(snapshot);
    renderer.prepare({24000, 512});
    CHECK(renderer.totalFrames() == tempo.framesForTick(480, 24000) + 1200);
    const OfflineRenderResult result = renderOffline(snapshot, {24000, 512});
    CHECK(result.sampleRate == 24000);
    CHECK(result.frameCount == 7200);
    CHECK(result.interleaved.size() == 14400);
    // Attack at 24 kHz is 120 samples; sample 119 is 119/120 of full gain.
    const double amplitude = 100.0 / 127.0 * 0.1;
    checkClose(leftAt(result, 119), expectedSine(119, 60, amplitude, 24000) * (119.0 / 120.0), 1e-7);
    checkClose(leftAt(result, 120), expectedSine(120, 60, amplitude, 24000), 1e-7);
    checkClose(leftAt(result, 7199),
               expectedSine(7199, 60, amplitude, 24000) * (0.7 / 1200.0), 1e-7);
}

TEST_CASE(rendererPrepareRejectsInvalidConfigAndTempoMap) {
    const RenderSnapshot good = buildRenderSnapshot(makeExampleProject());
    Renderer renderer(good);
    CHECK(throwsInvalidArgument([&] { renderer.prepare({0, 512}); }));
    CHECK(throwsInvalidArgument([&] { renderer.prepare({-1, 512}); }));
    CHECK(throwsInvalidArgument([&] { renderer.prepare({48000, 0}); }));
    CHECK(throwsInvalidArgument([&] { renderer.prepare({48000, -8}); }));
    CHECK(throwsInvalidArgument([&] { renderOffline(good, {0, 512}); }));
    CHECK(throwsInvalidArgument([&] { renderOffline(good, {48000, 0}); }));

    const auto rejectsTempo = [&good](std::vector<TempoEvent> tempoMap) {
        RenderSnapshot snapshot = good;
        snapshot.tempoMap = std::move(tempoMap);
        Renderer r(snapshot);
        return throwsInvalidArgument([&] { r.prepare({48000, 512}); });
    };
    CHECK(rejectsTempo({{480, 500000}}));
    CHECK(rejectsTempo({{-1, 500000}}));
    CHECK(rejectsTempo({{0, 500000}, {0, 400000}}));
    CHECK(rejectsTempo({{0, 500000}, {960, 500000}, {480, 500000}}));
    CHECK(rejectsTempo({{0, 0}}));
    CHECK(rejectsTempo({{0, 0x1000000}}));
    CHECK(rejectsTempo({{0, -5}}));
    // Empty tempo map is valid and means the default 120 BPM (TempoMap contract).
    CHECK(!rejectsTempo({}));
}

TEST_CASE(rendererChunkedRenderingMatchesOfflineRender) {
    const RenderSnapshot snapshot = buildRenderSnapshot(makeExampleProject());
    Renderer renderer(snapshot);
    renderer.prepare({48000, 64});
    std::vector<float> chunk(128);
    std::vector<float> joined;
    while (true) {
        const std::size_t produced = renderer.renderBlock(std::span<float>(chunk), 64);
        if (produced == 0) break;
        joined.insert(joined.end(), chunk.begin(),
                      chunk.begin() + static_cast<std::ptrdiff_t>(produced * 2));
    }
    const OfflineRenderResult whole = renderOffline(snapshot, {48000, 512});
    CHECK(joined == whole.interleaved);
}
