#include "test_framework.hpp"

#include "daw/core/document.hpp"
#include "daw/engine/effects.hpp"
#include "daw/engine/render_snapshot.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace {

using namespace daw::core;
using namespace daw::engine;
using namespace daw::test;

constexpr int kSampleRate = 48000;

template <typename Fn>
std::string thrownMessage(Fn&& fn) {
    try {
        fn();
    } catch (const std::invalid_argument& error) {
        return error.what();
    }
    throw Failure("did not throw std::invalid_argument");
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
    for (auto& parameter : effect.parameters) {
        if (parameter.name == name) {
            parameter.value = value;
            return;
        }
    }
    throw Failure("unknown test parameter " + name);
}

Track makeTrack(std::string id) {
    Track track;
    track.id = std::move(id);
    track.name = "Track";
    return track;
}

Clip makeClip(std::string id, Tick startTick, Tick lengthTicks) {
    Clip clip;
    clip.id = std::move(id);
    clip.startTick = startTick;
    clip.lengthTicks = lengthTicks;
    return clip;
}

Project makeProject() {
    Project project;
    project.tempoMap = {{0, 500000}};
    project.timeSignatures = {{0, 4, 4}};
    return project;
}

// ---------------------------------------------------------------------------
// Hand-written 15.3 reference DSP used only for assertions.

struct EqBandState {
    double x1 = 0.0;
    double x2 = 0.0;
    double y1 = 0.0;
    double y2 = 0.0;
};

struct EqCoeffs {
    double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
    bool identity = true;
};

struct EqReference {
    std::array<EqCoeffs, 3> bands{};
    std::array<std::array<EqBandState, 2>, 3> state{};

    EqReference(double lowGain, double lowFreq, double midGain, double midFreq, double midQ,
                double highGain, double highFreq, double fs = 48000.0) {
        auto store = [&](int index, double b0, double b1, double b2, double a0, double a1,
                         double a2, bool identity) {
            if (identity) {
                bands[index] = EqCoeffs{};
                return;
            }
            bands[index].b0 = b0 / a0;
            bands[index].b1 = b1 / a0;
            bands[index].b2 = b2 / a0;
            bands[index].a1 = a1 / a0;
            bands[index].a2 = a2 / a0;
            bands[index].identity = false;
        };
        const double pi = std::numbers::pi;
        {
            const double A = std::pow(10.0, lowGain / 40.0);
            const double w0 = 2.0 * pi * lowFreq / fs;
            const double c = std::cos(w0);
            const double s = std::sin(w0);
            const double alpha = s / 2.0 * std::sqrt(2.0);
            const double sq = std::sqrt(A);
            const double b0 = A * ((A + 1) - (A - 1) * c + 2 * sq * alpha);
            const double b1 = 2 * A * ((A - 1) - (A + 1) * c);
            const double b2 = A * ((A + 1) - (A - 1) * c - 2 * sq * alpha);
            const double a0 = (A + 1) + (A - 1) * c + 2 * sq * alpha;
            const double a1 = -2 * ((A - 1) + (A + 1) * c);
            const double a2 = (A + 1) + (A - 1) * c - 2 * sq * alpha;
            store(0, b0, b1, b2, a0, a1, a2, lowGain == 0.0);
        }
        {
            const double A = std::pow(10.0, midGain / 40.0);
            const double w0 = 2.0 * pi * midFreq / fs;
            const double c = std::cos(w0);
            const double s = std::sin(w0);
            const double alpha = s / (2.0 * midQ);
            store(1, 1 + alpha * A, -2 * c, 1 - alpha * A, 1 + alpha / A, -2 * c,
                  1 - alpha / A, midGain == 0.0);
        }
        {
            const double A = std::pow(10.0, highGain / 40.0);
            const double w0 = 2.0 * pi * highFreq / fs;
            const double c = std::cos(w0);
            const double s = std::sin(w0);
            const double alpha = s / 2.0 * std::sqrt(2.0);
            const double sq = std::sqrt(A);
            const double b0 = A * ((A + 1) + (A - 1) * c + 2 * sq * alpha);
            const double b1 = -2 * A * ((A - 1) + (A + 1) * c);
            const double b2 = A * ((A + 1) + (A - 1) * c - 2 * sq * alpha);
            const double a0 = (A + 1) - (A - 1) * c + 2 * sq * alpha;
            const double a1 = 2 * ((A - 1) - (A + 1) * c);
            const double a2 = (A + 1) - (A - 1) * c - 2 * sq * alpha;
            store(2, b0, b1, b2, a0, a1, a2, highGain == 0.0);
        }
    }

    double processChannel(int channel, double x) {
        for (int band = 0; band < 3; ++band) {
            const EqCoeffs& c = bands[band];
            if (c.identity) continue;
            EqBandState& s = state[band][channel];
            const double y = c.b0 * x + c.b1 * s.x1 + c.b2 * s.x2 - c.a1 * s.y1 - c.a2 * s.y2;
            s.x2 = s.x1;
            s.x1 = x;
            s.y2 = s.y1;
            s.y1 = y;
            x = y;
        }
        return x;
    }

    void process(double& left, double& right) {
        left = processChannel(0, left);
        right = processChannel(1, right);
    }
};

struct CompressorReference {
    double thresholdDb, ratio, makeupDb, attackCoef, releaseCoef;
    double gainDb = 0.0;

    CompressorReference(double threshold, double ratioValue, double makeup, double attackMs,
                        double releaseMs, double fs = 48000.0)
        : thresholdDb(threshold),
          ratio(ratioValue),
          makeupDb(makeup),
          attackCoef(std::exp(-1.0 / (attackMs * 0.001 * fs))),
          releaseCoef(std::exp(-1.0 / (releaseMs * 0.001 * fs))) {}

    void process(double& left, double& right) {
        const double peak = std::max(std::fabs(left), std::fabs(right));
        const double peakDb = 20.0 * std::log10(std::max(peak, 1e-9));
        const double over = peakDb - thresholdDb;
        const double targetDb = over > 0.0 ? -over * (1.0 - 1.0 / ratio) : 0.0;
        const double coef = targetDb < gainDb ? attackCoef : releaseCoef;
        gainDb = targetDb + coef * (gainDb - targetDb);
        const double g = std::pow(10.0, (gainDb + makeupDb) / 20.0);
        left = left * g;
        right = right * g;
    }
};

struct ReverbReference {
    std::array<std::array<std::vector<double>, 4>, 2> combBuf;
    std::array<std::array<std::vector<double>, 2>, 2> apBuf;
    std::array<std::array<std::size_t, 4>, 2> combIdx{};
    std::array<std::array<std::size_t, 2>, 2> apIdx{};
    std::array<std::array<double, 4>, 2> store{};
    double roomFeedback, damping, mix, wet1, wet2;

    ReverbReference(double roomSize, double dampingValue, double mixValue, double width,
                    double fs = 48000.0)
        : roomFeedback(0.7 + 0.28 * roomSize),
          damping(dampingValue),
          mix(mixValue),
          wet1(width / 2.0 + 0.5),
          wet2((1.0 - width) / 2.0) {
        const double combBase[4] = {1116, 1188, 1277, 1356};
        const double apBase[2] = {556, 441};
        for (int ch = 0; ch < 2; ++ch) {
            const double offset = ch == 0 ? 0.0 : 23.0;
            for (int i = 0; i < 4; ++i) {
                combBuf[ch][i].assign(
                    std::max<std::size_t>(
                        1, static_cast<std::size_t>(std::floor((combBase[i] + offset) * fs / 44100.0))),
                    0.0);
            }
            for (int i = 0; i < 2; ++i) {
                apBuf[ch][i].assign(
                    std::max<std::size_t>(
                        1, static_cast<std::size_t>(std::floor((apBase[i] + offset) * fs / 44100.0))),
                    0.0);
            }
        }
    }

