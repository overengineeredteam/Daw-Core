#include "daw/engine/renderer.hpp"

#include "daw/core/tempo_map.hpp"
#include "daw/engine/effects.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <vector>

namespace daw::engine {
namespace {

constexpr std::size_t kMaxVoices = 64;
constexpr double kReferencePitchHz = 440.0;
constexpr int kReferencePitch = 69;
constexpr int kSamplerRootPitch = 60;
constexpr double kAmplitudeScale = 0.1;
constexpr double kFilterBypassRatio = 0.45;
constexpr int kMidiChannelCount = 16;
// 5 ms time constant for the channel-gain one-pole (docs/data-models.md 12.2).
constexpr double kChannelGainSmoothingSeconds = 0.005;

struct ScheduledEvent {
    std::size_t sample = 0;
    std::size_t trackIndex = 0;
    int pitch = 0;
    int velocity = 0;
    std::uint32_t noteInstance = 0;
    RenderEventKind kind = RenderEventKind::NoteOn;
    int channel = 0;
    int controller = 0;
    int value = 0;
};

// One entry per CC7/CC11-relevant sample per channel; same-sample events are merged into
// the last entry of that sample (docs/data-models.md 12.5).
struct GainPoint {
    std::size_t sample = 0;
    double volume = 1.0;
    double expression = 1.0;
};

// Last CC64 value per sample per channel; same-sample events keep the last `down`.
struct PedalPoint {
    std::size_t sample = 0;
    bool down = false;
};

// Last pitch-bend ratio per sample per channel; same-sample events keep the last `ratio`.
struct BendPoint {
    std::size_t sample = 0;
    double ratio = 1.0;
};

// Fixed +/-2 semitone range, center 8192 -> 1.0; the 8192 denominator is intentional so the
// upper endpoint 16383 stays slightly below 2^(2/12) (ADR-0005 decision 5).
double bendRatioFor(int value) {
    return std::exp2(((static_cast<double>(value) - 8192.0) / 8192.0) * 2.0 / 12.0);
}

struct TrackVoiceParams {
    Waveform waveform = Waveform::Sine;
    std::size_t attackSamples = 0;
    std::size_t decaySamples = 0;
    std::size_t releaseSamples = 0;
    double sustainLevel = 1.0;
    double filterAlpha = 1.0;
    // Sampler tracks (samplerSourceIndex >= 0) play the referenced source directly and
    // never read the synth fields above (docs/data-models.md 14.6).
    bool sampler = false;
    const float* samplerData = nullptr;
    std::size_t samplerFrameCount = 0;
};

struct AutomationPointFrame {
    std::uint64_t frame = 0;
    double value = 0.0;
};

// Sample-domain automation curve (docs/data-models.md 9.3). Evaluation is a pure
// function of the absolute sample; nextIndex always points at the first point whose
// frame is strictly greater than the last evaluated sample, so block boundaries
// cannot change the result.
struct AutomationCurve {
    std::vector<AutomationPointFrame> points;
    bool active = false;
    std::size_t nextIndex = 0;
    std::uint64_t previousFrame = 0;
    double previousValue = 0.0;

    double evaluate(std::uint64_t sample) noexcept {
        // A sample at an exact point frame takes that point's value (9.3); the cursor
        // advances past every point at or before the sample so the bracket stays exact.
        while (nextIndex < points.size() && points[nextIndex].frame <= sample) {
            previousFrame = points[nextIndex].frame;
            previousValue = points[nextIndex].value;
            ++nextIndex;
        }
        if (nextIndex == 0) {
            return points.front().value;
        }
        if (nextIndex >= points.size()) {
            return previousValue;
        }
        if (previousFrame == sample) {
            return previousValue;
        }
        const AutomationPointFrame& next = points[nextIndex];
        const double position =
            static_cast<double>(sample - previousFrame) /
            static_cast<double>(next.frame - previousFrame);
        return previousValue + (next.value - previousValue) * position;
    }

