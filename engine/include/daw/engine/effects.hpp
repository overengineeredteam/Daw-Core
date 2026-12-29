#pragma once

#include "daw/core/document.hpp"

#include <array>
#include <cstddef>
#include <string>
#include <vector>

namespace daw::engine {

// Validates one Effect's parameter table using the engine-side messages (docs/data-models.md
// 15.5): names / order / completeness report "has invalid parameters", while non-finite or
// out-of-range values report "parameter '<name>' is out of range". Checks run in the same
// order as the core validator: per-parameter name then value, then duplicate/order, then
// missing entries, stopping at the first error.
void validateEffectParameters(const core::Effect& effect, const std::string& prefix);

// Same as validateEffectParameters plus a static_cast range guard for EffectKind, for
// callers that accept hand-built snapshots (Renderer::prepare). Snapshot building calls
// validateEffectParameters directly because an invalid enum there folds into "invalid
// parameters" (docs/data-models.md 15.5).
void validateEffect(const core::Effect& effect, const std::string& prefix);

// Per-track-instance effect state machine (docs/data-models.md 15.3). prepare() may
// allocate and throw on the control thread; process() and reset() run on the audio thread
// and never allocate, lock, do I/O or throw.
class EffectProcessor {
public:
    EffectProcessor() = default;
    ~EffectProcessor() = default;
    EffectProcessor(const EffectProcessor&) = delete;
    EffectProcessor& operator=(const EffectProcessor&) = delete;
    // Renderer stores vectors of EffectProcessor and reallocates them in prepare(); the
    // moves must be noexcept so growing those vectors cannot throw on the audio thread.
    EffectProcessor(EffectProcessor&&) noexcept = default;
    EffectProcessor& operator=(EffectProcessor&&) noexcept = default;

    // Builds coefficients and buffers for the given sample rate and resets all state.
    // On failure the previous configuration stays intact.
    void prepare(const core::Effect& effect, int sampleRate, const std::string& prefix);

    // Resets state to its prepared initial values without reallocating.
    void reset() noexcept;

    // Processes one stereo sample in place. A bypassed effect leaves the sample and its
    // state untouched.
    void process(double& left, double& right) noexcept;

    core::EffectKind kind() const noexcept;
    bool bypassed() const noexcept;

private:
    static constexpr std::size_t kEqBands = 3;
    static constexpr std::size_t kEqChannels = 2;
    static constexpr std::size_t kReverbCombs = 4;
    static constexpr std::size_t kReverbAllpasses = 2;
    static constexpr std::size_t kReverbChannels = 2;

    struct BiquadCoefs {
        // Normalized biquad coefficients; identity bands have identity = true and leave
        // their history untouched so they stay bit-exact passthrough.
        double b0 = 1.0;
        double b1 = 0.0;
        double b2 = 0.0;
        double a1 = 0.0;
        double a2 = 0.0;
        bool identity = true;
    };

    struct BiquadState {
        double x1 = 0.0;
        double x2 = 0.0;
        double y1 = 0.0;
        double y2 = 0.0;
    };

    struct Comb {
        std::vector<double> buffer;
        std::size_t index = 0;
        double store = 0.0;
    };

    struct Allpass {
        std::vector<double> buffer;
        std::size_t index = 0;
    };

    core::EffectKind kind_ = core::EffectKind::Eq;
    bool bypassed_ = true;

    // eq: coefficients are fixed in prepare(); history is per band and per channel (15.3).
    std::array<BiquadCoefs, kEqBands> eqCoefs_{};
    std::array<std::array<BiquadState, kEqChannels>, kEqBands> eqState_{};

    // compressor
    double compressorThresholdDb_ = 0.0;
    double compressorRatio_ = 1.0;
    double compressorMakeupGainDb_ = 0.0;
    double compressorAttackCoef_ = 0.0;
    double compressorReleaseCoef_ = 0.0;
    double compressorGainDb_ = 0.0;

    // delay: one ring buffer and write pointer per channel (15.3)
    std::array<std::vector<double>, kEqChannels> delayBuffers_{};
    std::array<std::size_t, kEqChannels> delayWrite_{};
    std::size_t delayMaxFrames_ = 1;
    std::size_t delayFrames_ = 1;
    double delayFeedback_ = 0.0;
    double delayMix_ = 0.0;

    // reverb
    std::array<std::array<Comb, kReverbCombs>, kReverbChannels> reverbCombs_{};
    std::array<std::array<Allpass, kReverbAllpasses>, kReverbChannels> reverbAllpasses_{};
    double reverbRoomFeedback_ = 0.0;
    double reverbDamping_ = 0.0;
    double reverbMix_ = 0.0;
    double reverbWet1_ = 0.0;
    double reverbWet2_ = 0.0;
};

}  // namespace daw::engine