    void process(double& left, double& right) {
        const double inputs[2] = {left * 0.015, right * 0.015};
        double wet[2];
        for (int ch = 0; ch < 2; ++ch) {
            double sum = 0.0;
            for (int i = 0; i < 4; ++i) {
                auto& buf = combBuf[ch][i];
                const double out = buf[combIdx[ch][i]];
                store[ch][i] = out * (1.0 - damping) + store[ch][i] * damping;
                buf[combIdx[ch][i]] = inputs[ch] + store[ch][i] * roomFeedback;
                combIdx[ch][i] = (combIdx[ch][i] + 1) % buf.size();
                sum += out;
            }
            double signal = sum;
            for (int i = 0; i < 2; ++i) {
                auto& buf = apBuf[ch][i];
                const double bufout = buf[apIdx[ch][i]];
                const double out = -signal + bufout;
                buf[apIdx[ch][i]] = signal + bufout * 0.5;
                apIdx[ch][i] = (apIdx[ch][i] + 1) % buf.size();
                signal = out;
            }
            wet[ch] = signal;
        }
        const double outL = wet1 * wet[0] + wet2 * wet[1];
        const double outR = wet1 * wet[1] + wet2 * wet[0];
        left = (1.0 - mix) * left + mix * outL;
        right = (1.0 - mix) * right + mix * outR;
    }
};

std::vector<double> testSignal(std::size_t count) {
    std::vector<double> samples(count);
    for (std::size_t i = 0; i < count; ++i) {
        const double t = static_cast<double>(i);
        samples[i] = 0.6 * std::sin(0.017 * t) + 0.25 * std::sin(0.31 * t + 1.0) +
                     0.1 * std::cos(1.7 * t);
    }
    return samples;
}

// ---------------------------------------------------------------------------
// Snapshot model and validation

TEST_CASE(snapshotEffectsDefaultEmptyAndAggregateInitStaysValid) {
    const RenderTrack track{};
    CHECK(track.effects.empty());

    Project project = makeProject();
    project.tracks.push_back(makeTrack("t1"));
    const RenderSnapshot snapshot = buildRenderSnapshot(project);
    CHECK(snapshot.tracks.size() == 1);
    CHECK(snapshot.tracks[0].effects.empty());
}

TEST_CASE(snapshotEffectsCopiedInOriginalOrderBothOverloads) {
    Project project = makeProject();
    Track track = makeTrack("t1");
    track.effects = {makeEffect("f9", EffectKind::Delay), makeEffect("f2", EffectKind::Compressor)};
    project.tracks.push_back(track);

    const RenderSnapshot plain = buildRenderSnapshot(project);
    const AudioSourceTable emptyTable;
    const RenderSnapshot withTable = buildRenderSnapshot(project, emptyTable);
    for (const RenderSnapshot* snapshot : {&plain, &withTable}) {
        CHECK(snapshot->tracks.size() == 1);
        CHECK(snapshot->tracks[0].effects.size() == 2);
        CHECK(snapshot->tracks[0].effects[0].id == "f9");
        CHECK(snapshot->tracks[0].effects[0].kind == EffectKind::Delay);
        CHECK(snapshot->tracks[0].effects[1].id == "f2");
        CHECK(snapshot->tracks[0].effects[1].kind == EffectKind::Compressor);
        CHECK((snapshot->tracks[0].effects == track.effects));
    }
    CHECK(plain.endTick == 0);
    CHECK(withTable.endTick == 0);
}

TEST_CASE(snapshotEffectValidationMessages) {
    auto withEffect = [](Effect effect) {
        Project project = makeProject();
        Track track = makeTrack("t1");
        track.effects = {std::move(effect)};
        project.tracks.push_back(track);
        return project;
    };

    // Unknown parameter name and empty name.
    {
        Effect effect = makeEffect("f5", EffectKind::Delay);
        effect.parameters[1].name = "bogus";
        const Project project = withEffect(effect);
        CHECK(thrownMessage([&] { buildRenderSnapshot(project); }) ==
              "render snapshot: effect 'f5' has invalid parameters");
    }
    {
        Effect effect = makeEffect("f5", EffectKind::Delay);
        effect.parameters[0].name.clear();
        const Project project = withEffect(effect);
        CHECK(thrownMessage([&] { buildRenderSnapshot(project); }) ==
              "render snapshot: effect 'f5' has invalid parameters");
    }
    // Duplicate name: every name and value is individually valid, so only step 3 fails.
    {
        Effect effect = makeEffect("f5", EffectKind::Delay);
        effect.parameters = {{"feedback", 0.3}, {"feedback", 0.2}, {"mix", 0.5}};
        const Project project = withEffect(effect);
        CHECK(thrownMessage([&] { buildRenderSnapshot(project); }) ==
              "render snapshot: effect 'f5' has invalid parameters");
    }
    // Unsorted names (all names and values individually valid).
    {
        Effect effect = makeEffect("f5", EffectKind::Delay);
        effect.parameters = {{"mix", 0.5}, {"delayMs", 250.0}, {"feedback", 0.3}};
        const Project project = withEffect(effect);
        CHECK(thrownMessage([&] { buildRenderSnapshot(project); }) ==
              "render snapshot: effect 'f5' has invalid parameters");
    }
    // Missing parameter.
    {
        Effect effect = makeEffect("f5", EffectKind::Delay);
        effect.parameters.pop_back();
        const Project project = withEffect(effect);
        CHECK(thrownMessage([&] { buildRenderSnapshot(project); }) ==
              "render snapshot: effect 'f5' has invalid parameters");
    }
    // Non-finite and out-of-range values.
    for (double bad : {std::numeric_limits<double>::quiet_NaN(),
                       std::numeric_limits<double>::infinity(),
                       -std::numeric_limits<double>::infinity(), -0.1, 1.1}) {
        Effect effect = makeEffect("f5", EffectKind::Delay);
        setParam(effect, "mix", bad);
        const Project project = withEffect(effect);
        CHECK(thrownMessage([&] { buildRenderSnapshot(project); }) ==
              "render snapshot: effect 'f5' parameter 'mix' is out of range");
    }
}

TEST_CASE(snapshotEffectValidationOrder) {
    // Per-parameter name then value: parameter 0 has a valid name with an out-of-range value
    // and parameter 1 has an invalid name; the value error on parameter 0 wins.
    {
        Effect effect = makeEffect("f1", EffectKind::Delay);
        effect.parameters[0].value = 0.0;  // delayMs = 0 is below min 1.0
        effect.parameters[1].name = "bogus";
        Project project = makeProject();
        Track track = makeTrack("t1");
        track.effects = {effect};
        project.tracks.push_back(track);
        CHECK(thrownMessage([&] { buildRenderSnapshot(project); }) ==
              "render snapshot: effect 'f1' parameter 'delayMs' is out of range");
    }
    // Step 2 runs fully before step 3: an out-of-range value on a later parameter beats a
    // duplicate name appearing earlier in the table.
    {
        Effect effect = makeEffect("f1", EffectKind::Delay);
        effect.parameters = {{"feedback", 0.3}, {"feedback", 0.2}, {"mix", 2.0}};
        Project project = makeProject();
        Track track = makeTrack("t1");
        track.effects = {effect};
        project.tracks.push_back(track);
        CHECK(thrownMessage([&] { buildRenderSnapshot(project); }) ==
              "render snapshot: effect 'f1' parameter 'mix' is out of range");
    }
    // Effects within a track follow chain order.
    {
        Effect first = makeEffect("f1", EffectKind::Delay);
        setParam(first, "mix", 5.0);
        Effect second = makeEffect("f2", EffectKind::Delay);
        second.parameters[0].name = "bogus";
        Project project = makeProject();
        Track track = makeTrack("t1");
        track.effects = {first, second};
        project.tracks.push_back(track);
        CHECK(thrownMessage([&] { buildRenderSnapshot(project); }) ==
              "render snapshot: effect 'f1' parameter 'mix' is out of range");
    }
    // Tracks are validated in order.
    {
        Project project = makeProject();
        Track first = makeTrack("t1");
        Effect badFirst = makeEffect("f1", EffectKind::Reverb);
        badFirst.parameters[0].name = "bogus";
        first.effects = {badFirst};
        Track second = makeTrack("t2");
        Effect badSecond = makeEffect("f2", EffectKind::Reverb);
        setParam(badSecond, "width", 3.0);
        second.effects = {badSecond};
        project.tracks = {first, second};
        CHECK(thrownMessage([&] { buildRenderSnapshot(project); }) ==
              "render snapshot: effect 'f1' has invalid parameters");
    }
}

TEST_CASE(snapshotEffectInvalidKindEnumIsInvalidParameters) {
    Project project = makeProject();
    Track track = makeTrack("t1");
    Effect effect = makeEffect("f7", EffectKind::Eq);
    effect.kind = static_cast<EffectKind>(9);
    track.effects = {effect};
    project.tracks.push_back(track);
    CHECK(thrownMessage([&] { buildRenderSnapshot(project); }) ==
          "render snapshot: effect 'f7' has invalid parameters");
}

