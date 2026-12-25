#pragma once

#include "daw/engine/render_snapshot.hpp"
#include "daw/engine/renderer.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace daw::engine {

inline constexpr double kClickSeconds = 0.02;
inline constexpr double kClickAmplitude = 0.25;
inline constexpr double kClickStrongHz = 1500.0;
inline constexpr double kClickWeakHz = 1000.0;
inline constexpr std::size_t kMaxActiveClicks = 8;
inline constexpr std::size_t kMaxClicks = 1'000'000;

// Metronome click generator and mixer (docs/data-models.md 10.5). prepare() runs on the
// control thread and may allocate or throw; reset()/mix() run on the audio thread and
// must not allocate, lock, do I/O or throw.
class ClickTrack {
public:
    ClickTrack() = default;

    // Builds the beat table from snapshot.timeSignatures (normalized, first tick 0) and
    // the two click waveforms. Throws std::invalid_argument for a non-positive sampleRate,
    // a time signature with numerator/denominator below 1, or more than kMaxClicks beats;
    // propagates std::logic_error from renderer.frameForTick() when the renderer is not
    // prepared. A failed call leaves previously prepared state untouched.
    void prepare(const RenderSnapshot& snapshot, const Renderer& renderer, int sampleRate);

    // Points nextClick at the first beat with clickFrame >= frame and drops every click
    // currently sounding. No-op before prepare().
    void reset(std::uint64_t frame) noexcept;

    // Mixes clicks that start in or are still sounding during [startFrame, startFrame +
    // frames) into the interleaved stereo buffer. No-op before prepare().
    void mix(float* interleaved, std::size_t frames, std::uint64_t startFrame) noexcept;

private:
    struct Beat {
        std::uint64_t frame = 0;
        bool strong = false;
    };

    struct ActiveClick {
        std::uint64_t clickFrame = 0;
        bool strong = false;
    };

    bool prepared_ = false;
    std::size_t clickFrames_ = 0;
    std::vector<Beat> beats_;
    std::vector<float> strongWave_;
    std::vector<float> weakWave_;
    std::size_t nextClick_ = 0;
    std::array<ActiveClick, kMaxActiveClicks> active_{};
    std::size_t activeCount_ = 0;
};

}  // namespace daw::engine