    // Resets the cursor so the next evaluate() at or after f matches the closed-form rule
    // in docs/data-models.md 9.3 (invariant in 10.3). upper_bound on the frame keeps the
    // bracket exact for every sample >= f, including an exact control point.
    void reset(std::uint64_t f) noexcept {
        if (points.empty()) return;
        const auto next = std::upper_bound(
            points.begin(), points.end(), f,
            [](std::uint64_t frame, const AutomationPointFrame& point) {
                return frame < point.frame;
            });
        nextIndex = static_cast<std::size_t>(next - points.begin());
        if (nextIndex == 0) {
            // Before the first point (f < points[0].frame): the same state evaluate() holds
            // on the from-start path before the first point is consumed.
            previousFrame = 0;
            previousValue = points.front().value;
        } else {
            const AutomationPointFrame& previous = points[nextIndex - 1];
            previousFrame = previous.frame;
            previousValue = previous.value;
        }
    }
};

struct TrackMix {
    double gain = 1.0;
    double pan = 0.0;
    bool audible = true;
    double staticLeft = 1.0;
    double staticRight = 1.0;
    AutomationCurve gainCurve;
    AutomationCurve panCurve;
    double currentLeft = 1.0;
    double currentRight = 1.0;
};

struct Voice {
    bool active = false;
    bool releasing = false;
    // NoteOff arrived while the channel pedal was down; the lift releases it later.
    bool sustained = false;
    // Sampler voices share the pool with synth voices; they hold no envelope, filter or
    // phase state (docs/data-models.md 14.6).
    bool sampler = false;
    std::uint32_t noteInstance = 0;
    std::size_t trackIndex = 0;
    int channel = 0;
    Waveform waveform = Waveform::Sine;
    std::size_t attackSamples = 0;
    std::size_t decaySamples = 0;
    std::size_t releaseSamples = 0;
    double sustainLevel = 1.0;
    double filterAlpha = 1.0;
    double phase = 0.0;
    double phaseIncrement = 0.0;
    double amplitude = 0.0;
    double envelope = 0.0;
    std::size_t age = 0;
    double releaseStart = 0.0;
    std::size_t releaseAge = 0;
    double filterState = 0.0;
    const float* samplerData = nullptr;
    std::size_t samplerFrameCount = 0;
    double position = 0.0;
    double step = 0.0;
};

// Absolute-frame form of one RenderAudioClip, converted in prepare() with the local
// TempoMap (docs/data-models.md 14.3/14.6). data points into the snapshot's read-only
// source buffer; the snapshot must outlive the renderer, as for every other snapshot read.
struct PreparedAudioClip {
    const float* data = nullptr;
    std::size_t frameCount = 0;
    std::size_t trackIndex = 0;
    std::uint64_t startFrame = 0;
    std::uint64_t endFrame = 0;
    std::uint64_t sourceOffsetFrame = 0;
    std::uint64_t fadeInFrames = 0;
    std::uint64_t fadeOutFrames = 0;
    std::uint64_t loopFrames = 0;
    double gain = 1.0;
};

std::size_t samplesForSeconds(double seconds, int sampleRate) {
    return static_cast<std::size_t>(std::llround(seconds * static_cast<double>(sampleRate)));
}

double filterAlphaForCutoff(double cutoffHz, int sampleRate) {
    if (cutoffHz == 0.0 || cutoffHz >= kFilterBypassRatio * static_cast<double>(sampleRate)) {
        return 1.0;
    }
    return 1.0 - std::exp(-2.0 * std::numbers::pi * cutoffHz / static_cast<double>(sampleRate));
}

TrackVoiceParams makeTrackVoiceParams(const SynthPreset& preset, int sampleRate) {
    TrackVoiceParams params;
    params.waveform = preset.waveform;
    params.attackSamples = samplesForSeconds(preset.attackSeconds, sampleRate);
    params.decaySamples = samplesForSeconds(preset.decaySeconds, sampleRate);
    params.releaseSamples = samplesForSeconds(preset.releaseSeconds, sampleRate);
    params.sustainLevel = preset.sustainLevel;
    params.filterAlpha = filterAlphaForCutoff(preset.cutoffHz, sampleRate);
    return params;
}

double balanceLeft(double pan) {
    return pan <= 0.0 ? 1.0 : 1.0 - pan;
}

double balanceRight(double pan) {
    return pan >= 0.0 ? 1.0 : 1.0 + pan;
}

// Gain has no upper clamp (interleaved may exceed ±1); pan clamps to its balance-law
// domain. Both apply to the evaluated automation value, not to the static setting.
double effectiveGain(double value) {
    return std::max(0.0, value);
}

double effectivePan(double value) {
    return std::clamp(value, -1.0, 1.0);
}

std::vector<AutomationPointFrame> convertAutomationPoints(
    const std::vector<core::AutomationPoint>& points,
    const core::TempoMap& tempoMap,
    int sampleRate) {
    std::vector<AutomationPointFrame> converted;
    converted.reserve(points.size());
    for (const core::AutomationPoint& point : points) {
        converted.push_back(AutomationPointFrame{
            tempoMap.framesForTick(point.tick, sampleRate), point.value});
    }
    // Stable so points sharing a frame keep their original tick order; the dedupe below
    // then keeps the last of them (docs/data-models.md 9.3).
    std::stable_sort(converted.begin(), converted.end(),
                     [](const AutomationPointFrame& left, const AutomationPointFrame& right) {
                         return left.frame < right.frame;
                     });
    std::vector<AutomationPointFrame> deduped;
    deduped.reserve(converted.size());
    for (const AutomationPointFrame& point : converted) {
        if (!deduped.empty() && deduped.back().frame == point.frame) {
            deduped.back() = point;
        } else {
            deduped.push_back(point);
        }
    }
    return deduped;
}

TrackMix makeTrackMix(const RenderTrack& track, const core::TempoMap& tempoMap,
                      int sampleRate) {
    TrackMix mix;
    mix.gain = track.gain;
    mix.pan = track.pan;
    mix.audible = track.audible;
    mix.staticLeft = track.gain * balanceLeft(track.pan);
    mix.staticRight = track.gain * balanceRight(track.pan);
    for (const RenderAutomationLane& lane : track.automation) {
        if (lane.parameter == core::AutomationLane::kParameterGain) {
            mix.gainCurve.points = convertAutomationPoints(lane.points, tempoMap, sampleRate);
        } else if (lane.parameter == core::AutomationLane::kParameterPan) {
            mix.panCurve.points = convertAutomationPoints(lane.points, tempoMap, sampleRate);
        }
    }
    mix.gainCurve.active = !mix.gainCurve.points.empty();
    mix.panCurve.active = !mix.panCurve.points.empty();
    return mix;
}

// Attack -> decay -> sustain value at the voice's current age. Used both for unreleased
// voices and to capture releaseStart on NoteOff (the stored envelope is one sample stale
// when events are processed at the start of a sample).
double envelopeForAge(const Voice& voice) {
    if (voice.attackSamples > 0 && voice.age < voice.attackSamples) {
        return static_cast<double>(voice.age) / static_cast<double>(voice.attackSamples);
    }
    if (voice.decaySamples > 0 && voice.age < voice.attackSamples + voice.decaySamples) {
        return 1.0 - (1.0 - voice.sustainLevel) *
                         static_cast<double>(voice.age - voice.attackSamples) /
                         static_cast<double>(voice.decaySamples);
    }
    return voice.sustainLevel;
}

// Validates a referenced audio source (audio clip or sampler) against the render config
// and its own frame count (docs/data-models.md 14.6).
void validateAudioSource(const RenderAudioSource& source, int sampleRate) {
    if (source.sampleRate != sampleRate) {
        throw std::invalid_argument("RenderSnapshot: audio source '" + source.id +
                                    "' sample rate must match the render sample rate");
    }
    const bool sizeMatches =
        source.interleaved != nullptr &&
        source.frameCount <= std::numeric_limits<std::size_t>::max() / 2 &&
        source.interleaved->size() == source.frameCount * 2;
    if (!sizeMatches) {
        throw std::invalid_argument("RenderSnapshot: audio source '" + source.id +
                                    "' data size mismatch");
    }
}

}  // namespace

struct Renderer::Impl {
    explicit Impl(const RenderSnapshot& snapshot_) : snapshot_(snapshot_) {}