TEST_CASE(snapshotEffectValidationRunsAfterTrackFieldsAndBeforeClips) {
    // Track gain error wins over effects error.
    {
        Project project = makeProject();
        Track track = makeTrack("t1");
        track.gain = std::numeric_limits<double>::quiet_NaN();
        Effect bad = makeEffect("f1", EffectKind::Delay);
        bad.parameters[0].name = "bogus";
        track.effects = {bad};
        project.tracks.push_back(track);
        CHECK(thrownMessage([&] { buildRenderSnapshot(project); }) ==
              "track 0 gain must be finite");
    }
    // Track instrument error wins over effects error.
    {
        Project project = makeProject();
        Track track = makeTrack("t1");
        track.instrument = Instrument{"builtin.unknown", "default"};
        Effect bad = makeEffect("f1", EffectKind::Delay);
        bad.parameters[0].name = "bogus";
        track.effects = {bad};
        project.tracks.push_back(track);
        CHECK(thrownMessage([&] { buildRenderSnapshot(project); }) ==
              "track 0 uses unknown instrument 'builtin.unknown' / preset 'default'");
    }
    // Effects error wins over the track's clip errors (control event channel here).
    {
        Project project = makeProject();
        Track track = makeTrack("t1");
        Effect bad = makeEffect("f1", EffectKind::Delay);
        bad.parameters[0].name = "bogus";
        track.effects = {bad};
        Clip clip = makeClip("c1", 0, 960);
        clip.controlEvents.push_back(
            ControlEvent{"e1", 0, ControlEventType::ControlChange, 99, 7, 64, 0});
        track.clips = {clip};
        project.tracks.push_back(track);
        CHECK(thrownMessage([&] { buildRenderSnapshot(project); }) ==
              "render snapshot: effect 'f1' has invalid parameters");
    }
    // Effects error wins over audio clip resolution errors.
    {
        Project project = makeProject();
        Track track = makeTrack("t1");
        Effect bad = makeEffect("f1", EffectKind::Reverb);
        setParam(bad, "mix", 9.0);
        track.effects = {bad};
        Clip clip = makeClip("c1", 0, 960);
        clip.kind = ClipKind::Audio;
        clip.sourceId = "missing-source";
        track.clips = {clip};
        project.tracks.push_back(track);
        const AudioSourceTable table;
        CHECK(thrownMessage([&] { buildRenderSnapshot(project, table); }) ==
              "render snapshot: effect 'f1' parameter 'mix' is out of range");
    }
}

TEST_CASE(snapshotEffectsValidOnUnvalidatedProject) {
    Project project = makeProject();
    Track track = makeTrack("bad-track-id");
    track.effects = {makeEffect("bad-effect-id", EffectKind::Eq)};
    Clip clip = makeClip("bad-clip-id", 0, 960);
    clip.notes.push_back(Note{"bad-note-id", 60, 100, 0, 0, 480});
    track.clips = {clip};
    project.tracks.push_back(track);
    const RenderSnapshot snapshot = buildRenderSnapshot(project);
    CHECK(snapshot.tracks.size() == 1);
    CHECK(snapshot.tracks[0].effects.size() == 1);
    CHECK(snapshot.events.size() == 2);
}

// ---------------------------------------------------------------------------
// Validation helpers

TEST_CASE(effectValidationHelpersMessagesAndPrefixes) {
    const Effect valid = makeEffect("f3", EffectKind::Delay);
    validateEffectParameters(valid, "render snapshot: ");
    validateEffect(valid, "RenderSnapshot: ");

    Effect badName = valid;
    badName.parameters[0].name = "bogus";
    CHECK(thrownMessage([&] { validateEffectParameters(badName, "render snapshot: "); }) ==
          "render snapshot: effect 'f3' has invalid parameters");
    CHECK(thrownMessage([&] { validateEffect(badName, "RenderSnapshot: "); }) ==
          "RenderSnapshot: effect 'f3' has invalid parameters");

    Effect badValue = valid;
    setParam(badValue, "feedback", 2.0);
    CHECK(thrownMessage([&] { validateEffectParameters(badValue, "render snapshot: "); }) ==
          "render snapshot: effect 'f3' parameter 'feedback' is out of range");
    CHECK(thrownMessage([&] { validateEffect(badValue, "RenderSnapshot: "); }) ==
          "RenderSnapshot: effect 'f3' parameter 'feedback' is out of range");

    Effect unknownKind = valid;
    unknownKind.kind = static_cast<EffectKind>(9);
    CHECK(thrownMessage([&] { validateEffect(unknownKind, "RenderSnapshot: "); }) ==
          "RenderSnapshot: effect 'f3' has unknown kind");
    // Snapshot-side validation has no unknown-kind message: folded into invalid parameters.
    CHECK(thrownMessage([&] { validateEffectParameters(unknownKind, "render snapshot: "); }) ==
          "render snapshot: effect 'f3' has invalid parameters");
}

TEST_CASE(effectProcessorDefaultsAndTraits) {
    static_assert(!std::is_copy_constructible_v<EffectProcessor>);
    static_assert(!std::is_copy_assignable_v<EffectProcessor>);
    static_assert(std::is_nothrow_move_constructible_v<EffectProcessor>);
    static_assert(std::is_nothrow_move_assignable_v<EffectProcessor>);

    EffectProcessor processor;
    CHECK(processor.kind() == EffectKind::Eq);
    CHECK(processor.bypassed());
    double left = 0.25;
    double right = -0.5;
    processor.process(left, right);
    CHECK(left == 0.25);
    CHECK(right == -0.5);
    processor.reset();  // no-op on an empty processor
}

TEST_CASE(effectProcessorPrepareRejectsBadSampleRate) {
    EffectProcessor processor;
    const Effect effect = makeEffect("f1", EffectKind::Delay);
    CHECK(thrownMessage([&] { processor.prepare(effect, 0, "RenderSnapshot: "); }) ==
          "RenderSnapshot: sampleRate must be positive");
}

// ---------------------------------------------------------------------------
// EQ

TEST_CASE(eqAllZeroGainsIsBitExactPassthrough) {
    const Effect effect = makeEffect("f1", EffectKind::Eq);
    EffectProcessor processor;
    processor.prepare(effect, kSampleRate, "RenderSnapshot: ");

    std::vector<double> inputs = testSignal(400);
    inputs[0] = 1.0;
    for (double sample : inputs) {
        double left = sample;
        double right = -sample;
        processor.process(left, right);
        CHECK(left == sample);
        CHECK(right == -sample);
    }
}

TEST_CASE(eqLowShelfSixDbBoostsLowFrequency) {
    Effect effect = makeEffect("f1", EffectKind::Eq);
    setParam(effect, "lowGainDb", 6.0);
    setParam(effect, "lowFreqHz", 120.0);
    EffectProcessor processor;
    processor.prepare(effect, kSampleRate, "RenderSnapshot: ");

    // 20 Hz sits deep in the low shelf's +6 dB region; measure peak amplitude over the
    // last full period instead of a single sample.
    const int frames = 48000;
    const double omega = 2.0 * std::numbers::pi * 20.0 / kSampleRate;
    double peakOut = 0.0;
    for (int i = 0; i < frames; ++i) {
        const double x = std::sin(omega * i);
        double left = x;
        double right = x;
        processor.process(left, right);
        if (i >= frames - 2400) peakOut = std::max(peakOut, std::fabs(left));
    }
    const double gainDb = 20.0 * std::log10(peakOut);
    CHECK(std::fabs(gainDb - 6.0) < 0.02);
}

TEST_CASE(eqMatchesReferenceForAllThreeBands) {
    const double lowGain = 5.0, lowFreq = 180.0;
    const double midGain = -4.0, midFreq = 900.0, midQ = 1.7;
    const double highGain = 3.5, highFreq = 5000.0;

    Effect effect = makeEffect("f1", EffectKind::Eq);
    setParam(effect, "lowGainDb", lowGain);
    setParam(effect, "lowFreqHz", lowFreq);
    setParam(effect, "midGainDb", midGain);
    setParam(effect, "midFreqHz", midFreq);
    setParam(effect, "midQ", midQ);
    setParam(effect, "highGainDb", highGain);
    setParam(effect, "highFreqHz", highFreq);

    EffectProcessor processor;
    processor.prepare(effect, kSampleRate, "RenderSnapshot: ");
    EqReference reference(lowGain, lowFreq, midGain, midFreq, midQ, highGain, highFreq);

    const std::vector<double> signal = testSignal(2000);
    for (std::size_t i = 0; i < signal.size(); ++i) {
        double left = signal[i];
        double right = -0.5 * signal[i] + 0.1;
        double refLeft = left;
        double refRight = right;
        processor.process(left, right);
        reference.process(refLeft, refRight);
        CHECK(std::fabs(left - refLeft) < 1e-12);
        CHECK(std::fabs(right - refRight) < 1e-12);
    }
}

