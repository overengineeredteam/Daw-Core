#include "test_framework.hpp"

#include "allocation_hook.hpp"

#include "daw/core/document.hpp"
#include "daw/engine/click_track.hpp"
#include "daw/engine/render_snapshot.hpp"
#include "daw/engine/renderer.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <new>
#include <numbers>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace daw::test {

// Counts global allocations so reset()/mix() can be asserted allocation-free. Only the
// daw_tests binary defines this hook; library targets are unaffected. Declared extern in
// tests/allocation_hook.hpp so other test files reuse the same counters.
std::atomic<std::size_t> gAllocations{0};
std::atomic<bool> gCountAllocations{false};
// Allocation-failure injection (declared in tests/allocation_hook.hpp); off by default so
// existing tests and the counting assertions above are unaffected.
std::atomic<std::size_t> gAllocationsUntilFailure{0};
std::atomic<bool> gFailAllocations{false};

}  // namespace daw::test

void* operator new(std::size_t size) {
    if (daw::test::gFailAllocations.load(std::memory_order_relaxed)) {
        if (daw::test::gAllocationsUntilFailure.load(std::memory_order_relaxed) == 0) {
            // Clear before throwing so allocations during stack unwinding succeed.
            daw::test::gFailAllocations.store(false, std::memory_order_relaxed);
            throw std::bad_alloc();
        }
        daw::test::gAllocationsUntilFailure.fetch_sub(1, std::memory_order_relaxed);
    }
    if (daw::test::gCountAllocations.load(std::memory_order_relaxed)) {
        daw::test::gAllocations.fetch_add(1, std::memory_order_relaxed);
    }
    void* pointer = std::malloc(size == 0 ? 1 : size);
    if (pointer == nullptr) throw std::bad_alloc();
    return pointer;
}

void operator delete(void* pointer) noexcept {
    std::free(pointer);
}

void operator delete(void* pointer, std::size_t) noexcept {
    std::free(pointer);
}