    const RenderSnapshot& snapshot_;
    int sampleRate_ = 48000;
    int blockSize_ = 512;
    // Built in prepare() from the snapshot tempoMap and read by frameForTick; the render
    // path never constructs a TempoMap.
    core::TempoMap tempoMap_;
    bool prepared_ = false;
    std::vector<ScheduledEvent> scheduled_;
    std::vector<TrackVoiceParams> trackParams_;
    std::vector<TrackMix> trackMix_;
    std::vector<double> trackLeft_;
    std::vector<double> trackRight_;
    std::array<Voice, kMaxVoices> voices_{};
    std::size_t eventCursor_ = 0;
    std::size_t currentSample_ = 0;
    std::size_t totalFrames_ = 0;
    std::size_t ignoredNoteOns_ = 0;
    std::array<double, kMidiChannelCount> volume_{};
    std::array<double, kMidiChannelCount> expression_{};
    std::array<double, kMidiChannelCount> channelGainTarget_{};
    std::array<double, kMidiChannelCount> channelGain_{};
    double gainSmoothing_ = 0.0;
    std::array<std::vector<GainPoint>, kMidiChannelCount> gainPoints_;
    std::array<bool, kMidiChannelCount> pedalDown_{};
    std::array<std::vector<PedalPoint>, kMidiChannelCount> pedalPoints_;
    std::array<double, kMidiChannelCount> bendRatio_{};
    std::array<std::vector<BendPoint>, kMidiChannelCount> bendPoints_;
    // Fixed POD audio clip table built in prepare(); renderSample only reads it.
    std::vector<PreparedAudioClip> audioClips_;
    // Per-track effect chains built in prepare(); index = trackIndex and each inner vector
    // follows RenderTrack.effects order (docs/data-models.md 15.5). Empty inner vectors
    // keep effect-less tracks on the bit-exact v0.8.0 path.
    std::vector<std::vector<EffectProcessor>> effects_;

    void startNoteOn(const ScheduledEvent& event) {
        Voice* slot = nullptr;
        for (std::size_t i = 0; i < voices_.size(); ++i) {
            if (!voices_[i].active) {
                slot = &voices_[i];
                break;
            }
        }
        if (slot == nullptr) {
            ++ignoredNoteOns_;
            return;
        }
        const TrackVoiceParams& params = trackParams_[event.trackIndex];
        slot->active = true;
        slot->releasing = false;
        slot->sustained = false;
        slot->noteInstance = event.noteInstance;
        slot->trackIndex = event.trackIndex;
        slot->channel = event.channel;
        slot->amplitude =
            static_cast<double>(event.velocity) / 127.0 * kAmplitudeScale;
        if (params.sampler) {
            // Sampler voices have no phase, envelope or filter state (14.6).
            slot->sampler = true;
            slot->samplerData = params.samplerData;
            slot->samplerFrameCount = params.samplerFrameCount;
            slot->position = 0.0;
            slot->step = std::exp2(static_cast<double>(event.pitch - kSamplerRootPitch) / 12.0);
            return;
        }
        slot->sampler = false;
        slot->waveform = params.waveform;
        slot->attackSamples = params.attackSamples;
        slot->decaySamples = params.decaySamples;
        slot->releaseSamples = params.releaseSamples;
        slot->sustainLevel = params.sustainLevel;
        slot->filterAlpha = params.filterAlpha;
        slot->phase = 0.0;
        slot->phaseIncrement = 2.0 * std::numbers::pi * kReferencePitchHz *
                               std::exp2(static_cast<double>(event.pitch - kReferencePitch) / 12.0) /
                               static_cast<double>(sampleRate_);
        slot->envelope = 0.0;
        slot->age = 0;
        slot->releaseStart = 0.0;
        slot->releaseAge = 0;
        slot->filterState = 0.0;
    }

    void beginRelease(Voice& voice) {
        if (voice.sampler) {
            // Sampler NoteOff is instantaneous: no release tail (14.6).
            voice.releasing = true;
            voice.sustained = false;
            voice.active = false;
            return;
        }
        voice.releaseStart = envelopeForAge(voice);
        voice.releaseAge = 0;
        voice.releasing = true;
        voice.sustained = false;
        if (voice.releaseSamples == 0) {
            voice.active = false;
        }
    }

    void startNoteOff(const ScheduledEvent& event) {
        for (std::size_t i = 0; i < voices_.size(); ++i) {
            Voice& voice = voices_[i];
            if (!voice.active || voice.releasing ||
                voice.noteInstance != event.noteInstance) {
                continue;
            }
            if (pedalDown_[voice.channel]) {
                voice.sustained = true;
            } else {
                beginRelease(voice);
            }
            return;
        }
    }

    void startControlChange(const ScheduledEvent& event) {
        const int channel = event.channel;
        if (event.controller == 7) {
            volume_[channel] = static_cast<double>(event.value) / 127.0;
            channelGainTarget_[channel] = volume_[channel] * expression_[channel];
        } else if (event.controller == 11) {
            expression_[channel] = static_cast<double>(event.value) / 127.0;
            channelGainTarget_[channel] = volume_[channel] * expression_[channel];
        } else if (event.controller == 64) {
            const bool down = event.value >= 64;
            // A repeated press or a lift with the pedal already up is idempotent.
            if (!down && pedalDown_[channel]) {
                for (Voice& voice : voices_) {
                    if (voice.active && !voice.releasing && voice.sustained &&
                        voice.channel == channel) {
                        beginRelease(voice);
                    }
                }
            }
            pedalDown_[channel] = down;
        }
    }