TEST_CASE(eqMidQOnlyAffectsPeakBand) {
    auto run = [](double midQ, double midGain) {
        Effect effect = makeEffect("f1", EffectKind::Eq);
        setParam(effect, "lowGainDb", 4.0);
        setParam(effect, "highGainDb", -3.0);
        setParam(effect, "midGainDb", midGain);
        setParam(effect, "midQ", midQ);
        EffectProcessor processor;
        processor.prepare(effect, kSampleRate, "RenderSnapshot: ");
        std::vector<double> outputs;
        for (double sample : testSignal(200)) {
            double left = sample;
            double right = sample;
            processor.process(left, right);
            outputs.push_back(left);
        }
        return outputs;
    };

    // With midGainDb == 0 the peak band is an identity band, so midQ cannot matter.
    const std::vector<double> flatLowQ = run(0.3, 0.0);
    const std::vector<double> flatHighQ = run(8.0, 0.0);
    CHECK(flatLowQ == flatHighQ);

    // With a non-zero peak gain, midQ sharpens/changes the peak response.
    const std::vector<double> peakedLowQ = run(0.3, 6.0);
    const std::vector<double> peakedHighQ = run(8.0, 6.0);
    bool differs = false;
    for (std::size_t i = 0; i < peakedLowQ.size(); ++i) {
        if (std::fabs(peakedLowQ[i] - peakedHighQ[i]) > 1e-6) differs = true;
    }
    CHECK(differs);
}

// ---------------------------------------------------------------------------
// Compressor

Effect makeCompressor(double thresholdDb, double ratio, double makeupDb, double attackMs,
                      double releaseMs) {
    Effect effect = makeEffect("f1", EffectKind::Compressor);
    setParam(effect, "thresholdDb", thresholdDb);
    setParam(effect, "ratio", ratio);
    setParam(effect, "makeupGainDb", makeupDb);
    setParam(effect, "attackMs", attackMs);
    setParam(effect, "releaseMs", releaseMs);
    return effect;
}

TEST_CASE(compressorSteadyStateMatches157Example) {
    const Effect effect = makeCompressor(-18.0, 4.0, 0.0, 10.0, 100.0);
    EffectProcessor processor;
    processor.prepare(effect, kSampleRate, "RenderSnapshot: ");
    CompressorReference reference(-18.0, 4.0, 0.0, 10.0, 100.0);

    double left = 0.0;
    double right = 0.0;
    for (int i = 0; i < 48000; ++i) {
        left = 0.5;
        right = 0.5;
        double refLeft = 0.5;
        double refRight = 0.5;
        processor.process(left, right);
        reference.process(refLeft, refRight);
    }
    const double gain = left / 0.5;
    const double gainDb = 20.0 * std::log10(gain);
    CHECK(std::fabs(reference.gainDb - (-8.98455)) < 1e-4);
    CHECK(std::fabs(gainDb - (-8.98455)) < 1e-4);
    CHECK(std::fabs(gain - 0.355445) < 1e-4);
    CHECK(std::fabs(left - 0.17772) < 1e-4);
    CHECK(std::fabs(right - left) < 1e-15);
}

TEST_CASE(compressorFirstFrameFollowsAttackFormula) {
    const Effect effect = makeCompressor(-18.0, 4.0, 0.0, 10.0, 100.0);
    EffectProcessor processor;
    processor.prepare(effect, kSampleRate, "RenderSnapshot: ");

    const double targetDb = -(-6.020599913279624 + 18.0) * (1.0 - 0.25);
    const double attackCoef = std::exp(-1.0 / (10.0 * 0.001 * kSampleRate));
    const double firstGainDb = targetDb + attackCoef * (0.0 - targetDb);
    const double expected = 0.5 * std::pow(10.0, firstGainDb / 20.0);

    double left = 0.5;
    double right = 0.5;
    processor.process(left, right);
    CHECK(std::fabs(left - expected) < 1e-12);
    CHECK(std::fabs(right - expected) < 1e-12);
}

TEST_CASE(compressorRatioOneNeverCompresses) {
    const Effect effect = makeCompressor(-18.0, 1.0, 0.0, 10.0, 100.0);
    EffectProcessor processor;
    processor.prepare(effect, kSampleRate, "RenderSnapshot: ");
    for (double sample : testSignal(500)) {
        double left = sample;
        double right = -sample * 0.5;
        processor.process(left, right);
        CHECK(left == sample);
        CHECK(right == -sample * 0.5);
    }
}

TEST_CASE(compressorMakeupOnlyScalesOutput) {
    const Effect dryEffect = makeCompressor(-24.0, 6.0, 0.0, 5.0, 80.0);
    const Effect makeupEffect = makeCompressor(-24.0, 6.0, 9.0, 5.0, 80.0);
    EffectProcessor dry;
    EffectProcessor made;
    dry.prepare(dryEffect, kSampleRate, "RenderSnapshot: ");
    made.prepare(makeupEffect, kSampleRate, "RenderSnapshot: ");

    const double factor = std::pow(10.0, 9.0 / 20.0);
    for (double sample : testSignal(1000)) {
        double dryLeft = sample, dryRight = 0.5 * sample;
        double madeLeft = sample, madeRight = 0.5 * sample;
        dry.process(dryLeft, dryRight);
        made.process(madeLeft, madeRight);
        CHECK(std::fabs(madeLeft - dryLeft * factor) < 1e-12);
        CHECK(std::fabs(madeRight - dryRight * factor) < 1e-12);
    }
}