namespace {

using namespace daw::core;
using namespace daw::engine;
using namespace daw::test;

constexpr int kSampleRate = 48000;

using Onset = std::pair<std::uint64_t, double>;  // start frame, frequency in Hz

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

void checkClose(double actual, double expected, double tolerance, const char* what = "") {
    if (!(std::fabs(actual - expected) <= tolerance)) {
        throw Failure(std::string(what) + " expected " + std::to_string(expected) + ", got " +
                      std::to_string(actual) + " (tolerance " + std::to_string(tolerance) + ")");
    }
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

// Sum of all active click waveforms at an absolute frame.
double expectedAt(const std::vector<Onset>& onsets, std::uint64_t frame, int sampleRate) {
    double value = 0.0;
    const std::size_t clickFrames = clickFramesFor(sampleRate);
    for (const auto& [onset, frequencyHz] : onsets) {
        if (frame >= onset && frame - onset < clickFrames) {
            value += expectedClickSample(static_cast<std::size_t>(frame - onset), frequencyHz,
                                         sampleRate);
        }
    }
    return value;
}

void checkFramesMatchOnsets(const std::vector<float>& interleaved, std::uint64_t startFrame,
                            const std::vector<Onset>& onsets, int sampleRate,
                            double tolerance, const char* what) {
    const std::size_t frames = interleaved.size() / 2;
    for (std::size_t i = 0; i < frames; ++i) {
        const double expected = expectedAt(onsets, startFrame + i, sampleRate);
        checkClose(interleaved[i * 2], expected, tolerance, what);
        checkClose(interleaved[i * 2 + 1], expected, tolerance, what);
    }
}

// Tooling snapshot for ClickTrack: only tempoMap, timeSignatures and endTick matter.
RenderSnapshot makeSnapshot(std::vector<TimeSignatureEvent> timeSignatures, Tick endTick,
                            std::vector<TempoEvent> tempoMap = {{0, 500000}}) {
    RenderSnapshot snapshot;
    snapshot.tempoMap = std::move(tempoMap);
    snapshot.timeSignatures = std::move(timeSignatures);
    snapshot.endTick = endTick;
    return snapshot;
}

// Renderer used only to convert ticks to frames so prepare() places the clicks exactly
// where Renderer::frameForTick says.
struct PreparedRenderer {
    explicit PreparedRenderer(const RenderSnapshot& snapshot, int sampleRate = kSampleRate)
        : renderer(snapshot) {
        renderer.prepare({sampleRate, 512});
    }

    Renderer renderer;
};

// Mixes [startFrame, startFrame + frames) in windows of windowFrames into one stereo
// buffer, as PlaybackSession does across render callbacks.
std::vector<float> renderClicks(ClickTrack& click, std::uint64_t startFrame, std::size_t frames,
                                std::size_t windowFrames) {
    std::vector<float> collected(frames * 2, 0.0f);
    std::vector<float> window(windowFrames * 2, 0.0f);
    std::size_t done = 0;
    while (done < frames) {
        const std::size_t count = std::min(windowFrames, frames - done);
        std::fill(window.begin(), window.end(), 0.0f);
        click.mix(window.data(), count, startFrame + done);
        std::copy(window.begin(), window.begin() + static_cast<std::ptrdiff_t>(count * 2),
                  collected.begin() + static_cast<std::ptrdiff_t>(done * 2));
        done += count;
    }
    return collected;
}

double leftAt(const std::vector<float>& interleaved, std::size_t frame) {
    return static_cast<double>(interleaved[frame * 2]);
}

}  // namespace

TEST_CASE(clickTrackConstantsMatchDataModel) {
    CHECK(kClickSeconds == 0.02);
    CHECK(kClickAmplitude == 0.25);
    CHECK(kClickStrongHz == 1500.0);
    CHECK(kClickWeakHz == 1000.0);
    CHECK(kMaxActiveClicks == 8);
    CHECK(kMaxClicks == 1'000'000);
}

TEST_CASE(clickTrackFourFourBeatGenerationAndEndTickBoundary) {
    // docs/data-models.md 10.7: 120 BPM, PPQ 960, 4/4, endTick 1920 -> beats at tick 0
    // (strong, frame 0) and tick 960 (weak, frame 24000); tick 1920 is not generated.
    const RenderSnapshot snapshot = makeSnapshot({{0, 4, 4}}, 1920);
    const PreparedRenderer prepared(snapshot);
    CHECK(prepared.renderer.frameForTick(0) == 0);
    CHECK(prepared.renderer.frameForTick(960) == 24000);
    CHECK(clickFramesFor(kSampleRate) == 960);

    ClickTrack click;
    click.prepare(snapshot, prepared.renderer, kSampleRate);
    click.reset(0);

    const std::vector<Onset> onsets = {{0, kClickStrongHz}, {24000, kClickWeakHz}};
    const std::vector<float> out = renderClicks(click, 0, 48000 + 1000, 512);
    checkFramesMatchOnsets(out, 0, onsets, kSampleRate, 1e-5, "4/4 two beats");
    // clickFrames == 960: frame 959 is still sounding, frame 960 is silent.
    checkClose(leftAt(out, 959), expectedClickSample(959, kClickStrongHz, kSampleRate), 1e-6);
    CHECK(out[960 * 2] == 0.0f);
    // The tick 1920 beat (frame 48000) is absent; endTick is exclusive.
    for (std::size_t frame = 48000; frame < out.size() / 2; ++frame) {
        CHECK(out[frame * 2] == 0.0f);
    }

    // endTick 1921 includes tick 1920: frame 48000 with a weak click (1920 % 3840 != 0).
    const RenderSnapshot inclusive = makeSnapshot({{0, 4, 4}}, 1921);
    const PreparedRenderer inclusivePrepared(inclusive);
    ClickTrack inclusiveClick;
    inclusiveClick.prepare(inclusive, inclusivePrepared.renderer, kSampleRate);
    inclusiveClick.reset(0);
    const std::vector<float> inclusiveOut = renderClicks(inclusiveClick, 0, 48000 + 1100, 512);
    const std::vector<Onset> inclusiveOnsets = {
        {0, kClickStrongHz}, {24000, kClickWeakHz}, {48000, kClickWeakHz}};
    checkFramesMatchOnsets(inclusiveOut, 0, inclusiveOnsets, kSampleRate, 1e-5,
                           "4/4 endTick inclusive");

    // endTick 0 produces no clicks at all.
    const RenderSnapshot empty = makeSnapshot({{0, 4, 4}}, 0);
    const PreparedRenderer emptyPrepared(empty);
    ClickTrack emptyClick;
    emptyClick.prepare(empty, emptyPrepared.renderer, kSampleRate);
    emptyClick.reset(0);
    const std::vector<float> emptyOut = renderClicks(emptyClick, 0, 4800, 512);
    for (const float sample : emptyOut) CHECK(sample == 0.0f);

    // Within a segment beats are strong only at barTicks multiples (4/4: tick 3840).
    const RenderSnapshot twoBars = makeSnapshot({{0, 4, 4}}, 3841);
    const PreparedRenderer twoBarsPrepared(twoBars);
    ClickTrack twoBarsClick;
    twoBarsClick.prepare(twoBars, twoBarsPrepared.renderer, kSampleRate);
    twoBarsClick.reset(0);
    const std::vector<float> twoBarsOut = renderClicks(twoBarsClick, 0, 3840 * 25 + 1000, 512);
    const std::vector<Onset> twoBarsOnsets = {{0, kClickStrongHz},
                                              {24000, kClickWeakHz},
                                              {48000, kClickWeakHz},
                                              {72000, kClickWeakHz},
                                              {96000, kClickStrongHz}};
    checkFramesMatchOnsets(twoBarsOut, 0, twoBarsOnsets, kSampleRate, 1e-5, "two bars");
}

TEST_CASE(clickTrackSixEightBeatSpacingAndBarAccents) {
    // 6/8 at 960 PPQ: beatTicks = 480, barTicks = 2880. At 120 BPM a beat is 480 ticks
    // = 12000 frames and a bar is 72000 frames; 3 bars hold 18 beats.
    const RenderSnapshot snapshot = makeSnapshot({{0, 6, 8}}, 8640);
    const PreparedRenderer prepared(snapshot);
    ClickTrack click;
    click.prepare(snapshot, prepared.renderer, kSampleRate);
    click.reset(0);

    std::vector<Onset> onsets;
    for (std::uint64_t beat = 0; beat < 18; ++beat) {
        onsets.emplace_back(beat * 12000, beat % 6 == 0 ? kClickStrongHz : kClickWeakHz);
    }
    const std::size_t total = 17 * 12000 + 2000;
    const std::vector<float> out = renderClicks(click, 0, total, 512);
    checkFramesMatchOnsets(out, 0, onsets, kSampleRate, 1e-5, "6/8");

    // Bar starts (every 72000 frames) are strong; other beats in the bar are weak.
    checkClose(leftAt(out, 72000 + 8), expectedClickSample(8, kClickStrongHz, kSampleRate), 1e-6);
    checkClose(leftAt(out, 12000 + 12), expectedClickSample(12, kClickWeakHz, kSampleRate), 1e-6);
    CHECK(std::fabs(leftAt(out, 72000 + 8) - leftAt(out, 12000 + 8)) > 1e-3);

    // endTick 2881 keeps the beat at tick 2880 (the next bar start) but not the one at
    // tick 3360, so the cut render ends after 7 beats.
    const RenderSnapshot cut = makeSnapshot({{0, 6, 8}}, 2881);
    const PreparedRenderer cutPrepared(cut);
    ClickTrack cutClick;
    cutClick.prepare(cut, cutPrepared.renderer, kSampleRate);
    cutClick.reset(0);
    const std::vector<float> cutOut = renderClicks(cutClick, 0, 72000 + 1000, 512);
    std::vector<Onset> cutOnsets(onsets.begin(), onsets.begin() + 7);
    checkFramesMatchOnsets(cutOut, 0, cutOnsets, kSampleRate, 1e-5, "6/8 cut");
}

TEST_CASE(clickTrackMultipleTimeSignatureSegmentsRestartAtSegmentStart) {
    // Segment 1: 3/4 from tick 0 to tick 3840 (beatTicks 960, barTicks 2880): beats at
    // ticks 0 (strong), 960, 1920, 2880 (strong). Segment 2: 4/4 from tick 3840 to
    // endTick 5760: it restarts at its own segment start, so tick 3840 is strong (the
    // 3/4 bar grid would call it weak), tick 4800 weak, and the next strong beat would
    // be tick 7680, beyond endTick.
    const RenderSnapshot snapshot = makeSnapshot({{0, 3, 4}, {3840, 4, 4}}, 5760);
    const PreparedRenderer prepared(snapshot);
    ClickTrack click;
    click.prepare(snapshot, prepared.renderer, kSampleRate);
    click.reset(0);

    const std::vector<Onset> onsets = {
        {0, kClickStrongHz},       {1 * 24000, kClickWeakHz}, {2 * 24000, kClickWeakHz},
        {3 * 24000, kClickStrongHz}, {4 * 24000, kClickStrongHz}, {5 * 24000, kClickWeakHz},
    };
    const std::size_t total = 5 * 24000 + 2000;
    const std::vector<float> out = renderClicks(click, 0, total, 512);
    checkFramesMatchOnsets(out, 0, onsets, kSampleRate, 1e-5, "multi segment");

    // Segment 2's first beat is strong, unlike a beat 960 ticks into a 3/4 bar.
    checkClose(leftAt(out, 4 * 24000 + 8), expectedClickSample(8, kClickStrongHz, kSampleRate),
               1e-6);
    checkClose(leftAt(out, 5 * 24000 + 12), expectedClickSample(12, kClickWeakHz, kSampleRate),
               1e-6);

    // Segments are clipped at min(next event tick, endTick): a segment starting past
    // endTick contributes nothing, and endTick cuts the segment that straddles it.
    const RenderSnapshot clipped = makeSnapshot({{0, 4, 4}, {1920, 7, 8}, {4000, 2, 2}}, 3000);
    const PreparedRenderer clippedPrepared(clipped);
    ClickTrack clippedClick;
    clippedClick.prepare(clipped, clippedPrepared.renderer, kSampleRate);
    clippedClick.reset(0);
    // 4/4: 0 (strong), 960 (weak). 7/8: beatTicks 480, beats 1920 (strong), 2400, 2880.
    // The 2/2 segment starts at 4000 > endTick 3000 and is skipped.
    const std::vector<Onset> clippedOnsets = {
        {0, kClickStrongHz},       {24000, kClickWeakHz},     {48000, kClickStrongHz},
        {60000, kClickWeakHz},     {72000, kClickWeakHz},
    };
    const std::size_t clippedTotal = 72000 + 2000;
    const std::vector<float> clippedOut = renderClicks(clippedClick, 0, clippedTotal, 512);
    checkFramesMatchOnsets(clippedOut, 0, clippedOnsets, kSampleRate, 1e-5, "clipped segments");

    // A trailing segment whose tick equals endTick is skipped by the same segEnd <=
    // segStart rule.
    const RenderSnapshot trailing = makeSnapshot({{0, 4, 4}, {1920, 2, 2}}, 1920);
    const PreparedRenderer trailingPrepared(trailing);
    ClickTrack trailingClick;
    trailingClick.prepare(trailing, trailingPrepared.renderer, kSampleRate);
    trailingClick.reset(0);
    const std::vector<float> trailingOut = renderClicks(trailingClick, 0, 48000 + 1000, 512);
    const std::vector<Onset> trailingOnsets = {{0, kClickStrongHz}, {24000, kClickWeakHz}};
    checkFramesMatchOnsets(trailingOut, 0, trailingOnsets, kSampleRate, 1e-5, "trailing segment");
}

TEST_CASE(clickTrackWaveformMatchesFormulaAndStereoDuplicate) {
    const RenderSnapshot snapshot = makeSnapshot({{0, 4, 4}}, 1920);
    const PreparedRenderer prepared(snapshot);
    ClickTrack click;
    click.prepare(snapshot, prepared.renderer, kSampleRate);
    click.reset(0);

    const std::size_t clickFrames = clickFramesFor(kSampleRate);
    CHECK(clickFrames == 960);
    const std::size_t total = 24000 + clickFrames + 200;
    const std::vector<float> out = renderClicks(click, 0, total, 512);

    for (std::size_t i = 0; i < clickFrames; ++i) {
        checkClose(leftAt(out, i), expectedClickSample(i, kClickStrongHz, kSampleRate), 1e-6,
                   "strong sample");
        CHECK(out[i * 2] == out[i * 2 + 1]);
    }
    for (std::size_t frame = clickFrames; frame < 24000; ++frame) CHECK(out[frame * 2] == 0.0f);
    for (std::size_t i = 0; i < clickFrames; ++i) {
        checkClose(leftAt(out, 24000 + i), expectedClickSample(i, kClickWeakHz, kSampleRate), 1e-6,
                   "weak sample");
        CHECK(out[(24000 + i) * 2] == out[(24000 + i) * 2 + 1]);
    }
    for (std::size_t frame = 24000 + clickFrames; frame < total; ++frame) {
        CHECK(out[frame * 2] == 0.0f);
    }

    // Independent hand-checked points: sample 0 is sin(0), the first peak lands a quarter
    // period in (1500 Hz -> 8 samples, 1000 Hz -> 12 samples) scaled by the envelope.
    CHECK(out[0] == 0.0f);
    checkClose(leftAt(out, 8), kClickAmplitude * (1.0 - 8.0 / 960.0), 1e-6);
    checkClose(leftAt(out, 24000 + 12), kClickAmplitude * (1.0 - 12.0 / 960.0), 1e-6);
    checkClose(leftAt(out, 24), -kClickAmplitude * (1.0 - 24.0 / 960.0), 1e-6);
    checkClose(leftAt(out, 24000 + 36), -kClickAmplitude * (1.0 - 36.0 / 960.0), 1e-6);
    // Strong and weak really differ (1500 Hz vs 1000 Hz at the same offset).
    CHECK(std::fabs(expectedClickSample(8, kClickStrongHz, kSampleRate) -
                    expectedClickSample(8, kClickWeakHz, kSampleRate)) > 1e-3);
    for (std::size_t i = 0; i < clickFrames; ++i) {
        CHECK(std::fabs(leftAt(out, i)) <= kClickAmplitude);
        CHECK(std::fabs(leftAt(out, 24000 + i)) <= kClickAmplitude);
    }

    // clickFrames = llround(0.02 * sampleRate) at other sample rates.
    CHECK(clickFramesFor(96000) == 1920);
    CHECK(clickFramesFor(44100) == 882);
    CHECK(clickFramesFor(22050) == 441);

    const RenderSnapshot fast = makeSnapshot({{0, 4, 4}}, 1920);
    const PreparedRenderer fastPrepared(fast, 96000);
    ClickTrack fastClick;
    fastClick.prepare(fast, fastPrepared.renderer, 96000);
    fastClick.reset(0);
    const std::vector<float> fastOut = renderClicks(fastClick, 0, 1920 + 100, 512);
    for (std::size_t i = 0; i < 1920; ++i) {
        checkClose(leftAt(fastOut, i), expectedClickSample(i, kClickStrongHz, 96000), 1e-6,
                   "96k sample");
        CHECK(fastOut[i * 2] == fastOut[i * 2 + 1]);
    }
    checkClose(leftAt(fastOut, 1919), expectedClickSample(1919, kClickStrongHz, 96000), 1e-6);
    for (std::size_t frame = 1920; frame < 2020; ++frame) CHECK(fastOut[frame * 2] == 0.0f);
    // At 96 kHz the weak beat tick 960 lands at frame 48000; reset straight there.
    fastClick.reset(0);
    const std::vector<float> fastWeak = renderClicks(fastClick, 48000, 100, 64);
    for (std::size_t i = 0; i < 100; ++i) {
        checkClose(leftAt(fastWeak, i), expectedClickSample(i, kClickWeakHz, 96000), 1e-6,
                   "96k weak");
    }

    const RenderSnapshot oddRate = makeSnapshot({{0, 4, 4}}, 1920);
    const PreparedRenderer oddPrepared(oddRate, 44100);
    ClickTrack oddClick;
    oddClick.prepare(oddRate, oddPrepared.renderer, 44100);
    oddClick.reset(0);
    const std::vector<float> oddOut = renderClicks(oddClick, 0, 882 + 50, 256);
    for (std::size_t i = 0; i < 882; ++i) {
        checkClose(leftAt(oddOut, i), expectedClickSample(i, kClickStrongHz, 44100), 1e-6,
                   "44.1k sample");
    }
    for (std::size_t frame = 882; frame < 882 + 50; ++frame) CHECK(oddOut[frame * 2] == 0.0f);
}

TEST_CASE(clickTrackMixAddsToExistingBufferWithoutClamping) {
    const RenderSnapshot snapshot = makeSnapshot({{0, 4, 4}}, 1920);
    const PreparedRenderer prepared(snapshot);
    ClickTrack click;
    click.prepare(snapshot, prepared.renderer, kSampleRate);
    click.reset(0);

    // Pre-existing content stays and the click is summed directly, exceeding +-1 allowed.
    std::vector<float> buffer(1000 * 2);
    for (std::size_t frame = 0; frame < 1000; ++frame) {
        buffer[frame * 2] = 0.9f;
        buffer[frame * 2 + 1] = -0.9f;
    }
    click.mix(buffer.data(), 1000, 0);
    bool exceededUnity = false;
    const std::size_t strongFrames = clickFramesFor(kSampleRate);
    for (std::size_t frame = 0; frame < 1000; ++frame) {
        const double delta = frame < strongFrames
                                 ? expectedClickSample(frame, kClickStrongHz, kSampleRate)
                                 : 0.0;
        checkClose(static_cast<double>(buffer[frame * 2]) - 0.9, delta, 1e-6);
        checkClose(static_cast<double>(buffer[frame * 2 + 1]) + 0.9, delta, 1e-6);
        if (std::fabs(buffer[frame * 2]) > 1.0f) exceededUnity = true;
    }
    CHECK(exceededUnity);

    // Off-beat window leaves the buffer byte-for-byte unchanged.
    std::vector<float> offBeat(512 * 2, 0.25f);
    const std::vector<float> offBeatCopy = offBeat;
    click.mix(offBeat.data(), 512, 12000);
    CHECK(offBeat == offBeatCopy);

    // The weak beat at 24000 is added too.
    std::vector<float> weak(1000 * 2, 0.0f);
    click.mix(weak.data(), 1000, 24000);
    for (std::size_t i = 0; i < 1000; ++i) {
        const double expected = i < clickFramesFor(kSampleRate)
                                    ? expectedClickSample(i, kClickWeakHz, kSampleRate)
                                    : 0.0;
        checkClose(weak[i * 2], expected, 1e-6);
        checkClose(weak[i * 2 + 1], expected, 1e-6);
    }
}

TEST_CASE(clickTrackResetDiscardsInFlightAndRetriggersFromFrame) {
    const RenderSnapshot snapshot = makeSnapshot({{0, 4, 4}}, 1920);
    const PreparedRenderer prepared(snapshot);
    ClickTrack click;
    click.prepare(snapshot, prepared.renderer, kSampleRate);

    // Play the first 100 frames of the strong click, then reset(50): the click begun at
    // frame 0 is discarded and the next beat is the one at frame 24000.
    click.reset(0);
    std::vector<float> first(100 * 2, 0.0f);
    click.mix(first.data(), 100, 0);
    checkClose(leftAt(first, 8), expectedClickSample(8, kClickStrongHz, kSampleRate), 1e-6);
    click.reset(50);
    const std::vector<float> gap = renderClicks(click, 50, 24000 - 50, 256);
    for (const float sample : gap) CHECK(sample == 0.0f);

    // Beats at or after the reset frame still fire: frame 24000 (>= 50) is played.
    const std::vector<float> weak = renderClicks(click, 24000, 1000, 256);
    for (std::size_t i = 0; i < 1000; ++i) {
        const double expected = i < clickFramesFor(kSampleRate)
                                    ? expectedClickSample(i, kClickWeakHz, kSampleRate)
                                    : 0.0;
        checkClose(leftAt(weak, i), expected, 1e-6);
    }
    const std::vector<float> afterWeak = renderClicks(click, 25000, 4000, 512);
    for (const float sample : afterWeak) CHECK(sample == 0.0f);

    // reset(0) retriggers the strong beat from sample 0 even while a click is sounding.
    click.reset(0);
    const std::vector<float> strong = renderClicks(click, 0, 1000, 256);
    for (std::size_t i = 0; i < 1000; ++i) {
        const double expected = i < clickFramesFor(kSampleRate)
                                    ? expectedClickSample(i, kClickStrongHz, kSampleRate)
                                    : 0.0;
        checkClose(leftAt(strong, i), expected, 1e-6);
    }

    // reset(frame) equal to an onset frame keeps that onset.
    click.reset(24000);
    const std::vector<float> atOnset = renderClicks(click, 24000, 100, 64);
    for (std::size_t i = 0; i < 100; ++i) {
        checkClose(leftAt(atOnset, i), expectedClickSample(i, kClickWeakHz, kSampleRate), 1e-6);
    }

    // reset(frame) strictly after an onset drops it.
    click.reset(24001);
    const std::vector<float> pastWeak = renderClicks(click, 24001, 100, 64);
    for (const float sample : pastWeak) CHECK(sample == 0.0f);

    // reset between beats: the click in flight stops and the next beat still fires.
    click.reset(0);
    std::vector<float> head(200 * 2, 0.0f);
    click.mix(head.data(), 200, 0);
    click.reset(1000);
    const std::vector<float> discarded = renderClicks(click, 1000, 23000, 512);
    for (const float sample : discarded) CHECK(sample == 0.0f);
    const std::vector<float> resumed = renderClicks(click, 24000, 100, 64);
    for (std::size_t i = 0; i < 100; ++i) {
        checkClose(leftAt(resumed, i), expectedClickSample(i, kClickWeakHz, kSampleRate), 1e-6);
    }

    // reset past every beat leaves nothing to fire.
    click.reset(1'000'000);
    const std::vector<float> tail = renderClicks(click, 1'000'000, 4000, 512);
    for (const float sample : tail) CHECK(sample == 0.0f);
}

TEST_CASE(clickTrackClickContinuesAcrossMixSegments) {
    const RenderSnapshot snapshot = makeSnapshot({{0, 4, 4}}, 1920);
    const PreparedRenderer prepared(snapshot);
    ClickTrack click;
    click.prepare(snapshot, prepared.renderer, kSampleRate);
    const std::size_t total = 24000 + clickFramesFor(kSampleRate) + 500;

    // Reference: one window covering both beats.
    click.reset(0);
    const std::vector<float> whole = renderClicks(click, 0, total, total);

    // Arbitrary window splits reproduce the same sample stream, including windows of 1
    // and 7 frames inside a click and windows that end right at clickFrames boundaries.
    for (const std::size_t windowFrames : {std::size_t{1}, std::size_t{7}, std::size_t{100},
                                           std::size_t{511}, std::size_t{512}, std::size_t{959},
                                           std::size_t{960}, std::size_t{961}}) {
        click.reset(0);
        const std::vector<float> split = renderClicks(click, 0, total, windowFrames);
        CHECK(split.size() == whole.size());
        for (std::size_t i = 0; i < whole.size(); ++i) {
            checkClose(split[i], whole[i], 1e-7, "split window");
        }
    }

    // A window that starts in the middle of a click picks it up at i = a - clickFrame.
    click.reset(0);
    std::vector<float> first(300 * 2, 0.0f);
    click.mix(first.data(), 300, 0);
    const std::size_t offset = 300;
    std::vector<float> rest(1200 * 2, 0.0f);
    click.mix(rest.data(), 1200, offset);
    for (std::size_t j = 0; j < 1200; ++j) {
        const double expected = offset + j < clickFramesFor(kSampleRate)
                                    ? expectedClickSample(offset + j, kClickStrongHz, kSampleRate)
                                    : 0.0;
        checkClose(leftAt(rest, j), expected, 1e-6, "continued click");
    }
    for (std::size_t j = clickFramesFor(kSampleRate) - offset; j < 1200; ++j) {
        CHECK(rest[j * 2] == 0.0f);
    }
    // The weak beat at 24000 is unaffected by the strong click having ended.
    const std::vector<float> weak = renderClicks(click, 24000, 100, 64);
    for (std::size_t i = 0; i < 100; ++i) {
        checkClose(leftAt(weak, i), expectedClickSample(i, kClickWeakHz, kSampleRate), 1e-6);
    }
}

TEST_CASE(clickTrackMaxActiveClicksDropsNinthAndRecoversAfterExpiry) {
    // 4/4 with denominator 3840: beatTicks = 1, barTicks = 4, so every tick is a beat
    // (ticks divisible by 4 are strong). At 120 BPM that is one onset every 25 frames;
    // the 960-frame click is far longer than the 25-frame gap, so slots fill quickly.
    const RenderSnapshot snapshot = makeSnapshot({{0, 4, 3840}}, 80);
    const PreparedRenderer prepared(snapshot);
    CHECK(prepared.renderer.frameForTick(0) == 0);
    CHECK(prepared.renderer.frameForTick(1) == 25);
    CHECK(prepared.renderer.frameForTick(8) == 200);

    ClickTrack click;
    click.prepare(snapshot, prepared.renderer, kSampleRate);
    click.reset(0);

    std::vector<Onset> firstEight;
    for (std::uint64_t tick = 0; tick < 8; ++tick) {
        firstEight.emplace_back(tick * 25, tick % 4 == 0 ? kClickStrongHz : kClickWeakHz);
    }

    // Window [0, 300) holds 12 onsets (ticks 0..11). The first 8 register; ticks 8..11
    // are dropped even though earlier clicks would free slots later in the window,
    // because registration happens before mixing.
    std::vector<float> window(300 * 2, 0.0f);
    click.mix(window.data(), 300, 0);
    checkFramesMatchOnsets(window, 0, firstEight, kSampleRate, 1e-5, "window [0,300)");
    // The 9th onset (tick 8, frame 200) is absent: its local peak at +8 would add a full
    // strong click on top of the 8 active ones.
    const std::vector<Onset> withNinth = [&] {
        std::vector<Onset> copy = firstEight;
        copy.emplace_back(200, kClickStrongHz);
        return copy;
    }();
    CHECK(std::fabs(leftAt(window, 200 + 8) - expectedAt(withNinth, 208, kSampleRate)) > 1e-2);

    // Window [300, 812): all 8 slots are still occupied at registration time and none
    // expires before frame 960, so every onset here (ticks 12..31) is dropped. nextClick
    // still advances past them; the mix keeps the original 8 clicks.
    std::vector<float> second(512 * 2, 0.0f);
    click.mix(second.data(), 512, 300);
    checkFramesMatchOnsets(second, 300, firstEight, kSampleRate, 1e-5, "window [300,812)");

    // Window [812, 1324): registration still sees 8 active clicks, so ticks 33..52 are
    // dropped; during mixing the clicks from 0, 25, ..., 175 expire at 960, 985, ...,
    // 1135, leaving zero active clicks by the window's end.
    std::vector<float> third(512 * 2, 0.0f);
    click.mix(third.data(), 512, 812);
    checkFramesMatchOnsets(third, 812, firstEight, kSampleRate, 1e-5, "window [812,1324)");
    for (std::size_t frame = 1135; frame < 1324; ++frame) {
        CHECK(third[(frame - 812) * 2] == 0.0f);
    }

    // Window [1324, 1836): slots are free again, so the first 8 onsets inside this window
    // (ticks 53..60 -> frames 1325..1500; ticks 56 and 60 are strong) play, and the 9th
    // (tick 61, frame 1525) is dropped again. Compare against expected without tick 61 to
    // show it stayed dropped.
    std::vector<Onset> recovered;
    for (std::uint64_t tick = 53; tick < 61; ++tick) {
        recovered.emplace_back(tick * 25, tick % 4 == 0 ? kClickStrongHz : kClickWeakHz);
    }
    CHECK(recovered.front().first == 1325);
    CHECK(recovered.back().first == 1500);
    std::vector<float> fourth(512 * 2, 0.0f);
    click.mix(fourth.data(), 512, 1324);
    checkFramesMatchOnsets(fourth, 1324, recovered, kSampleRate, 1e-5, "window [1324,1836)");
    std::vector<Onset> recoveredWithNinth = recovered;
    recoveredWithNinth.emplace_back(1525, kClickWeakHz);  // 61 % 4 == 1
    CHECK(std::fabs(leftAt(fourth, 1525 - 1324 + 12) -
                    expectedAt(recoveredWithNinth, 1525 + 12, kSampleRate)) > 1e-2);
    // The strong beat tick 56 (frame 1400) did trigger.
    checkClose(leftAt(fourth, 1400 - 1324 + 8),
               expectedAt(recovered, 1400 + 8, kSampleRate), 1e-5);

    // Everything is consumed: no beats remain after frame 1836, and later windows are
    // silent once the recovered clicks expire.
    std::vector<float> after(512 * 2, 0.0f);
    click.mix(after.data(), 512, 1836);
    checkFramesMatchOnsets(after, 1836, recovered, kSampleRate, 1e-5, "window [1836,2348)");
    std::vector<float> silent(512 * 2, 0.0f);
    click.mix(silent.data(), 512, 2500);
    for (const float sample : silent) CHECK(sample == 0.0f);
}

TEST_CASE(clickTrackEstimateOverMaxClicksThrows) {
    // One beat per tick: endTick kMaxClicks + 1 estimates more than kMaxClicks beats.
    const RenderSnapshot over = makeSnapshot({{0, 1, 3840}}, kMaxClicks + 1);
    const PreparedRenderer overPrepared(over);
    ClickTrack click;
    CHECK(throwsInvalidArgument([&] { click.prepare(over, overPrepared.renderer, kSampleRate); }));

    // Exactly kMaxClicks is still accepted (the estimate counts (segLen - 1) / 1 + 1).
    const RenderSnapshot exact = makeSnapshot({{0, 1, 3840}}, kMaxClicks);
    const PreparedRenderer exactPrepared(exact);
    ClickTrack exactClick;
    exactClick.prepare(exact, exactPrepared.renderer, kSampleRate);
    exactClick.reset(0);
    const std::vector<float> first = renderClicks(exactClick, 0, 64, 64);
    CHECK(first[8 * 2] != 0.0f);

    // Denominators above 4 * PPQ degenerate beatTicks to 1 and still hit the limit.
    const RenderSnapshot hugeDen = makeSnapshot({{0, 1, 100000}}, kMaxClicks + 1);
    const PreparedRenderer hugeDenPrepared(hugeDen);
    CHECK(throwsInvalidArgument(
        [&] { click.prepare(hugeDen, hugeDenPrepared.renderer, kSampleRate); }));

    // Two segments each under the limit but summing above it still throw.
    const RenderSnapshot twoSegments = makeSnapshot({{0, 1, 3840}, {600000, 1, 3840}}, 1'200'000);
    const PreparedRenderer twoPrepared(twoSegments);
    CHECK(throwsInvalidArgument(
        [&] { click.prepare(twoSegments, twoPrepared.renderer, kSampleRate); }));

    // A trailing segment whose start equals endTick has zero length: it is skipped by the
    // estimate and generates no beat of its own.
    const RenderSnapshot zeroLength = makeSnapshot({{0, 1, 3840}, {600000, 1, 3840}}, 600000);
    const PreparedRenderer zeroPrepared(zeroLength);
    ClickTrack zeroClick;
    zeroClick.prepare(zeroLength, zeroPrepared.renderer, kSampleRate);
    zeroClick.reset(0);
    // Beats exist up to tick 599999 (frame 14'999'975). Since numerator is 1, barTicks
    // is 1 and every beat is a strong beat.
    const std::vector<Onset> lastBeats = {{14'999'900, kClickStrongHz},
                                          {14'999'925, kClickStrongHz},
                                          {14'999'950, kClickStrongHz},
                                          {14'999'975, kClickStrongHz}};
    const std::vector<float> tail = renderClicks(zeroClick, 14'999'900, 200, 128);
    checkFramesMatchOnsets(tail, 14'999'900, lastBeats, kSampleRate, 1e-5, "last beats");
    CHECK(std::fabs(leftAt(tail, 75 + 8)) > 1e-3);
    // There is no beat at tick 600000 (frame 15'000'000).
    zeroClick.reset(15'000'000);
    const std::vector<float> beyond = renderClicks(zeroClick, 15'000'000, 200, 128);
    for (const float sample : beyond) CHECK(sample == 0.0f);
}

TEST_CASE(clickTrackPrepareValidatesInputsAndUnpreparedRenderer) {
    ClickTrack click;

    // numerator <= 0 or denominator <= 0 anywhere in timeSignatures throws.
    const std::vector<std::vector<TimeSignatureEvent>> invalid = {
        {{0, 0, 4}},
        {{0, -1, 4}},
        {{0, 4, 0}},
        {{0, 4, -8}},
        {{0, 4, 4}, {960, 0, 4}},
        {{0, 4, 4}, {960, 4, 0}},
        {{0, 4, 4}, {1920, -2, 4}},
    };
    for (const auto& signatures : invalid) {
        const RenderSnapshot snapshot = makeSnapshot(signatures, 1920);
        const PreparedRenderer prepared(snapshot);
        CHECK(throwsInvalidArgument(
            [&] { click.prepare(snapshot, prepared.renderer, kSampleRate); }));
    }
    // Sanity: the same shape with valid values is accepted.
    {
        const RenderSnapshot snapshot = makeSnapshot({{0, 4, 4}, {960, 4, 4}}, 1920);
        const PreparedRenderer prepared(snapshot);
        CHECK(!throwsInvalidArgument(
            [&] { click.prepare(snapshot, prepared.renderer, kSampleRate); }));
    }

    // Non-positive sampleRate is rejected before the waveform is built.
    {
        const RenderSnapshot snapshot = makeSnapshot({{0, 4, 4}}, 1920);
        const PreparedRenderer prepared(snapshot);
        CHECK(throwsInvalidArgument([&] { click.prepare(snapshot, prepared.renderer, 0); }));
        CHECK(throwsInvalidArgument([&] { click.prepare(snapshot, prepared.renderer, -48000); }));
    }

    // An unprepared renderer propagates frameForTick's std::logic_error.
    {
        const RenderSnapshot snapshot = makeSnapshot({{0, 4, 4}}, 1920);
        Renderer unprepared(snapshot);
        CHECK(throwsPureLogicError([&] { click.prepare(snapshot, unprepared, kSampleRate); }));
    }

    // A failing prepare keeps the previously prepared click table usable, so a control
    // thread re-preparing the same object cannot leave it half-built.
    {
        const RenderSnapshot good = makeSnapshot({{0, 4, 4}}, 1920);
        const PreparedRenderer prepared(good);
        click.prepare(good, prepared.renderer, kSampleRate);
        click.reset(0);
        const RenderSnapshot bad = makeSnapshot({{0, 0, 4}}, 1920);
        CHECK(throwsInvalidArgument(
            [&] { click.prepare(bad, prepared.renderer, kSampleRate); }));
        const std::vector<float> afterFailed = renderClicks(click, 0, 1000, 256);
        for (std::size_t i = 0; i < 1000; ++i) {
            const double expected = i < clickFramesFor(kSampleRate)
                                        ? expectedClickSample(i, kClickStrongHz, kSampleRate)
                                        : 0.0;
            checkClose(leftAt(afterFailed, i), expected, 1e-6);
        }
    }

    // A successful re-prepare replaces the beat table and resets the cursor to the start.
    {
        const RenderSnapshot fourFour = makeSnapshot({{0, 4, 4}}, 1920);
        const PreparedRenderer fourFourPrepared(fourFour);
        click.prepare(fourFour, fourFourPrepared.renderer, kSampleRate);
        click.reset(24000);
        std::vector<float> consumed(100 * 2, 0.0f);
        click.mix(consumed.data(), 100, 24000);
        checkClose(leftAt(consumed, 12), expectedClickSample(12, kClickWeakHz, kSampleRate), 1e-6);

        const RenderSnapshot sixEight = makeSnapshot({{0, 6, 8}}, 2881);
        const PreparedRenderer sixEightPrepared(sixEight);
        click.prepare(sixEight, sixEightPrepared.renderer, kSampleRate);
        click.reset(0);
        const std::vector<float> out = renderClicks(click, 0, 12000 + 100, 256);
        checkFramesMatchOnsets(out, 0, {{0, kClickStrongHz}, {12000, kClickWeakHz}}, kSampleRate,
                               1e-5, "re-prepared 6/8");
    }
}

TEST_CASE(clickTrackUnpreparedResetAndMixAreNoOps) {
    ClickTrack click;
    click.reset(0);
    click.reset(std::numeric_limits<std::uint64_t>::max());
    std::vector<float> buffer(512 * 2, 0.125f);
    const std::vector<float> original = buffer;
    click.mix(buffer.data(), 512, 0);
    click.mix(buffer.data(), 512, 24000);
    click.mix(buffer.data(), 0, 0);
    CHECK(buffer == original);

    // Advancing through a window after reset(24000) consumes only beats in that window;
    // an earlier beat is never replayed later.
    const RenderSnapshot snapshot = makeSnapshot({{0, 4, 4}}, 1920);
    const PreparedRenderer prepared(snapshot);
    click.prepare(snapshot, prepared.renderer, kSampleRate);
    click.reset(24000);
    std::vector<float> later(100 * 2, 0.0f);
    click.mix(later.data(), 100, 24000);
    checkClose(leftAt(later, 12), expectedClickSample(12, kClickWeakHz, kSampleRate), 1e-6);
    std::vector<float> stale(100 * 2, 0.0f);
    click.mix(stale.data(), 100, 0);
    for (const float sample : stale) CHECK(sample == 0.0f);
}

TEST_CASE(clickTrackResetAndMixDoNotAllocate) {
    const RenderSnapshot normal = makeSnapshot({{0, 4, 4}}, 1920);
    const PreparedRenderer normalPrepared(normal);
    ClickTrack normalClick;
    normalClick.prepare(normal, normalPrepared.renderer, kSampleRate);

    const RenderSnapshot dense = makeSnapshot({{0, 4, 3840}}, 80);
    const PreparedRenderer densePrepared(dense);
    ClickTrack denseClick;
    denseClick.prepare(dense, densePrepared.renderer, kSampleRate);

    std::vector<float> window(512 * 2, 0.0f);
    std::vector<float> emptyWindow = window;

    // Self-check: a deliberate allocation while counting must be observed, otherwise
    // this test could pass with a broken hook.
    gAllocations.store(0, std::memory_order_relaxed);
    gCountAllocations.store(true, std::memory_order_relaxed);
    {
        std::vector<int> probe(16, 0);
        probe.push_back(1);
        CHECK(gAllocations.load(std::memory_order_relaxed) > 0);
        gAllocations.store(0, std::memory_order_relaxed);
    }
    for (std::uint64_t start = 0; start < 200000; start += 512) {
        if (start == 0 || start == 24000) normalClick.reset(start);
        normalClick.mix(window.data(), 512, start);
    }
    // Dense run exercises registration, dropping the 9th click, expiry removal and
    // retriggering after recovery.
    for (std::uint64_t start = 0; start < 4096; start += 512) {
        if (start == 0) denseClick.reset(start);
        denseClick.mix(window.data(), 512, start);
    }
    // Zero-frame mix, reset in the middle of a click, and reset past the end.
    normalClick.reset(100);
    normalClick.mix(window.data(), 0, 100);
    normalClick.reset(std::numeric_limits<std::uint64_t>::max());
    normalClick.mix(emptyWindow.data(), 0, 0);
    gCountAllocations.store(false, std::memory_order_relaxed);
    CHECK(gAllocations.load(std::memory_order_relaxed) == 0);
}