    void renderSample(std::size_t absoluteSample, float* output) {
        while (eventCursor_ < scheduled_.size() &&
               scheduled_[eventCursor_].sample == absoluteSample) {
            const ScheduledEvent& event = scheduled_[eventCursor_];
            if (event.kind == RenderEventKind::NoteOn) {
                startNoteOn(event);
            } else if (event.kind == RenderEventKind::NoteOff) {
                startNoteOff(event);
            } else if (event.kind == RenderEventKind::ControlChange) {
                startControlChange(event);
            } else if (event.kind == RenderEventKind::PitchBend) {
                // Immediate, no smoothing (ADR-0005 decision 5); same-sample events are
                // applied in order so the last one wins.
                bendRatio_[event.channel] = bendRatioFor(event.value);
            }
            ++eventCursor_;
        }

        // One smoothing step per sample after events, before any voice reads the gain, so
        // the event sample already uses the new target. Fixed 0..15 order keeps the
        // floating-point state deterministic.
        for (int channel = 0; channel < kMidiChannelCount; ++channel) {
            channelGain_[channel] +=
                gainSmoothing_ * (channelGainTarget_[channel] - channelGain_[channel]);
        }

        std::fill(trackLeft_.begin(), trackLeft_.end(), 0.0);
        std::fill(trackRight_.begin(), trackRight_.end(), 0.0);

        for (TrackMix& mix : trackMix_) {
            if (!mix.audible) {
                mix.currentLeft = 0.0;
                mix.currentRight = 0.0;
                continue;
            }
            if (!mix.gainCurve.active && !mix.panCurve.active) {
                mix.currentLeft = mix.staticLeft;
                mix.currentRight = mix.staticRight;
                continue;
            }
            const double gain =
                mix.gainCurve.active ? effectiveGain(mix.gainCurve.evaluate(absoluteSample))
                                     : mix.gain;
            const double pan =
                mix.panCurve.active ? effectivePan(mix.panCurve.evaluate(absoluteSample))
                                    : mix.pan;
            mix.currentLeft = gain * balanceLeft(pan);
            mix.currentRight = gain * balanceRight(pan);
        }

        // Fixed pool-index order keeps floating-point summation deterministic; each
        // voice is scaled by its track's current gains before joining the accumulator.
        for (Voice& voice : voices_) {
            if (!voice.active) continue;

            if (voice.sampler) {
                const std::size_t frameCount = voice.samplerFrameCount;
                if (frameCount == 0 || !(voice.position >= 0.0) ||
                    !(voice.position < static_cast<double>(frameCount))) {
                    voice.active = false;
                    continue;
                }
                const std::size_t i = static_cast<std::size_t>(std::floor(voice.position));
                const std::size_t j = std::min(i + 1, frameCount - 1);
                const double frac = voice.position - static_cast<double>(i);
                const float* buffer = voice.samplerData;
                const double left =
                    static_cast<double>(buffer[2 * i]) +
                    (static_cast<double>(buffer[2 * j]) - static_cast<double>(buffer[2 * i])) * frac;
                const double right =
                    static_cast<double>(buffer[2 * i + 1]) +
                    (static_cast<double>(buffer[2 * j + 1]) -
                     static_cast<double>(buffer[2 * i + 1])) * frac;
                const TrackMix& mix = trackMix_[voice.trackIndex];
                trackLeft_[voice.trackIndex] += left * voice.amplitude * mix.currentLeft *
                                                channelGain_[voice.channel];
                trackRight_[voice.trackIndex] += right * voice.amplitude * mix.currentRight *
                                                 channelGain_[voice.channel];
                voice.position += voice.step * bendRatio_[voice.channel];
                continue;
            }

            double envelope;
            if (voice.releasing) {
                envelope = voice.releaseStart *
                           static_cast<double>(voice.releaseSamples - voice.releaseAge) /
                           static_cast<double>(voice.releaseSamples);
                voice.envelope = envelope;
            } else {
                envelope = envelopeForAge(voice);
                voice.envelope = envelope;
            }

            double x = std::sin(voice.phase) * envelope * voice.amplitude;
            if (voice.filterAlpha < 1.0) {
                voice.filterState += voice.filterAlpha * (x - voice.filterState);
                x = voice.filterState;
            }
            trackLeft_[voice.trackIndex] +=
                x * trackMix_[voice.trackIndex].currentLeft * channelGain_[voice.channel];
            trackRight_[voice.trackIndex] +=
                x * trackMix_[voice.trackIndex].currentRight * channelGain_[voice.channel];

            // phaseIncrement * 1.0 is exact for finite values, so channels without a bend
            // stay bit-identical to the v0.5.0 advance.
            voice.phase += voice.phaseIncrement * bendRatio_[voice.channel];
            voice.age += 1;
            if (voice.releasing) {
                voice.releaseAge += 1;
                if (voice.releaseAge >= voice.releaseSamples) {
                    voice.active = false;
                }
            }
        }

        // Audio clips are stateless functions of the absolute sample position; they do not
        // pass through channelGain_ because they have no MIDI channel (14.6 step 5).
        for (const PreparedAudioClip& clip : audioClips_) {
            if (absoluteSample < clip.startFrame || absoluteSample >= clip.endFrame) continue;
            const std::uint64_t t = absoluteSample - clip.startFrame;
            const std::uint64_t length = clip.endFrame - clip.startFrame;
            const std::uint64_t wrapped = clip.loopFrames > 0 ? t % clip.loopFrames : t;
            if (wrapped > std::numeric_limits<std::uint64_t>::max() - clip.sourceOffsetFrame) {
                continue;
            }
            const std::uint64_t srcPos = clip.sourceOffsetFrame + wrapped;
            if (srcPos >= clip.frameCount) continue;
            const double fadeIn = (clip.fadeInFrames == 0 || t >= clip.fadeInFrames)
                                      ? 1.0
                                      : static_cast<double>(t) /
                                            static_cast<double>(clip.fadeInFrames);
            const double fadeOut = (clip.fadeOutFrames == 0 ||
                                    length - 1 - t >= clip.fadeOutFrames)
                                       ? 1.0
                                       : static_cast<double>(length - t) /
                                             static_cast<double>(clip.fadeOutFrames);
            const double factor = clip.gain * fadeIn * fadeOut;
            const TrackMix& mix = trackMix_[clip.trackIndex];
            trackLeft_[clip.trackIndex] +=
                static_cast<double>(clip.data[2 * srcPos]) * factor * mix.currentLeft;
            trackRight_[clip.trackIndex] +=
                static_cast<double>(clip.data[2 * srcPos + 1]) * factor * mix.currentRight;
        }

        // ⑦ Per-track effect chains run post-fader and before the master sum
        // (docs/data-models.md 15.5). Empty chains are skipped so tracks without effects
        // do not touch the accumulator at all.
        for (std::size_t track = 0; track < effects_.size(); ++track) {
            if (effects_[track].empty()) continue;
            double left = trackLeft_[track];
            double right = trackRight_[track];
            for (EffectProcessor& processor : effects_[track]) {
                processor.process(left, right);
            }
            trackLeft_[track] = left;
            trackRight_[track] = right;
        }

        // ⑧ Master sum: track order fixed, no master effect chain (ADR-0008 decision 4).
        double left = 0.0;
        double right = 0.0;
        for (std::size_t track = 0; track < trackParams_.size(); ++track) {
            left += trackLeft_[track];
            right += trackRight_[track];
        }
        output[0] = static_cast<float>(left);
        output[1] = static_cast<float>(right);
    }
};

Renderer::Renderer(const RenderSnapshot& snapshot) : impl_(std::make_unique<Impl>(snapshot)) {}

Renderer::~Renderer() = default;

Renderer::Renderer(Renderer&&) noexcept = default;

Renderer& Renderer::operator=(Renderer&&) noexcept = default;

void Renderer::prepare(const RenderConfig& config) {
    if (config.sampleRate <= 0) {
        throw std::invalid_argument("RenderConfig: sampleRate must be positive");
    }
    if (config.blockSize <= 0) {
        throw std::invalid_argument("RenderConfig: blockSize must be positive");
    }

    // Strong exception guarantee (docs/data-models.md 16.2): every step that can throw
    // (validation, TempoMap construction, table building, sorting, allocations) works on
    // local objects first. Impl is written only in the noexcept commit block at the end,
    // so any throw leaves the previous prepared (or unprepared) state untouched.
    const RenderSnapshot& snapshot = impl_->snapshot_;

    // Built first so an invalid tempoMap throws before any other work. Kept non-const so
    // the commit can move-assign it without allocating; TempoMap owns only a std::vector,
    // whose move assignment is noexcept.
    core::TempoMap localTempoMap(snapshot.tempoMap);
    static_assert(std::is_nothrow_move_assignable_v<core::TempoMap>,
                  "commit must move-assign TempoMap without throwing");

    for (const RenderEvent& event : snapshot.events) {
        // All four kinds enter scheduled_; validate every field range here so a hand-built
        // RenderSnapshot cannot index outside the fixed per-channel / per-track arrays.
        if (event.trackIndex >= snapshot.tracks.size()) {
            throw std::invalid_argument("RenderSnapshot: event references an unknown track");
        }
        if (event.channel < 0 || event.channel >= kMidiChannelCount) {
            throw std::invalid_argument("RenderSnapshot: event channel out of range");
        }
        if (event.kind == RenderEventKind::ControlChange) {
            const bool knownController =
                event.controller == 7 || event.controller == 11 || event.controller == 64;
            if (!knownController || event.value < 0 || event.value > 127) {
                throw std::invalid_argument("RenderSnapshot: control change out of range");
            }
        } else if (event.kind == RenderEventKind::PitchBend) {
            if (event.value < 0 || event.value > 16383) {
                throw std::invalid_argument("RenderSnapshot: pitch bend out of range");
            }
        }
    }

    // Audio validation. Only sources actually referenced by an audio clip or a sampler
    // track are checked (docs/data-models.md 14.6).
    const auto validateSource = [&snapshot, &config](std::size_t sourceIndex) {
        validateAudioSource(snapshot.audioSources[sourceIndex], config.sampleRate);
    };
    // Order follows docs/data-models.md 14.6: clip indices and referenced sources first,
    // then sampler source indices and their sources, then clip fields and gain.
    for (const RenderAudioClip& clip : snapshot.audioClips) {
        if (clip.trackIndex >= snapshot.tracks.size()) {
            throw std::invalid_argument("RenderSnapshot: audio clip track index out of range");
        }
        if (clip.sourceIndex >= snapshot.audioSources.size()) {
            throw std::invalid_argument("RenderSnapshot: audio clip source index out of range");
        }
        validateSource(clip.sourceIndex);
    }
    for (const RenderTrack& track : snapshot.tracks) {
        if (track.samplerSourceIndex < -1 ||
            (track.samplerSourceIndex >= 0 &&
             static_cast<std::size_t>(track.samplerSourceIndex) >=
                 snapshot.audioSources.size())) {
            throw std::invalid_argument("RenderSnapshot: sampler source index out of range");
        }
    }
    for (const RenderTrack& track : snapshot.tracks) {
        if (track.samplerSourceIndex >= 0) {
            validateSource(static_cast<std::size_t>(track.samplerSourceIndex));
        }
    }
    for (const RenderAudioClip& clip : snapshot.audioClips) {
        if (clip.startTick < 0 || clip.lengthTicks < 0 || clip.sourceOffsetTicks < 0 ||
            clip.fadeInTicks < 0 || clip.fadeOutTicks < 0 || clip.loopTicks < 0 ||
            clip.lengthTicks > std::numeric_limits<core::Tick>::max() - clip.startTick) {
            throw std::invalid_argument("RenderSnapshot: audio clip field out of range");
        }
    }
    for (const RenderAudioClip& clip : snapshot.audioClips) {
        if (!std::isfinite(clip.gain) || clip.gain < 0.0) {
            throw std::invalid_argument("RenderSnapshot: audio clip gain out of range");
        }
    }

    // Effect validation runs after every audio check (docs/data-models.md 15.5). Tracks
    // then chains follow snapshot order; validateEffect reports unknown kind and parameter
    // errors with the RenderSnapshot prefix.
    for (const RenderTrack& track : snapshot.tracks) {
        for (const core::Effect& effect : track.effects) {
            validateEffect(effect, "RenderSnapshot: ");
        }
    }
    // Build all effect processors into a local table; the swap at the commit point below
    // publishes them only once every throwing step has succeeded.
    std::vector<std::vector<EffectProcessor>> preparedEffects;
    preparedEffects.reserve(snapshot.tracks.size());
    for (const RenderTrack& track : snapshot.tracks) {
        preparedEffects.emplace_back();
        std::vector<EffectProcessor>& chain = preparedEffects.back();
        chain.reserve(track.effects.size());
        for (const core::Effect& effect : track.effects) {
            EffectProcessor processor;
            processor.prepare(effect, config.sampleRate, "RenderSnapshot: ");
            chain.push_back(std::move(processor));
        }
    }

    std::vector<TrackVoiceParams> localTrackParams;
    localTrackParams.reserve(snapshot.tracks.size());
    std::vector<TrackMix> localTrackMix;
    localTrackMix.reserve(snapshot.tracks.size());
    for (const RenderTrack& track : snapshot.tracks) {
        TrackVoiceParams params = makeTrackVoiceParams(track.preset, config.sampleRate);
        if (track.samplerSourceIndex >= 0) {
            // A sampler voice has no release tail, even if the hand-built snapshot carries
            // a non-default preset (14.6); this feeds the totalFrames release rule too.
            const RenderAudioSource& source =
                snapshot.audioSources[static_cast<std::size_t>(track.samplerSourceIndex)];
            params.sampler = true;
            params.releaseSamples = 0;
            params.samplerData = source.interleaved->empty() ? nullptr : source.interleaved->data();
            params.samplerFrameCount = source.frameCount;
        }
        localTrackParams.push_back(params);
        localTrackMix.push_back(makeTrackMix(track, localTempoMap, config.sampleRate));
    }

    // Audio clips converted with the local TempoMap.
    std::vector<PreparedAudioClip> preparedAudioClips;
    preparedAudioClips.reserve(snapshot.audioClips.size());
    for (const RenderAudioClip& clip : snapshot.audioClips) {
        const RenderAudioSource& source = snapshot.audioSources[clip.sourceIndex];
        PreparedAudioClip prepared;
        prepared.data = source.interleaved->empty() ? nullptr : source.interleaved->data();
        prepared.frameCount = source.frameCount;
        prepared.trackIndex = clip.trackIndex;
        prepared.startFrame =
            localTempoMap.framesForTick(clip.startTick, config.sampleRate);
        prepared.endFrame =
            localTempoMap.framesForTick(clip.startTick + clip.lengthTicks, config.sampleRate);
        prepared.sourceOffsetFrame =
            localTempoMap.framesForTick(clip.sourceOffsetTicks, config.sampleRate);
        prepared.fadeInFrames = localTempoMap.framesForTick(clip.fadeInTicks, config.sampleRate);
        prepared.fadeOutFrames = localTempoMap.framesForTick(clip.fadeOutTicks, config.sampleRate);
        prepared.loopFrames = (clip.loopEnabled && clip.loopTicks > 0)
                                  ? localTempoMap.framesForTick(clip.loopTicks, config.sampleRate)
                                  : 0;
        prepared.gain = clip.gain;
        preparedAudioClips.push_back(prepared);
    }

    std::vector<ScheduledEvent> localScheduled;
    localScheduled.reserve(snapshot.events.size());
    for (const RenderEvent& event : snapshot.events) {
        ScheduledEvent scheduled;
        scheduled.sample =
            static_cast<std::size_t>(localTempoMap.framesForTick(event.tick, config.sampleRate));
        scheduled.trackIndex = event.trackIndex;
        scheduled.pitch = event.pitch;
        scheduled.velocity = event.velocity;
        scheduled.noteInstance = event.noteInstance;
        scheduled.kind = event.kind;
        scheduled.channel = event.channel;
        scheduled.controller = event.controller;
        scheduled.value = event.value;
        localScheduled.push_back(scheduled);
    }
    // Stable: same-sample events keep the snapshot's tick -> kind -> noteInstance order.
    std::stable_sort(localScheduled.begin(), localScheduled.end(),
                     [](const ScheduledEvent& left, const ScheduledEvent& right) {
                         return left.sample < right.sample;
                     });

    // Fallback scan: a pedal left down with held NoteOffs gets a synthetic lift at the
    // last NoteOff sample so rendering and the totalFrames pass share one release path.
    // The synthetic event lives only in scheduled_, never in the snapshot.
    {
        std::size_t projectEndSample = 0;
        for (const ScheduledEvent& event : localScheduled) {
            if (event.kind == RenderEventKind::NoteOff) {
                projectEndSample = std::max(projectEndSample, event.sample);
            }
        }
        std::array<bool, kMidiChannelCount> pedalDown{};
        const std::array<bool, kMidiChannelCount> noneHeld{};
        std::vector<std::array<bool, kMidiChannelCount>> held(localTrackParams.size(), noneHeld);
        for (const ScheduledEvent& event : localScheduled) {
            if (event.kind == RenderEventKind::ControlChange && event.controller == 64) {
                const bool down = event.value >= 64;
                if (!down && pedalDown[event.channel]) {
                    for (auto& trackHeld : held) {
                        trackHeld[event.channel] = false;
                    }
                }
                pedalDown[event.channel] = down;
            } else if (event.kind == RenderEventKind::NoteOff && pedalDown[event.channel]) {
                held[event.trackIndex][event.channel] = true;
            }
        }
        for (int channel = 0; channel < kMidiChannelCount; ++channel) {
            if (!pedalDown[channel]) continue;
            const bool anyHeld = std::any_of(
                held.begin(), held.end(),
                [channel](const std::array<bool, kMidiChannelCount>& trackHeld) {
                    return trackHeld[channel];
                });
            if (!anyHeld) continue;
            ScheduledEvent synthetic;
            synthetic.kind = RenderEventKind::ControlChange;
            synthetic.controller = 64;
            synthetic.value = 0;
            synthetic.channel = channel;
            synthetic.sample = projectEndSample;
            localScheduled.push_back(synthetic);
        }
        std::stable_sort(localScheduled.begin(), localScheduled.end(),
                         [](const ScheduledEvent& left, const ScheduledEvent& right) {
                             return left.sample < right.sample;
                         });
    }

    std::size_t localTotalFrames = 0;
    {
        std::vector<bool> hasRelease(localTrackParams.size(), false);
        std::vector<std::size_t> lastRelease(localTrackParams.size(), 0);
        std::array<bool, kMidiChannelCount> pedalDown{};
        const std::array<bool, kMidiChannelCount> noneHeld{};
        std::vector<std::array<bool, kMidiChannelCount>> held(localTrackParams.size(), noneHeld);
        for (const ScheduledEvent& event : localScheduled) {
            if (event.kind == RenderEventKind::ControlChange && event.controller == 64) {
                const bool down = event.value >= 64;
                if (!down && pedalDown[event.channel]) {
                    for (std::size_t track = 0; track < held.size(); ++track) {
                        if (!held[track][event.channel]) continue;
                        lastRelease[track] = std::max(lastRelease[track], event.sample);
                        hasRelease[track] = true;
                        held[track][event.channel] = false;
                    }
                }
                pedalDown[event.channel] = down;
            } else if (event.kind == RenderEventKind::NoteOff) {
                const std::size_t track = event.trackIndex;
                if (pedalDown[event.channel]) {
                    // Conservative upper bound: held even if no voice matches.
                    held[track][event.channel] = true;
                } else {
                    lastRelease[track] = std::max(lastRelease[track], event.sample);
                    hasRelease[track] = true;
                }
            }
        }
        for (std::size_t track = 0; track < localTrackParams.size(); ++track) {
            if (!hasRelease[track]) continue;
            localTotalFrames = std::max(
                localTotalFrames, lastRelease[track] + localTrackParams[track].releaseSamples);
        }
    }
    // Audio clips extend the render: every clip with lengthTicks > 0 ends at endFrame,
    // including clips on muted tracks (14.6).
    for (std::size_t i = 0; i < snapshot.audioClips.size(); ++i) {
        if (snapshot.audioClips[i].lengthTicks <= 0) continue;
        if (preparedAudioClips[i].endFrame > std::numeric_limits<std::size_t>::max()) continue;
        localTotalFrames = std::max(localTotalFrames,
                                    static_cast<std::size_t>(preparedAudioClips[i].endFrame));
    }

    // Pedal point table for locate() restoration; includes the synthetic lift above so
    // locating past the project end sees the pedal up.
    std::array<std::vector<PedalPoint>, kMidiChannelCount> localPedalPoints;
    for (const ScheduledEvent& event : localScheduled) {
        if (event.kind != RenderEventKind::ControlChange || event.controller != 64) continue;
        std::vector<PedalPoint>& points = localPedalPoints[event.channel];
        const bool down = event.value >= 64;
        if (points.empty() || points.back().sample != event.sample) {
            points.push_back(PedalPoint{event.sample, down});
        } else {
            points.back().down = down;
        }
    }

    // Gain point tables for locate() restoration: volume/expression follow scheduled_ order;
    // events sharing a sample merge into one point, each field keeping its last value.
    std::array<std::vector<GainPoint>, kMidiChannelCount> localGainPoints;
    std::array<double, kMidiChannelCount> volume;
    std::array<double, kMidiChannelCount> expression;
    volume.fill(1.0);
    expression.fill(1.0);
    for (const ScheduledEvent& event : localScheduled) {
        if (event.kind != RenderEventKind::ControlChange) continue;
        if (event.controller != 7 && event.controller != 11) continue;
        const int channel = event.channel;
        if (event.controller == 7) {
            volume[channel] = static_cast<double>(event.value) / 127.0;
        } else {
            expression[channel] = static_cast<double>(event.value) / 127.0;
        }
        std::vector<GainPoint>& points = localGainPoints[channel];
        if (points.empty() || points.back().sample != event.sample) {
            points.push_back(GainPoint{event.sample, volume[channel], expression[channel]});
        } else {
            points.back().volume = volume[channel];
            points.back().expression = expression[channel];
        }
    }

    // Bend point tables for locate() restoration: same-sample bends merge into one point
    // holding the last ratio (docs/data-models.md 12.5).
    std::array<std::vector<BendPoint>, kMidiChannelCount> localBendPoints;
    for (const ScheduledEvent& event : localScheduled) {
        if (event.kind != RenderEventKind::PitchBend) continue;
        std::vector<BendPoint>& points = localBendPoints[event.channel];
        const double ratio = bendRatioFor(event.value);
        if (points.empty() || points.back().sample != event.sample) {
            points.push_back(BendPoint{event.sample, ratio});
        } else {
            points.back().ratio = ratio;
        }
    }

    const double localGainSmoothing =
        1.0 - std::exp(-1.0 / (kChannelGainSmoothingSeconds * static_cast<double>(config.sampleRate)));

    std::vector<double> localTrackLeft(localTrackParams.size(), 0.0);
    std::vector<double> localTrackRight(localTrackParams.size(), 0.0);

    // Commit: only noexcept operations from here on (scalar stores, fill, vector swap,
    // noexcept move assignment, Voice reset), so a throw can never leave a partial commit.
    Impl& impl = *impl_;
    impl.sampleRate_ = config.sampleRate;
    impl.blockSize_ = config.blockSize;
    impl.tempoMap_ = std::move(localTempoMap);
    impl.scheduled_.swap(localScheduled);
    impl.trackParams_.swap(localTrackParams);
    impl.trackMix_.swap(localTrackMix);
    impl.trackLeft_.swap(localTrackLeft);
    impl.trackRight_.swap(localTrackRight);
    for (Voice& voice : impl.voices_) {
        voice = Voice{};
    }
    impl.eventCursor_ = 0;
    impl.currentSample_ = 0;
    impl.totalFrames_ = localTotalFrames;
    impl.ignoredNoteOns_ = 0;
    impl.volume_.fill(1.0);
    impl.expression_.fill(1.0);
    impl.channelGainTarget_.fill(1.0);
    impl.channelGain_.fill(1.0);
    impl.gainSmoothing_ = localGainSmoothing;
    for (std::size_t channel = 0; channel < kMidiChannelCount; ++channel) {
        impl.gainPoints_[channel].swap(localGainPoints[channel]);
        impl.pedalPoints_[channel].swap(localPedalPoints[channel]);
        impl.bendPoints_[channel].swap(localBendPoints[channel]);
    }
    impl.pedalDown_.fill(false);
    impl.bendRatio_.fill(1.0);
    impl.audioClips_.swap(preparedAudioClips);
    impl.effects_.swap(preparedEffects);
    impl.prepared_ = true;
}


std::size_t Renderer::renderBlock(std::span<float> interleaved, std::size_t frames) {
    Impl& impl = *impl_;
    if (impl.currentSample_ >= impl.totalFrames_) {
        return 0;
    }
    const std::size_t remaining = impl.totalFrames_ - impl.currentSample_;
    const std::size_t count = std::min(
        {frames, static_cast<std::size_t>(impl.blockSize_), remaining});
    for (std::size_t i = 0; i < count; ++i) {
        impl.renderSample(impl.currentSample_, interleaved.data() + i * 2);
        impl.currentSample_ += 1;
    }
    return count;
}

std::size_t Renderer::totalFrames() const {
    return impl_->totalFrames_;
}

std::size_t Renderer::ignoredNoteOns() const {
    return impl_->ignoredNoteOns_;
}

void Renderer::locate(std::uint64_t frame) {
    Impl& impl = *impl_;
    // Defensive only: PlaybackSession never calls locate() on an unprepared renderer.
    if (!impl.prepared_) return;

    const std::size_t position =
        frame < static_cast<std::uint64_t>(impl.totalFrames_) ? static_cast<std::size_t>(frame)
                                                              : impl.totalFrames_;
    for (Voice& voice : impl.voices_) {
        voice = Voice{};
    }
    impl.eventCursor_ = static_cast<std::size_t>(
        std::lower_bound(impl.scheduled_.begin(), impl.scheduled_.end(), position,
                         [](const ScheduledEvent& event, std::size_t sample) {
                             return event.sample < sample;
                         }) -
        impl.scheduled_.begin());
    impl.currentSample_ = position;
    for (TrackMix& mix : impl.trackMix_) {
        mix.gainCurve.reset(position);
        mix.panCurve.reset(position);
    }
    // Restore the state strictly before position: events at exactly position are left for
    // the next renderBlock. channelGain jumps straight to the target with no smooth history.
    for (int channel = 0; channel < kMidiChannelCount; ++channel) {
        const std::vector<GainPoint>& points = impl.gainPoints_[channel];
        const auto it = std::lower_bound(
            points.begin(), points.end(), position,
            [](const GainPoint& point, std::size_t sample) { return point.sample < sample; });
        if (points.empty() || it == points.begin()) {
            impl.volume_[channel] = 1.0;
            impl.expression_[channel] = 1.0;
            impl.channelGainTarget_[channel] = 1.0;
            impl.channelGain_[channel] = 1.0;
        } else {
            const GainPoint& point = *(it - 1);
            impl.volume_[channel] = point.volume;
            impl.expression_[channel] = point.expression;
            impl.channelGainTarget_[channel] = point.volume * point.expression;
            impl.channelGain_[channel] = impl.channelGainTarget_[channel];
        }
        const std::vector<PedalPoint>& pedalPoints = impl.pedalPoints_[channel];
        const auto pedalIt = std::lower_bound(
            pedalPoints.begin(), pedalPoints.end(), position,
            [](const PedalPoint& point, std::size_t sample) { return point.sample < sample; });
        if (pedalPoints.empty() || pedalIt == pedalPoints.begin()) {
            impl.pedalDown_[channel] = false;
        } else {
            impl.pedalDown_[channel] = (pedalIt - 1)->down;
        }
        const std::vector<BendPoint>& bendPoints = impl.bendPoints_[channel];
        const auto bendIt = std::lower_bound(
            bendPoints.begin(), bendPoints.end(), position,
            [](const BendPoint& point, std::size_t sample) { return point.sample < sample; });
        if (bendPoints.empty() || bendIt == bendPoints.begin()) {
            impl.bendRatio_[channel] = 1.0;
        } else {
            impl.bendRatio_[channel] = (bendIt - 1)->ratio;
        }
    }
    // Effect state restarts from its prepared initial values, matching the locate rule that
    // nothing before the target sounds afterwards (docs/data-models.md 15.5). reset() only
    // zeroes state and rewinds pointers, so locate stays allocation-free.
    for (std::vector<EffectProcessor>& chain : impl.effects_) {
        for (EffectProcessor& processor : chain) {
            processor.reset();
        }
    }
}

std::uint64_t Renderer::frameForTick(core::Tick tick) const {
    const Impl& impl = *impl_;
    if (!impl.prepared_) {
        throw std::logic_error("Renderer::frameForTick called before prepare");
    }
    return impl.tempoMap_.framesForTick(tick, impl.sampleRate_);
}

std::uint64_t Renderer::positionFrames() const {
    return impl_->currentSample_;
}

OfflineRenderResult renderOffline(const RenderSnapshot& snapshot, RenderConfig config) {
    Renderer renderer(snapshot);
    renderer.prepare(config);

    OfflineRenderResult result;
    result.sampleRate = config.sampleRate;
    result.channels = 2;
    result.frameCount = renderer.totalFrames();
    result.interleaved.resize(result.frameCount * 2);

    const std::size_t blockSize = static_cast<std::size_t>(config.blockSize);
    std::size_t rendered = 0;
    while (rendered < result.frameCount) {
        const std::size_t produced = renderer.renderBlock(
            std::span<float>(result.interleaved.data() + rendered * 2,
                             result.interleaved.size() - rendered * 2),
            blockSize);
        if (produced == 0) break;
        rendered += produced;
    }
    return result;
}

}  // namespace daw::engine