TEST_CASE(compressorAttackReleaseDirectionsAndSampleRate) {
    // Attack when the target is below the current gain; release when it rises back.
    const Effect fastAttack = makeCompressor(-24.0, 8.0, 0.0, 1.0, 200.0);
    const Effect slowAttack = makeCompressor(-24.0, 8.0, 0.0, 50.0, 200.0);
    EffectProcessor fast, slow;
    fast.prepare(fastAttack, kSampleRate, "RenderSnapshot: ");
    slow.prepare(slowAttack, kSampleRate, "RenderSnapshot: ");

    // Loud transient followed by silence: the slow attack compresses less on frame 0.
    double fastLeft = 0.9, fastRight = 0.9, slowLeft = 0.9, slowRight = 0.9;
    fast.process(fastLeft, fastRight);
    slow.process(slowLeft, slowRight);
    CHECK(fastLeft < slowLeft);

    // Drive both to the same steady state, then release with a quiet signal.
    Effect processorA = makeCompressor(-24.0, 8.0, 0.0, 1.0, 20.0);
    Effect processorB = makeCompressor(-24.0, 8.0, 0.0, 1.0, 500.0);
    EffectProcessor shortRelease, longRelease;
    shortRelease.prepare(processorA, kSampleRate, "RenderSnapshot: ");
    longRelease.prepare(processorB, kSampleRate, "RenderSnapshot: ");
    for (int i = 0; i < 2000; ++i) {
        double l = 0.9, r = 0.9;
        double l2 = 0.9, r2 = 0.9;
        shortRelease.process(l, r);
        longRelease.process(l2, r2);
    }
    // Quiet frame: both release toward 0 dB; the shorter release recovers more.
    double shortL = 0.02, shortR = 0.02, longL = 0.02, longR = 0.02;
    shortRelease.process(shortL, shortR);
    longRelease.process(longL, longR);
    // Output gain after release: compare outputs against reference on the same frame.
    CompressorReference refShort(-24.0, 8.0, 0.0, 1.0, 20.0);
    CompressorReference refLong(-24.0, 8.0, 0.0, 1.0, 500.0);
    for (int i = 0; i < 2000; ++i) {
        double l = 0.9, r = 0.9;
        double l2 = 0.9, r2 = 0.9;
        refShort.process(l, r);
        refLong.process(l2, r2);
    }
    double refShortL = 0.02, refShortR = 0.02, refLongL = 0.02, refLongR = 0.02;
    refShort.process(refShortL, refShortR);
    refLong.process(refLongL, refLongR);
    CHECK(std::fabs(shortL - refShortL) < 1e-12);
    CHECK(std::fabs(longL - refLongL) < 1e-12);
    // Release direction: from a compressed state the quiet frame moves the gain back up.
    // Both shorten the gap to the target; the shorter release closes more of it.
    CompressorReference probeShort(-24.0, 8.0, 0.0, 1.0, 20.0);
    CompressorReference probeLong(-24.0, 8.0, 0.0, 1.0, 500.0);
    for (int i = 0; i < 2000; ++i) {
        double l = 0.9, r = 0.9;
        double l2 = 0.9, r2 = 0.9;
        probeShort.process(l, r);
        probeLong.process(l2, r2);
    }
    const double beforeShort = probeShort.gainDb;
    const double beforeLong = probeLong.gainDb;
    double ps = 0.02, pr = 0.02, pl = 0.02, pqr = 0.02;
    probeShort.process(ps, pr);
    probeLong.process(pl, pqr);
    CHECK(probeShort.gainDb > beforeShort);
    CHECK(probeLong.gainDb > beforeLong);
    // Same reasoning through the processors themselves: each processor's release frame
    // output matches the reference fed the same loud prelude and quiet frame.
    EffectProcessor releaseShort, releaseLong;
    releaseShort.prepare(processorA, kSampleRate, "RenderSnapshot: ");
    releaseLong.prepare(processorB, kSampleRate, "RenderSnapshot: ");
    for (int i = 0; i < 2000; ++i) {
        double l = 0.9, r = 0.9;
        double l2 = 0.9, r2 = 0.9;
        releaseShort.process(l, r);
        releaseLong.process(l2, r2);
    }
    double sl = 0.02, sr = 0.02, ll = 0.02, lr = 0.02;
    releaseShort.process(sl, sr);
    releaseLong.process(ll, lr);
    CHECK(std::fabs(sl - 0.02 * std::pow(10.0, probeShort.gainDb / 20.0)) < 1e-12);
    CHECK(std::fabs(ll - 0.02 * std::pow(10.0, probeLong.gainDb / 20.0)) < 1e-12);
    // The 20 ms release coef (0.99896) is smaller than the 500 ms one (0.99996), so one
    // frame moves the short-release processor further toward the target gain.
    CHECK(sl > ll);

    // Coefficients depend on the sample rate: same settings at 96 kHz attack slower per
    // frame because exp(-1/(ms*fs)) is closer to 1.
    const Effect effect = makeCompressor(-24.0, 8.0, 0.0, 10.0, 100.0);
    EffectProcessor at48, at96;
    at48.prepare(effect, 48000, "RenderSnapshot: ");
    at96.prepare(effect, 96000, "RenderSnapshot: ");
    double l48 = 0.9, r48 = 0.9, l96 = 0.9, r96 = 0.9;
    at48.process(l48, r48);
    at96.process(l96, r96);
    CHECK(l48 < l96);
}

TEST_CASE(compressorSharesGainAcrossChannels) {
    const Effect effect = makeCompressor(-18.0, 4.0, 0.0, 10.0, 100.0);
    EffectProcessor processor;
    processor.prepare(effect, kSampleRate, "RenderSnapshot: ");
    CompressorReference reference(-18.0, 4.0, 0.0, 10.0, 100.0);

    // Frame 0: loud left triggers gain reduction; right is silent.
    double left = 0.8, right = 0.0;
    double refLeft = 0.8, refRight = 0.0;
    processor.process(left, right);
    reference.process(refLeft, refRight);
    CHECK(std::fabs(left - refLeft) < 1e-12);

    // Frame 1: right carries signal and must use the gain state set by the left channel.
    left = 0.0;
    right = 0.5;
    refLeft = 0.0;
    refRight = 0.5;
    processor.process(left, right);
    reference.process(refLeft, refRight);
    CHECK(std::fabs(right - refRight) < 1e-12);
    // The right channel is attenuated by the gain set from the previous frame's peak.
    CHECK(right < 0.5);
}

// ---------------------------------------------------------------------------
// Delay

Effect makeDelay(double delayMs, double feedback, double mix) {
    Effect effect = makeEffect("f1", EffectKind::Delay);
    setParam(effect, "delayMs", delayMs);
    setParam(effect, "feedback", feedback);
    setParam(effect, "mix", mix);
    return effect;
}

TEST_CASE(delayImpulseMatches157Example) {
    const Effect effect = makeDelay(10.0, 0.5, 1.0);
    EffectProcessor processor;
    processor.prepare(effect, kSampleRate, "RenderSnapshot: ");

    std::vector<double> leftOut(2000, 0.0);
    std::vector<double> rightOut(2000, 0.0);
    for (int i = 0; i < 2000; ++i) {
        double left = i == 0 ? 1.0 : 0.0;
        double right = left;
        processor.process(left, right);
        leftOut[static_cast<std::size_t>(i)] = left;
        rightOut[static_cast<std::size_t>(i)] = right;
    }
    CHECK(leftOut[0] == 0.0);
    CHECK(leftOut[480] == 1.0);
    CHECK(leftOut[960] == 0.5);
    CHECK(leftOut[1440] == 0.25);
    CHECK(rightOut[480] == 1.0);
    CHECK(rightOut[960] == 0.5);
    for (int i = 0; i < 2000; ++i) {
        if (i == 0 || i == 480 || i == 960 || i == 1440 || i == 1920) continue;
        // Echoes at 1920 (1/8) and later are outside the window; all other frames are zero.
        CHECK(leftOut[static_cast<std::size_t>(i)] == 0.0);
    }
}

TEST_CASE(delayMixZeroIsDryAndMixOneIsWet) {
    const Effect dryEffect = makeDelay(10.0, 0.5, 0.0);
    EffectProcessor dry;
    dry.prepare(dryEffect, kSampleRate, "RenderSnapshot: ");
    for (double sample : testSignal(1000)) {
        double left = sample;
        double right = -sample;
        dry.process(left, right);
        CHECK(left == sample);
        CHECK(right == -sample);
    }

    const Effect wetEffect = makeDelay(10.0, 0.0, 1.0);
    EffectProcessor wet;
    wet.prepare(wetEffect, kSampleRate, "RenderSnapshot: ");
    // mix 1 with no feedback puts the input at frame D and nothing elsewhere.
    std::vector<double> outputs;
    for (int i = 0; i < 600; ++i) {
        double left = i == 3 ? 0.75 : 0.0;
        double right = left;
        wet.process(left, right);
        outputs.push_back(left);
        CHECK(right == left);
    }
    for (int i = 0; i < 600; ++i) {
        const double expected = i == 3 + 480 ? 0.75 : 0.0;
        CHECK(outputs[static_cast<std::size_t>(i)] == expected);
    }
}

TEST_CASE(delayChannelsAreIndependent) {
    const Effect effect = makeDelay(10.0, 0.5, 0.5);
    EffectProcessor processor;
    processor.prepare(effect, kSampleRate, "RenderSnapshot: ");

    std::vector<double> leftImpulse(1000, 0.0);
    std::vector<double> rightImpulse(1000, 0.0);
    for (int i = 0; i < 1000; ++i) {
        double left = i == 0 ? 1.0 : 0.0;
        double right = i == 7 ? -0.5 : 0.0;
        processor.process(left, right);
        leftImpulse[static_cast<std::size_t>(i)] = left;
        rightImpulse[static_cast<std::size_t>(i)] = right;
    }
    // mix 0.5: dry 0.5 at frame 0, then wet echoes 0.5*1, 0.5*0.5, ...
    CHECK(leftImpulse[0] == 0.5);
    CHECK(leftImpulse[480] == 0.5);
    CHECK(leftImpulse[960] == 0.25);
    // Right has no left bleed: silent until its own input at frame 7.
    for (int i = 0; i < 7; ++i) CHECK(rightImpulse[static_cast<std::size_t>(i)] == 0.0);
    CHECK(rightImpulse[7] == -0.25);
    CHECK(rightImpulse[7 + 480] == -0.25);
    CHECK(rightImpulse[7 + 960] == -0.125);
}

