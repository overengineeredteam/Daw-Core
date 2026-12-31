#include "daw/engine/effects.hpp"

#include <cmath>
#include <cstddef>
#include <numbers>
#include <stdexcept>
#include <string>
#include <utility>

namespace daw::engine {
namespace {

double requireParameter(const core::Effect& effect, const char* name) {
    for (const auto& parameter : effect.parameters) {
        if (parameter.name == name) return parameter.value;
    }
    // validateEffectParameters ran first, so a missing entry is unreachable.
    throw std::logic_error("missing validated effect parameter");
}

struct ShelfCoefs {
    double b0;
    double b1;
    double b2;
    double a0;
    double a1;
    double a2;
};

ShelfCoefs lowShelfCoefs(double gainDb, double freqHz, double sampleRate) {
    const double bigA = std::pow(10.0, gainDb / 40.0);
    const double w0 = 2.0 * std::numbers::pi * freqHz / sampleRate;
    const double c = std::cos(w0);
    const double s = std::sin(w0);
    const double alpha = s / 2.0 * std::sqrt(2.0);
    const double sqrtA = std::sqrt(bigA);
    return ShelfCoefs{
        bigA * ((bigA + 1.0) - (bigA - 1.0) * c + 2.0 * sqrtA * alpha),
        2.0 * bigA * ((bigA - 1.0) - (bigA + 1.0) * c),
        bigA * ((bigA + 1.0) - (bigA - 1.0) * c - 2.0 * sqrtA * alpha),
        (bigA + 1.0) + (bigA - 1.0) * c + 2.0 * sqrtA * alpha,
        -2.0 * ((bigA - 1.0) + (bigA + 1.0) * c),
        (bigA + 1.0) + (bigA - 1.0) * c - 2.0 * sqrtA * alpha,
    };
}

ShelfCoefs highShelfCoefs(double gainDb, double freqHz, double sampleRate) {
    const double bigA = std::pow(10.0, gainDb / 40.0);
    const double w0 = 2.0 * std::numbers::pi * freqHz / sampleRate;
    const double c = std::cos(w0);
    const double s = std::sin(w0);
    const double alpha = s / 2.0 * std::sqrt(2.0);
    const double sqrtA = std::sqrt(bigA);
    return ShelfCoefs{
        bigA * ((bigA + 1.0) + (bigA - 1.0) * c + 2.0 * sqrtA * alpha),
        -2.0 * bigA * ((bigA - 1.0) + (bigA + 1.0) * c),
        bigA * ((bigA + 1.0) + (bigA - 1.0) * c - 2.0 * sqrtA * alpha),
        (bigA + 1.0) - (bigA - 1.0) * c + 2.0 * sqrtA * alpha,
        2.0 * ((bigA - 1.0) - (bigA + 1.0) * c),
        (bigA + 1.0) - (bigA - 1.0) * c - 2.0 * sqrtA * alpha,
    };
}

ShelfCoefs peakCoefs(double gainDb, double freqHz, double q, double sampleRate) {
    const double bigA = std::pow(10.0, gainDb / 40.0);
    const double w0 = 2.0 * std::numbers::pi * freqHz / sampleRate;
    const double c = std::cos(w0);
    const double s = std::sin(w0);
    const double alpha = s / (2.0 * q);
    return ShelfCoefs{
        1.0 + alpha * bigA,
        -2.0 * c,
        1.0 - alpha * bigA,
        1.0 + alpha / bigA,
        -2.0 * c,
        1.0 - alpha / bigA,
    };
}

}  // namespace

void validateEffectParameters(const core::Effect& effect, const std::string& prefix) {
    const std::string invalid =
        prefix + "effect '" + effect.id + "' has invalid parameters";
    // An out-of-range enum cannot name a parameter table; snapshot building has no
    // "unknown kind" message of its own, so it folds into invalid parameters here.
    // Renderer::prepare calls validateEffect first, which reports "has unknown kind".
    const int kindValue = static_cast<int>(effect.kind);
    if (kindValue < 0 || kindValue > 3) throw std::invalid_argument(invalid);
    const auto& specs = core::effectParameterSpecs(effect.kind);
    const auto findSpec = [&](const std::string& name) -> const core::EffectParameterSpec* {
        for (const auto& spec : specs) {
            if (spec.name == name) return &spec;
        }
        return nullptr;
    };
    // Step 2: per parameter, check the name before the value (docs/data-models.md 15.1);
    // stop at the first error like validateProject's first issue would.
    for (const auto& parameter : effect.parameters) {
        const core::EffectParameterSpec* spec = findSpec(parameter.name);
        if (spec == nullptr) throw std::invalid_argument(invalid);
        if (!std::isfinite(parameter.value) || parameter.value < spec->minValue ||
            parameter.value > spec->maxValue) {
            throw std::invalid_argument(prefix + "effect '" + effect.id + "' parameter '" +
                                        parameter.name + "' is out of range");
        }
    }
    // Step 3: strictly ascending names (duplicates are out of order, reported as invalid).
    for (std::size_t i = 1; i < effect.parameters.size(); ++i) {
        if (!(effect.parameters[i - 1].name < effect.parameters[i].name)) {
            throw std::invalid_argument(invalid);
        }
    }
    // Step 4: every table entry must be present.
    for (const auto& spec : specs) {
        bool present = false;
        for (const auto& parameter : effect.parameters) {
            if (parameter.name == spec.name) {
                present = true;
                break;
            }
        }
        if (!present) throw std::invalid_argument(invalid);
    }
}

void validateEffect(const core::Effect& effect, const std::string& prefix) {
    const int kind = static_cast<int>(effect.kind);
    if (kind < 0 || kind > 3) {
        throw std::invalid_argument(prefix + "effect '" + effect.id + "' has unknown kind");
    }
    validateEffectParameters(effect, prefix);
}

void EffectProcessor::prepare(const core::Effect& effect, int sampleRate,
                              const std::string& prefix) {
    validateEffect(effect, prefix);
    if (sampleRate <= 0) {
        throw std::invalid_argument(prefix + "sampleRate must be positive");
    }
    // Build into a fresh object so a throwing allocation leaves the old state untouched.
    EffectProcessor temp;
    temp.kind_ = effect.kind;
    temp.bypassed_ = !effect.enabled;
    const double fs = static_cast<double>(sampleRate);

    switch (effect.kind) {
        case core::EffectKind::Eq: {
            const auto store = [&](std::size_t band, const ShelfCoefs& coefs, bool identity) {
                if (identity) {
                    // y = x with no history update, so zero-gain bands stay bit-exact
                    // passthrough instead of leaking b1/a0 - a1/a0 rounding noise.
                    temp.eqCoefs_[band] = BiquadCoefs{};
                    return;
                }
                BiquadCoefs& normalized = temp.eqCoefs_[band];
                normalized.b0 = coefs.b0 / coefs.a0;
                normalized.b1 = coefs.b1 / coefs.a0;
                normalized.b2 = coefs.b2 / coefs.a0;
                normalized.a1 = coefs.a1 / coefs.a0;
                normalized.a2 = coefs.a2 / coefs.a0;
                normalized.identity = false;
            };
            // Non-identity bands only: gain 0 bands are exact passthrough without coefficients,
            // while a nonzero band at f >= Fs/2 folds w0 and moves the RBJ poles outside the
            // unit circle (docs/data-models.md 17.7). 2 * freq avoids division rounding, and
            // the multiply-first check keeps the reported band low -> mid -> high.
            const auto requireBandFrequency = [&](const char* name, double gainDb, double freqHz) {
                if (gainDb != 0.0 && 2.0 * freqHz >= fs) {
                    throw std::invalid_argument(prefix + "effect '" + effect.id +
                                                "' parameter '" + name +
                                                "' is out of range for sampleRate");
                }
            };
            const double lowGainDb = requireParameter(effect, "lowGainDb");
            const double lowFreqHz = requireParameter(effect, "lowFreqHz");
            requireBandFrequency("lowFreqHz", lowGainDb, lowFreqHz);
            store(0, lowShelfCoefs(lowGainDb, lowFreqHz, fs), lowGainDb == 0.0);
            const double midGainDb = requireParameter(effect, "midGainDb");
            const double midFreqHz = requireParameter(effect, "midFreqHz");
            requireBandFrequency("midFreqHz", midGainDb, midFreqHz);
            store(1, peakCoefs(midGainDb, midFreqHz, requireParameter(effect, "midQ"), fs),
                  midGainDb == 0.0);
            const double highGainDb = requireParameter(effect, "highGainDb");
            const double highFreqHz = requireParameter(effect, "highFreqHz");
            requireBandFrequency("highFreqHz", highGainDb, highFreqHz);
            store(2, highShelfCoefs(highGainDb, highFreqHz, fs), highGainDb == 0.0);
            break;
        }
        case core::EffectKind::Compressor: {
            temp.compressorThresholdDb_ = requireParameter(effect, "thresholdDb");
            temp.compressorRatio_ = requireParameter(effect, "ratio");
            temp.compressorMakeupGainDb_ = requireParameter(effect, "makeupGainDb");
            temp.compressorAttackCoef_ =
                std::exp(-1.0 / (requireParameter(effect, "attackMs") * 0.001 * fs));
            temp.compressorReleaseCoef_ =
                std::exp(-1.0 / (requireParameter(effect, "releaseMs") * 0.001 * fs));
            break;
        }
        case core::EffectKind::Delay: {
            // Reserve the maximum delay (2000 ms) up front so process() never reallocates.
            const double maxFramesDouble = std::ceil(2.0 * fs);
            temp.delayMaxFrames_ = maxFramesDouble < 1.0
                                       ? std::size_t{1}
                                       : static_cast<std::size_t>(maxFramesDouble);
            temp.delayBuffers_[0].assign(temp.delayMaxFrames_, 0.0);
            temp.delayBuffers_[1].assign(temp.delayMaxFrames_, 0.0);
            // llround per docs/data-models.md 15.3: delayMs * 0.001 * Fs is always within
            // [1, maxFrames], so a long -> size_t conversion is safe here.
            const long rounded = static_cast<long>(std::llround(requireParameter(effect, "delayMs") * 0.001 * fs));
            const long maxFramesLong = static_cast<long>(temp.delayMaxFrames_);
            const long clamped = rounded < 1 ? 1 : (rounded > maxFramesLong ? maxFramesLong : rounded);
            temp.delayFrames_ = static_cast<std::size_t>(clamped);
            temp.delayFeedback_ = requireParameter(effect, "feedback");
            temp.delayMix_ = requireParameter(effect, "mix");
            break;
        }
        case core::EffectKind::Reverb: {
            // Freeverb tunings at 44100 Hz; scaled to the render sample rate with floor and
            // a floor of one frame; the right channel is diffused by +23 base frames.
            static constexpr double kCombBase[4] = {1116.0, 1188.0, 1277.0, 1356.0};
            static constexpr double kAllpassBase[2] = {556.0, 441.0};
            static constexpr double kStereoSpread = 23.0;
            const auto reverbLength = [sampleRate](double base) {
                const double scaled = std::floor(base * sampleRate / 44100.0);
                return scaled < 1.0 ? std::size_t{1} : static_cast<std::size_t>(scaled);
            };
            for (std::size_t channel = 0; channel < kReverbChannels; ++channel) {
                const double spread = channel == 0 ? 0.0 : kStereoSpread;
                for (std::size_t i = 0; i < kReverbCombs; ++i) {
                    const std::size_t length = reverbLength(kCombBase[i] + spread);
                    temp.reverbCombs_[channel][i].buffer.assign(length, 0.0);
                }
                for (std::size_t i = 0; i < kReverbAllpasses; ++i) {
                    const std::size_t length = reverbLength(kAllpassBase[i] + spread);
                    temp.reverbAllpasses_[channel][i].buffer.assign(length, 0.0);
                }
            }
            temp.reverbRoomFeedback_ = 0.7 + 0.28 * requireParameter(effect, "roomSize");
            temp.reverbDamping_ = requireParameter(effect, "damping");
            temp.reverbMix_ = requireParameter(effect, "mix");
            const double width = requireParameter(effect, "width");
            temp.reverbWet1_ = width / 2.0 + 0.5;
            temp.reverbWet2_ = (1.0 - width) / 2.0;
            break;
        }
    }

    *this = std::move(temp);
}

void EffectProcessor::reset() noexcept {
    // A bypassed effect is still at its prepared initial state: process() returns without
    // touching state, so zeroing its buffers is a pure no-op. Skipping it keeps locate()
    // on chains of bypassed effects within the realtime budget (docs/data-models.md 17.11).
    if (bypassed_) return;
    for (auto& bandStates : eqState_) {
        for (auto& state : bandStates) state = BiquadState{};
    }
    compressorGainDb_ = 0.0;
    for (auto& buffer : delayBuffers_) {
        for (double& sample : buffer) sample = 0.0;
    }
    for (std::size_t& write : delayWrite_) write = 0;
    for (auto& combs : reverbCombs_) {
        for (auto& comb : combs) {
            for (double& sample : comb.buffer) sample = 0.0;
            comb.index = 0;
            comb.store = 0.0;
        }
    }
    for (auto& allpasses : reverbAllpasses_) {
        for (auto& allpass : allpasses) {
            for (double& sample : allpass.buffer) sample = 0.0;
            allpass.index = 0;
        }
    }
}

void EffectProcessor::process(double& left, double& right) noexcept {
    if (bypassed_) return;

    switch (kind_) {
        case core::EffectKind::Eq: {
            double channels[2] = {left, right};
            for (std::size_t channel = 0; channel < kEqChannels; ++channel) {
                double sample = channels[channel];
                for (std::size_t band = 0; band < kEqBands; ++band) {
                    const BiquadCoefs& coefs = eqCoefs_[band];
                    if (coefs.identity) continue;  // y = x, no history update
                    BiquadState& state = eqState_[band][channel];
                    const double out = coefs.b0 * sample + coefs.b1 * state.x1 +
                                       coefs.b2 * state.x2 - coefs.a1 * state.y1 -
                                       coefs.a2 * state.y2;
                    state.x2 = state.x1;
                    state.x1 = sample;
                    state.y2 = state.y1;
                    state.y1 = out;
                    sample = out;
                }
                channels[channel] = sample;
            }
            left = channels[0];
            right = channels[1];
            break;
        }
        case core::EffectKind::Compressor: {
            const double peak = std::fmax(std::fabs(left), std::fabs(right));
            const double peakDb = 20.0 * std::log10(std::fmax(peak, 1e-9));
            const double over = peakDb - compressorThresholdDb_;
            const double targetDb =
                over > 0.0 ? -over * (1.0 - 1.0 / compressorRatio_) : 0.0;
            const double coef = targetDb < compressorGainDb_ ? compressorAttackCoef_
                                                             : compressorReleaseCoef_;
            compressorGainDb_ = targetDb + coef * (compressorGainDb_ - targetDb);
            const double gain = std::pow(10.0, (compressorGainDb_ + compressorMakeupGainDb_) / 20.0);
            left *= gain;
            right *= gain;
            break;
        }
        case core::EffectKind::Delay: {
            for (std::size_t channel = 0; channel < kEqChannels; ++channel) {
                double& sample = channel == 0 ? left : right;
                const double in = sample;
                const std::size_t write = delayWrite_[channel];
                const std::size_t read = (write + delayMaxFrames_ - delayFrames_) % delayMaxFrames_;
                const double wet = delayBuffers_[channel][read];
                sample = (1.0 - delayMix_) * in + delayMix_ * wet;
                delayBuffers_[channel][write] = in + delayFeedback_ * wet;
                delayWrite_[channel] = (write + 1) % delayMaxFrames_;
            }
            break;
        }
        case core::EffectKind::Reverb: {
            double wet[2] = {0.0, 0.0};
            const double input[2] = {left * 0.015, right * 0.015};
            for (std::size_t channel = 0; channel < kReverbChannels; ++channel) {
                double sum = 0.0;
                for (std::size_t i = 0; i < kReverbCombs; ++i) {
                    Comb& comb = reverbCombs_[channel][i];
                    const double out = comb.buffer[comb.index];
                    comb.store = out * (1.0 - reverbDamping_) + comb.store * reverbDamping_;
                    comb.buffer[comb.index] = input[channel] + comb.store * reverbRoomFeedback_;
                    comb.index = (comb.index + 1) % comb.buffer.size();
                    sum += out;
                }
                double signal = sum;
                for (std::size_t i = 0; i < kReverbAllpasses; ++i) {
                    Allpass& allpass = reverbAllpasses_[channel][i];
                    const double bufferOut = allpass.buffer[allpass.index];
                    const double out = -signal + bufferOut;
                    allpass.buffer[allpass.index] = signal + bufferOut * 0.5;
                    allpass.index = (allpass.index + 1) % allpass.buffer.size();
                    signal = out;
                }
                wet[channel] = signal;
            }
            const double outLeft = reverbWet1_ * wet[0] + reverbWet2_ * wet[1];
            const double outRight = reverbWet1_ * wet[1] + reverbWet2_ * wet[0];
            left = (1.0 - reverbMix_) * left + reverbMix_ * outLeft;
            right = (1.0 - reverbMix_) * right + reverbMix_ * outRight;
            break;
        }
    }
}

core::EffectKind EffectProcessor::kind() const noexcept {
    return kind_;
}

bool EffectProcessor::bypassed() const noexcept {
    return bypassed_;
}

}  // namespace daw::engine
