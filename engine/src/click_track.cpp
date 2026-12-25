#include "daw/engine/click_track.hpp"

#include "daw/core/document.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <stdexcept>

namespace daw::engine {
namespace {

core::Tick ticksPerBeat(int denominator) {
    // Integer division: denominators above 4 * PPQ degenerate to one tick per beat.
    return std::max<core::Tick>(1, static_cast<core::Tick>(core::kProjectPpq) * 4 / denominator);
}

std::vector<float> makeClickWave(double frequencyHz, std::size_t clickFrames, int sampleRate) {
    std::vector<float> wave(clickFrames);
    const double frames = static_cast<double>(clickFrames);
    for (std::size_t i = 0; i < clickFrames; ++i) {
        const double index = static_cast<double>(i);
        const double phase = 2.0 * std::numbers::pi * frequencyHz * index /
                             static_cast<double>(sampleRate);
        const double envelope = 1.0 - index / frames;
        wave[i] = static_cast<float>(kClickAmplitude * std::sin(phase) * envelope);
    }
    return wave;
}

}  // namespace

void ClickTrack::prepare(const RenderSnapshot& snapshot, const Renderer& renderer,
                         int sampleRate) {
    if (sampleRate <= 0) {
        throw std::invalid_argument("ClickTrack: sampleRate must be positive");
    }
    for (const core::TimeSignatureEvent& signature : snapshot.timeSignatures) {
        if (signature.numerator <= 0 || signature.denominator <= 0) {
            throw std::invalid_argument(
                "ClickTrack: time signature numerator and denominator must be positive");
        }
    }

    const core::Tick endTick = snapshot.endTick;
    const std::size_t signatureCount = snapshot.timeSignatures.size();

    // Estimate the beat count before allocating so a tiny beatTicks with a large endTick
    // cannot request a huge table. The loop below places beats with the same segment
    // bounds, so the estimate is exact.
    std::uint64_t estimate = 0;
    for (std::size_t i = 0; i < signatureCount; ++i) {
        const core::TimeSignatureEvent& signature = snapshot.timeSignatures[i];
        const core::Tick segStart = signature.tick;
        const core::Tick segEnd =
            i + 1 < signatureCount
                ? std::min(snapshot.timeSignatures[i + 1].tick, endTick)
                : endTick;
        if (segEnd <= segStart) continue;
        const core::Tick beatTicks = ticksPerBeat(signature.denominator);
        estimate += static_cast<std::uint64_t>((segEnd - segStart - 1) / beatTicks + 1);
        if (estimate > kMaxClicks) {
            throw std::invalid_argument("ClickTrack: projected click count exceeds kMaxClicks");
        }
    }

    std::vector<Beat> beats;
    beats.reserve(static_cast<std::size_t>(estimate));
    for (std::size_t i = 0; i < signatureCount; ++i) {
        const core::TimeSignatureEvent& signature = snapshot.timeSignatures[i];
        const core::Tick segStart = signature.tick;
        const core::Tick segEnd =
            i + 1 < signatureCount
                ? std::min(snapshot.timeSignatures[i + 1].tick, endTick)
                : endTick;
        if (segEnd <= segStart) continue;

        const core::Tick beatTicks = ticksPerBeat(signature.denominator);
        const core::Tick barTicks = static_cast<core::Tick>(signature.numerator) * beatTicks;
        const core::Tick segLen = segEnd - segStart;
        const core::Tick beatCount = (segLen - 1) / beatTicks + 1;
        for (core::Tick beat = 0; beat < beatCount; ++beat) {
            const core::Tick relativeTick = beat * beatTicks;
            const core::Tick tick = segStart + relativeTick;
            const bool strong = relativeTick % barTicks == 0;
            beats.push_back(Beat{renderer.frameForTick(tick), strong});
        }
    }

    const std::size_t clickFrames = static_cast<std::size_t>(
        std::llround(kClickSeconds * static_cast<double>(sampleRate)));
    std::vector<float> strongWave = makeClickWave(kClickStrongHz, clickFrames, sampleRate);
    std::vector<float> weakWave = makeClickWave(kClickWeakHz, clickFrames, sampleRate);

    // Commit only after everything succeeded so a throwing prepare() (for example an
    // unprepared renderer) keeps the previous click table usable.
    prepared_ = true;
    clickFrames_ = clickFrames;
    beats_ = std::move(beats);
    strongWave_ = std::move(strongWave);
    weakWave_ = std::move(weakWave);
    nextClick_ = 0;
    activeCount_ = 0;
}

void ClickTrack::reset(std::uint64_t frame) noexcept {
    if (!prepared_) return;
    const auto next = std::lower_bound(
        beats_.begin(), beats_.end(), frame,
        [](const Beat& beat, std::uint64_t value) { return beat.frame < value; });
    nextClick_ = static_cast<std::size_t>(next - beats_.begin());
    activeCount_ = 0;
}

void ClickTrack::mix(float* interleaved, std::size_t frames, std::uint64_t startFrame) noexcept {
    if (!prepared_) return;

    // Beats older than the window are skipped without being played.
    while (nextClick_ < beats_.size() && beats_[nextClick_].frame < startFrame) {
        ++nextClick_;
    }
    if (frames == 0) return;

    const std::uint64_t maxFrame = std::numeric_limits<std::uint64_t>::max();
    const std::uint64_t windowEnd =
        frames > maxFrame - startFrame ? maxFrame : startFrame + frames;

    // Register every beat starting in the window before mixing: a slot freed by an
    // expiry inside this window stays busy until the next mix() call (10.5).
    while (nextClick_ < beats_.size() && beats_[nextClick_].frame < windowEnd) {
        const Beat& beat = beats_[nextClick_];
        ++nextClick_;
        if (activeCount_ < kMaxActiveClicks) {
            active_[activeCount_] = ActiveClick{beat.frame, beat.strong};
            ++activeCount_;
        }
    }

    // Compact in place: clicks whose i >= clickFrames during this window are dropped.
    std::size_t write = 0;
    for (std::size_t slot = 0; slot < activeCount_; ++slot) {
        const ActiveClick click = active_[slot];
        const std::vector<float>& wave = click.strong ? strongWave_ : weakWave_;
        const std::uint64_t begin = std::max(startFrame, click.clickFrame);
        const std::uint64_t clickEnd =
            clickFrames_ > maxFrame - click.clickFrame ? maxFrame : click.clickFrame + clickFrames_;
        const std::uint64_t end = std::min(windowEnd, clickEnd);
        for (std::uint64_t frame = begin; frame < end; ++frame) {
            const std::size_t index = static_cast<std::size_t>(frame - startFrame) * 2;
            const float sample = wave[static_cast<std::size_t>(frame - click.clickFrame)];
            interleaved[index] += sample;
            interleaved[index + 1] += sample;
        }
        // end >= windowEnd is false only when the click expired inside the window.
        if (end >= windowEnd) {
            active_[write] = click;
            ++write;
        }
    }
    activeCount_ = write;
}

}  // namespace daw::engine