TEST_CASE(delayBoundaryDelayTimesAndSampleRate) {
    // delayMs 1 at 48 kHz: D = 48 frames.
    {
        Effect effect = makeDelay(1.0, 0.0, 1.0);
        EffectProcessor processor;
        processor.prepare(effect, kSampleRate, "RenderSnapshot: ");
        for (int i = 0; i < 100; ++i) {
            double left = i == 0 ? 1.0 : 0.0;
            double right = left;
            processor.process(left, right);
            CHECK(left == (i == 48 ? 1.0 : 0.0));
        }
    }
    // delayMs 2000 at 48 kHz: D = 96000 frames (the full ring buffer), no out-of-bounds.
    {
        Effect effect = makeDelay(2000.0, 0.0, 1.0);
        EffectProcessor processor;
        processor.prepare(effect, kSampleRate, "RenderSnapshot: ");
        double lastLeft = 0.0;
        for (int i = 0; i <= 96000; ++i) {
            double left = i == 0 ? 1.0 : 0.0;
            double right = left;
            processor.process(left, right);
            if (i == 95999) CHECK(left == 0.0);
            if (i == 96000) lastLeft = left;
        }
        CHECK(lastLeft == 1.0);
    }
    // 44100 Hz: delayMs 10 -> D = llround(441) = 441 frames.
    {
        Effect effect = makeDelay(10.0, 0.0, 1.0);
        EffectProcessor processor;
        processor.prepare(effect, 44100, "RenderSnapshot: ");
        double at441 = 0.0;
        for (int i = 0; i <= 441; ++i) {
            double left = i == 0 ? 1.0 : 0.0;
            double right = left;
            processor.process(left, right);
            if (i == 441) at441 = left;
        }
        CHECK(at441 == 1.0);
    }
}

// ---------------------------------------------------------------------------
// Reverb

Effect makeReverb(double roomSize, double damping, double mix, double width) {
    Effect effect = makeEffect("f1", EffectKind::Reverb);
    setParam(effect, "roomSize", roomSize);
    setParam(effect, "damping", damping);
    setParam(effect, "mix", mix);
    setParam(effect, "width", width);
    return effect;
}

TEST_CASE(reverbImpulseMatchesReferenceAndFirstArrival) {
    const Effect effect = makeReverb(0.5, 0.0, 1.0, 1.0);
    EffectProcessor processor;
    processor.prepare(effect, kSampleRate, "RenderSnapshot: ");
    ReverbReference reference(0.5, 0.0, 1.0, 1.0);

    const int frames = 5000;
    int firstLeft = -1;
    int firstRight = -1;
    for (int i = 0; i < frames; ++i) {
        double left = i == 0 ? 1.0 : 0.0;
        double right = left;
        double refLeft = left;
        double refRight = right;
        processor.process(left, right);
        reference.process(refLeft, refRight);
        CHECK(std::fabs(left - refLeft) < 1e-12);
        CHECK(std::fabs(right - refRight) < 1e-12);
        if (firstLeft < 0 && left != 0.0) firstLeft = i;
        if (firstRight < 0 && right != 0.0) firstRight = i;
        // The right channel's own comb delays are 25 frames longer than the left's.
        if (i < 1214) CHECK(left == 0.0);
        if (i < 1239) CHECK(right == 0.0);
    }
    CHECK(firstLeft == 1214);
    CHECK(firstRight == 1239);
}

TEST_CASE(reverbZeroInputZeroOutput) {
    const Effect effect = makeReverb(0.8, 0.4, 0.7, 0.6);
    EffectProcessor processor;
    processor.prepare(effect, kSampleRate, "RenderSnapshot: ");
    for (int i = 0; i < 5000; ++i) {
        double left = 0.0;
        double right = 0.0;
        processor.process(left, right);
        CHECK(left == 0.0);
        CHECK(right == 0.0);
    }
}

TEST_CASE(reverbWidthZeroBlendsBothOutputsEqual) {
    const Effect wider = makeReverb(0.5, 0.0, 1.0, 1.0);
    const Effect mono = makeReverb(0.5, 0.0, 1.0, 0.0);
    EffectProcessor wideProc, monoProc;
    wideProc.prepare(wider, kSampleRate, "RenderSnapshot: ");
    monoProc.prepare(mono, kSampleRate, "RenderSnapshot: ");

    bool wideDiffers = false;
    for (int i = 0; i < 3000; ++i) {
        double wl = i == 0 ? 1.0 : 0.0, wr = wl;
        double ml = wl, mr = wr;
        wideProc.process(wl, wr);
        monoProc.process(ml, mr);
        CHECK(ml == mr);
        if (wl != wr) wideDiffers = true;
    }
    CHECK(wideDiffers);
}

TEST_CASE(reverbDampingRoomSizeAndMixShapeOutput) {
    // mix 0 passes the input through with zero wet contribution.
    {
        const Effect effect = makeReverb(0.5, 0.2, 0.0, 1.0);
        EffectProcessor processor;
        processor.prepare(effect, kSampleRate, "RenderSnapshot: ");
        for (double sample : testSignal(300)) {
            double left = sample;
            double right = -sample;
            processor.process(left, right);
            CHECK(left == sample);
            CHECK(right == -sample);
        }
    }
    // Non-zero damping, roomSize and fractional mix match the reference.
    {
        const double roomSize = 0.8, damping = 0.35, mix = 0.45, width = 0.25;
        const Effect effect = makeReverb(roomSize, damping, mix, width);
        EffectProcessor processor;
        processor.prepare(effect, kSampleRate, "RenderSnapshot: ");
        ReverbReference reference(roomSize, damping, mix, width);
        for (double sample : testSignal(3000)) {
            double left = sample;
            double right = 0.3 * sample + 0.05;
            double refLeft = left;
            double refRight = right;
            processor.process(left, right);
            reference.process(refLeft, refRight);
            CHECK(std::fabs(left - refLeft) < 1e-12);
            CHECK(std::fabs(right - refRight) < 1e-12);
        }
    }
    // Larger roomSize and more damping both change the tail (reference confirms direction).
    auto tailEnergy = [](double roomSize, double damping) {
        const Effect effect = makeReverb(roomSize, damping, 1.0, 1.0);
        EffectProcessor processor;
        processor.prepare(effect, kSampleRate, "RenderSnapshot: ");
        double energy = 0.0;
        for (int i = 0; i < 20000; ++i) {
            double left = i == 0 ? 1.0 : 0.0;
            double right = left;
            processor.process(left, right);
            if (i > 2000) energy += left * left + right * right;
        }
        return energy;
    };
    CHECK(tailEnergy(0.9, 0.0) > tailEnergy(0.2, 0.0));
    CHECK(tailEnergy(0.6, 0.0) > tailEnergy(0.6, 0.8));
}

// ---------------------------------------------------------------------------
// Bypass, reset, failed prepare, moves

TEST_CASE(effectBypassLeavesInputAndStateUntouched) {
    Effect effect = makeDelay(10.0, 0.5, 1.0);
    effect.enabled = false;
    EffectProcessor processor;
    processor.prepare(effect, kSampleRate, "RenderSnapshot: ");
    CHECK(processor.kind() == EffectKind::Delay);
    CHECK(processor.bypassed());

    // Processing loud samples while bypassed must not advance the delay line.
    for (int i = 0; i < 600; ++i) {
        double left = 0.9;
        double right = -0.9;
        processor.process(left, right);
        CHECK(left == 0.9);
        CHECK(right == -0.9);
    }

    // The tail from the bypassed processor's never-used buffers is silent too.
    for (int i = 0; i < 1000; ++i) {
        double left = 0.0;
        double right = 0.0;
        processor.process(left, right);
        CHECK(left == 0.0);
        CHECK(right == 0.0);
    }

    // A stateful effect that was bypassed keeps its initial state: compressing then
    // releasing matches a freshly prepared processor.
    Effect compressor = makeCompressor(-18.0, 4.0, 0.0, 10.0, 100.0);
    compressor.enabled = false;
    EffectProcessor bypassedComp;
    bypassedComp.prepare(compressor, kSampleRate, "RenderSnapshot: ");
    for (int i = 0; i < 100; ++i) {
        double left = 2.0;
        double right = 2.0;
        bypassedComp.process(left, right);
        CHECK(left == 2.0);
        CHECK(right == 2.0);
    }
    // Re-enable via prepare (same id/params), then verify the first frame follows the
    // first-frame attack formula from gainDb == 0.
    compressor.enabled = true;
    bypassedComp.prepare(compressor, kSampleRate, "RenderSnapshot: ");
    const double targetDb = -(-6.020599913279624 + 18.0) * (1.0 - 0.25);
    const double attackCoef = std::exp(-1.0 / (10.0 * 0.001 * kSampleRate));
    const double expected = 0.5 * std::pow(10.0, (targetDb + attackCoef * (0.0 - targetDb)) / 20.0);
    double left = 0.5;
    double right = 0.5;
    bypassedComp.process(left, right);
    CHECK(std::fabs(left - expected) < 1e-12);
}

TEST_CASE(effectResetRestoresFreshPreparedState) {
    const std::vector<Effect> effects = {
        makeEffect("f1", EffectKind::Eq),
        makeCompressor(-24.0, 6.0, 3.0, 5.0, 50.0),
        makeDelay(10.0, 0.4, 0.6),
        makeReverb(0.6, 0.3, 0.5, 0.8),
    };
    for (Effect effect : effects) {
        if (effect.kind == EffectKind::Eq) {
            setParam(effect, "lowGainDb", 4.0);
            setParam(effect, "midGainDb", -3.0);
            setParam(effect, "highGainDb", 2.0);
        }
        EffectProcessor processor;
        processor.prepare(effect, kSampleRate, "RenderSnapshot: ");
        EffectProcessor fresh;
        fresh.prepare(effect, kSampleRate, "RenderSnapshot: ");

        for (double sample : testSignal(1500)) {
            double left = sample, right = -sample;
            processor.process(left, right);
        }
        processor.reset();

        for (double sample : testSignal(500)) {
            double a = sample, b = -sample;
            double c = sample, d = -sample;
            processor.process(a, b);
            fresh.process(c, d);
            CHECK(a == c);
            CHECK(b == d);
        }
    }
}

TEST_CASE(effectFailedPrepareKeepsPreviousState) {
    Effect delay = makeDelay(10.0, 0.5, 1.0);
    EffectProcessor processor;
    processor.prepare(delay, kSampleRate, "RenderSnapshot: ");

    // Advance the delay line so its state is non-trivial.
    for (int i = 0; i < 100; ++i) {
        double left = 0.2;
        double right = -0.2;
        processor.process(left, right);
    }

    Effect bad = makeDelay(10.0, 0.5, 1.0);
    setParam(bad, "mix", 3.0);
    CHECK(thrownMessage([&] { processor.prepare(bad, kSampleRate, "RenderSnapshot: "); }) ==
          "RenderSnapshot: effect 'f1' parameter 'mix' is out of range");
    CHECK(processor.kind() == EffectKind::Delay);
    CHECK(!processor.bypassed());

    // Output continues exactly as an uninterrupted reference would.
    EffectProcessor reference;
    reference.prepare(delay, kSampleRate, "RenderSnapshot: ");
    for (int i = 0; i < 100; ++i) {
        double left = 0.2;
        double right = -0.2;
        reference.process(left, right);
    }
    for (int i = 0; i < 700; ++i) {
        double left = 0.2, right = -0.2;
        double refLeft = 0.2, refRight = -0.2;
        processor.process(left, right);
        reference.process(refLeft, refRight);
        CHECK(left == refLeft);
        CHECK(right == refRight);
    }

    // Failed prepare with unknown kind also leaves state alone.
    Effect unknown = makeEffect("f9", EffectKind::Reverb);
    unknown.kind = static_cast<EffectKind>(9);
    CHECK(thrownMessage([&] { processor.prepare(unknown, kSampleRate, "RenderSnapshot: "); }) ==
          "RenderSnapshot: effect 'f9' has unknown kind");
    CHECK(processor.kind() == EffectKind::Delay);
}

TEST_CASE(effectProcessorMovePreservesState) {
    const Effect effect = makeDelay(10.0, 0.5, 1.0);
    EffectProcessor original;
    original.prepare(effect, kSampleRate, "RenderSnapshot: ");
    EffectProcessor reference;
    reference.prepare(effect, kSampleRate, "RenderSnapshot: ");

    for (int i = 0; i < 200; ++i) {
        double left = i == 5 ? 1.0 : 0.0;
        double right = left;
        double refLeft = left, refRight = right;
        original.process(left, right);
        reference.process(refLeft, refRight);
    }
    EffectProcessor moved(std::move(original));
    CHECK(moved.kind() == EffectKind::Delay);
    for (int i = 0; i < 1000; ++i) {
        double left = 0.0, right = 0.0;
        double refLeft = 0.0, refRight = 0.0;
        moved.process(left, right);
        reference.process(refLeft, refRight);
        CHECK(left == refLeft);
        CHECK(right == refRight);
    }
    EffectProcessor assigned;
    assigned = std::move(moved);
    CHECK(assigned.kind() == EffectKind::Delay);
    // Move assignment must keep the delay line state like the moved-from processor did.
    for (int i = 0; i < 1000; ++i) {
        double left = 0.0, right = 0.0;
        double refLeft = 0.0, refRight = 0.0;
        assigned.process(left, right);
        reference.process(refLeft, refRight);
        CHECK(left == refLeft);
        CHECK(right == refRight);
    }
}


// ---------------------------------------------------------------------------
// v0.9.2 FR-7: eq band frequencies validated against the render sample rate

TEST_CASE(effectProcessorEqRejectsBandFrequenciesAtOrAboveNyquist) {
    const auto accepts = [](EffectProcessor& processor, const Effect& effect, int sampleRate,
                            const std::string& prefix) {
        try {
            processor.prepare(effect, sampleRate, prefix);
        } catch (const std::invalid_argument&) {
            return false;
        }
        return true;
    };

    // 16 kHz: Fs/2 = 8000. A non-identity high shelf at 12000 Hz (inside the static
    // 1000..16000 table) is rejected with the sample-rate message and the caller's prefix.
    {
        Effect effect = makeEffect("f2", EffectKind::Eq);
        setParam(effect, "highFreqHz", 12000.0);
        setParam(effect, "highGainDb", 6.0);
        EffectProcessor processor;
        CHECK(thrownMessage([&] { processor.prepare(effect, 16000, "RenderSnapshot: "); }) ==
              "RenderSnapshot: effect 'f2' parameter 'highFreqHz' is out of range for sampleRate");
        // The message uses the prefix passed to prepare().
        CHECK(thrownMessage([&] { processor.prepare(effect, 16000, "X: "); }) ==
              "X: effect 'f2' parameter 'highFreqHz' is out of range for sampleRate");
        // Exact boundary Fs/2 (8000) and just above are rejected; 7999 is accepted.
        setParam(effect, "highFreqHz", 8000.0);
        CHECK(thrownMessage([&] { processor.prepare(effect, 16000, "RenderSnapshot: "); }) ==
              "RenderSnapshot: effect 'f2' parameter 'highFreqHz' is out of range for sampleRate");
        setParam(effect, "highFreqHz", 8001.0);
        CHECK(thrownMessage([&] { processor.prepare(effect, 16000, "RenderSnapshot: "); }) ==
              "RenderSnapshot: effect 'f2' parameter 'highFreqHz' is out of range for sampleRate");
        setParam(effect, "highFreqHz", 7999.0);
        CHECK(accepts(processor, effect, 16000, "RenderSnapshot: "));
        // 48 kHz: every legal static frequency is below 24000, so the static max passes.
        setParam(effect, "highFreqHz", 16000.0);
        CHECK(accepts(processor, effect, 48000, "RenderSnapshot: "));
        // ... while 16 kHz still rejects the static max when the band is active.
        CHECK(!accepts(processor, effect, 16000, "RenderSnapshot: "));
    }
    // midFreqHz at 16 kHz: 8000 (Fs/2) rejected, 7999 accepted.
    {
        Effect effect = makeEffect("f2", EffectKind::Eq);
        setParam(effect, "midFreqHz", 8000.0);
        setParam(effect, "midGainDb", 4.0);
        EffectProcessor processor;
        CHECK(thrownMessage([&] { processor.prepare(effect, 16000, "RenderSnapshot: "); }) ==
              "RenderSnapshot: effect 'f2' parameter 'midFreqHz' is out of range for sampleRate");
        setParam(effect, "midFreqHz", 7999.0);
        CHECK(accepts(processor, effect, 16000, "RenderSnapshot: "));
    }
    // lowFreqHz static max 2000 is below 16 kHz Nyquist (accepted) and violates at 4 kHz.
    {
        Effect effect = makeEffect("f2", EffectKind::Eq);
        setParam(effect, "lowFreqHz", 2000.0);
        setParam(effect, "lowGainDb", 4.0);
        EffectProcessor processor;
        CHECK(accepts(processor, effect, 16000, "RenderSnapshot: "));
        CHECK(thrownMessage([&] { processor.prepare(effect, 4000, "RenderSnapshot: "); }) ==
              "RenderSnapshot: effect 'f2' parameter 'lowFreqHz' is out of range for sampleRate");
        setParam(effect, "lowFreqHz", 1999.0);
        CHECK(accepts(processor, effect, 4000, "RenderSnapshot: "));
    }
    // Multiple violators report low before mid before high.
    {
        Effect effect = makeEffect("f2", EffectKind::Eq);
        setParam(effect, "lowFreqHz", 500.0);
        setParam(effect, "lowGainDb", 3.0);
        setParam(effect, "midFreqHz", 1000.0);
        setParam(effect, "midGainDb", 3.0);
        setParam(effect, "highFreqHz", 6000.0);
        setParam(effect, "highGainDb", 3.0);
        EffectProcessor processor;
        // 1 kHz: all three bands violate; low is reported first.
        CHECK(thrownMessage([&] { processor.prepare(effect, 1000, "RenderSnapshot: "); }) ==
              "RenderSnapshot: effect 'f2' parameter 'lowFreqHz' is out of range for sampleRate");
        // 1.5 kHz: low (500) passes while mid (1000 >= 750) and high (6000) violate; mid wins.
        CHECK(thrownMessage([&] { processor.prepare(effect, 1500, "RenderSnapshot: "); }) ==
              "RenderSnapshot: effect 'f2' parameter 'midFreqHz' is out of range for sampleRate");
        // 4 kHz: low (500) and mid (1000) pass; high (6000) violates.
        CHECK(thrownMessage([&] { processor.prepare(effect, 4000, "RenderSnapshot: "); }) ==
              "RenderSnapshot: effect 'f2' parameter 'highFreqHz' is out of range for sampleRate");
        // 8 kHz: low and mid pass, high (6000 > 4000) violates.
        CHECK(thrownMessage([&] { processor.prepare(effect, 8000, "RenderSnapshot: "); }) ==
              "RenderSnapshot: effect 'f2' parameter 'highFreqHz' is out of range for sampleRate");
        // 16 kHz: all three pass.
        CHECK(accepts(processor, effect, 16000, "RenderSnapshot: "));
    }
    // Mid exactly at Fs/2 while low passes: 500 Hz low and 1000 Hz mid at 2000 Hz.
    {
        Effect effect = makeEffect("f2", EffectKind::Eq);
        setParam(effect, "lowFreqHz", 500.0);
        setParam(effect, "lowGainDb", 3.0);
        setParam(effect, "midFreqHz", 1000.0);
        setParam(effect, "midGainDb", 3.0);
        setParam(effect, "highFreqHz", 6000.0);
        setParam(effect, "highGainDb", 3.0);
        EffectProcessor processor;
        CHECK(thrownMessage([&] { processor.prepare(effect, 2000, "RenderSnapshot: "); }) ==
              "RenderSnapshot: effect 'f2' parameter 'midFreqHz' is out of range for sampleRate");
    }
    // Identity bands (gain 0) are never frequency-checked, even above Fs/2.
    {
        Effect effect = makeEffect("f2", EffectKind::Eq);
        setParam(effect, "highFreqHz", 12000.0);
        setParam(effect, "highGainDb", 0.0);
        EffectProcessor processor;
        CHECK(accepts(processor, effect, 16000, "RenderSnapshot: "));
        setParam(effect, "highFreqHz", 16000.0);  // static max still passes while identity
        CHECK(accepts(processor, effect, 16000, "RenderSnapshot: "));
        setParam(effect, "midFreqHz", 8000.0);  // mid stays identity (default gain 0)
        CHECK(accepts(processor, effect, 16000, "RenderSnapshot: "));
        // Enabling the band makes the same frequency violate.
        setParam(effect, "highGainDb", 1.0);
        CHECK(thrownMessage([&] { processor.prepare(effect, 16000, "RenderSnapshot: "); }) ==
              "RenderSnapshot: effect 'f2' parameter 'highFreqHz' is out of range for sampleRate");
    }
    // Three zero gains: any legal static frequency passes, even all three above Fs/2.
    {
        Effect effect = makeEffect("f2", EffectKind::Eq);
        setParam(effect, "lowFreqHz", 2000.0);
        setParam(effect, "midFreqHz", 1000.0);
        setParam(effect, "highFreqHz", 6000.0);
        EffectProcessor processor;
        CHECK(accepts(processor, effect, 1000, "RenderSnapshot: "));
    }
    // The static 15.2 table still runs first: highFreqHz above 16000 reports the existing
    // "out of range" message, not the sample-rate one, and any static error anywhere in
    // the table wins over a sample-rate violation.
    {
        Effect effect = makeEffect("f2", EffectKind::Eq);
        setParam(effect, "highFreqHz", 20000.0);
        setParam(effect, "highGainDb", 6.0);
        EffectProcessor processor;
        CHECK(thrownMessage([&] { processor.prepare(effect, 16000, "RenderSnapshot: "); }) ==
              "RenderSnapshot: effect 'f2' parameter 'highFreqHz' is out of range");
        setParam(effect, "highFreqHz", 12000.0);
        setParam(effect, "lowGainDb", 30.0);
        CHECK(thrownMessage([&] { processor.prepare(effect, 16000, "RenderSnapshot: "); }) ==
              "RenderSnapshot: effect 'f2' parameter 'lowGainDb' is out of range");
        // Same precedence with the static error on a different band from the violation.
        setParam(effect, "lowGainDb", 0.0);
        setParam(effect, "midFreqHz", 20000.0);
        setParam(effect, "midGainDb", 3.0);
        CHECK(thrownMessage([&] { processor.prepare(effect, 16000, "RenderSnapshot: "); }) ==
              "RenderSnapshot: effect 'f2' parameter 'midFreqHz' is out of range");
    }
    // A failed sample-rate prepare keeps the previously prepared configuration.
    {
        Effect valid = makeEffect("f2", EffectKind::Eq);
        setParam(valid, "midGainDb", 3.0);
        EffectProcessor processor;
        processor.prepare(valid, kSampleRate, "RenderSnapshot: ");
        EffectProcessor reference;
        reference.prepare(valid, kSampleRate, "RenderSnapshot: ");

        Effect bad = makeEffect("f2", EffectKind::Eq);
        setParam(bad, "highFreqHz", 12000.0);
        setParam(bad, "highGainDb", 6.0);
        CHECK(thrownMessage([&] { processor.prepare(bad, 16000, "RenderSnapshot: "); }) ==
              "RenderSnapshot: effect 'f2' parameter 'highFreqHz' is out of range for sampleRate");
        CHECK(processor.kind() == EffectKind::Eq);
        CHECK(!processor.bypassed());
        for (double sample : testSignal(200)) {
            double left = sample, right = -sample;
            double refLeft = sample, refRight = -sample;
            processor.process(left, right);
            reference.process(refLeft, refRight);
            CHECK(left == refLeft);
            CHECK(right == refRight);
        }
    }
}

TEST_CASE(eqAt16kHighShelfImpulseStaysFinite) {
    // Regression for issue #128 item 7: at 16 kHz, highFreqHz = 12000 was inside the
    // static table and the RBJ coefficients overflowed to non-finite output by sample 829.
    // A valid 16 kHz high shelf (7000 Hz < Fs/2) must stay finite and bounded for a unit
    // impulse.
    Effect effect = makeEffect("f2", EffectKind::Eq);
    setParam(effect, "highFreqHz", 7000.0);
    setParam(effect, "highGainDb", 6.0);
    EffectProcessor processor;
    processor.prepare(effect, 16000, "RenderSnapshot: ");

    double peak = 0.0;
    bool finite = true;
    for (int i = 0; i < 4096; ++i) {
        double left = i == 0 ? 0.1 : 0.0;
        double right = left;
        processor.process(left, right);
        finite = finite && std::isfinite(left) && std::isfinite(right);
        peak = std::max({peak, std::fabs(left), std::fabs(right)});
    }
    CHECK(finite);
    CHECK(peak < 10.0);
    CHECK(peak > 0.05);
}
}  // namespace
