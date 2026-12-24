#include "daw/engine/renderer.hpp"

#include "daw/core/tempo_map.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <stdexcept>
#include <vector>

namespace daw::engine {
namespace {

constexpr std::size_t kMaxVoices = 64;
constexpr double kReferencePitchHz = 440.0;
constexpr int kReferencePitch = 69;
constexpr double kAmplitudeScale = 0.1;
constexpr double kFilterBypassRatio = 0.45;

struct ScheduledEvent {
    std::size_t sample = 0;
    std::size_t trackIndex = 0;
    int pitch = 0;
    int velocity = 0;
    std::uint32_t noteInstance = 0;
    RenderEventKind kind = RenderEventKind::NoteOn;
    int channel = 0;
};

struct TrackVoiceParams {
    Waveform waveform = Waveform::Sine;
    std::size_t attackSamples = 0;
    std::size_t decaySamples = 0;
    std::size_t releaseSamples = 0;
    double sustainLevel = 1.0;
    double filterAlpha = 1.0;
};

struct Voice {
    bool active = false;
    bool releasing = false;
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

}  // namespace

struct Renderer::Impl {
    explicit Impl(const RenderSnapshot& snapshot) : snapshot(snapshot) {}

    const RenderSnapshot& snapshot;
    int sampleRate = 48000;
    int blockSize = 512;
    std::vector<ScheduledEvent> scheduled;
    std::vector<TrackVoiceParams> trackParams;
    std::vector<double> trackLeft;
    std::vector<double> trackRight;
    std::array<Voice, kMaxVoices> voices{};
    std::size_t eventCursor = 0;
    std::size_t currentSample = 0;
    std::size_t totalFrames = 0;
    std::size_t ignoredNoteOns = 0;

    void startNoteOn(const ScheduledEvent& event) {
        Voice* slot = nullptr;
        for (std::size_t i = 0; i < voices.size(); ++i) {
            if (!voices[i].active) {
                slot = &voices[i];
                break;
            }
        }
        if (slot == nullptr) {
            ++ignoredNoteOns;
            return;
        }
        const TrackVoiceParams& params = trackParams[event.trackIndex];
        slot->active = true;
        slot->releasing = false;
        slot->noteInstance = event.noteInstance;
        slot->trackIndex = event.trackIndex;
        slot->channel = event.channel;
        slot->waveform = params.waveform;
        slot->attackSamples = params.attackSamples;
        slot->decaySamples = params.decaySamples;
        slot->releaseSamples = params.releaseSamples;
        slot->sustainLevel = params.sustainLevel;
        slot->filterAlpha = params.filterAlpha;
        slot->phase = 0.0;
        slot->phaseIncrement = 2.0 * std::numbers::pi * kReferencePitchHz *
                               std::exp2(static_cast<double>(event.pitch - kReferencePitch) / 12.0) /
                               static_cast<double>(sampleRate);
        slot->amplitude =
            static_cast<double>(event.velocity) / 127.0 * kAmplitudeScale;
        slot->envelope = 0.0;
        slot->age = 0;
        slot->releaseStart = 0.0;
        slot->releaseAge = 0;
        slot->filterState = 0.0;
    }

    void startNoteOff(const ScheduledEvent& event) {
        for (std::size_t i = 0; i < voices.size(); ++i) {
            Voice& voice = voices[i];
            if (!voice.active || voice.releasing ||
                voice.noteInstance != event.noteInstance) {
                continue;
            }
            voice.releaseStart = envelopeForAge(voice);
            voice.releaseAge = 0;
            voice.releasing = true;
            if (voice.releaseSamples == 0) {
                voice.active = false;
            }
            return;
        }
    }

    void renderSample(std::size_t absoluteSample, float* output) {
        while (eventCursor < scheduled.size() &&
               scheduled[eventCursor].sample == absoluteSample) {
            const ScheduledEvent& event = scheduled[eventCursor];
            if (event.kind == RenderEventKind::NoteOn) {
                startNoteOn(event);
            } else if (event.kind == RenderEventKind::NoteOff) {
                startNoteOff(event);
            }
            ++eventCursor;
        }

        std::fill(trackLeft.begin(), trackLeft.end(), 0.0);
        std::fill(trackRight.begin(), trackRight.end(), 0.0);

        // Fixed pool-index order keeps floating-point summation deterministic.
        for (Voice& voice : voices) {
            if (!voice.active) continue;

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
            // E-2 uses fixed unity gain per track; gain/pan/audible belong to E-3.
            trackLeft[voice.trackIndex] += x;
            trackRight[voice.trackIndex] += x;

            voice.phase += voice.phaseIncrement;
            voice.age += 1;
            if (voice.releasing) {
                voice.releaseAge += 1;
                if (voice.releaseAge >= voice.releaseSamples) {
                    voice.active = false;
                }
            }
        }

        double left = 0.0;
        double right = 0.0;
        for (std::size_t track = 0; track < trackParams.size(); ++track) {
            left += trackLeft[track];
            right += trackRight[track];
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

    // Built first so an invalid tempoMap throws before any renderer state is modified.
    const core::TempoMap tempoMap(impl_->snapshot.tempoMap);

    Impl& impl = *impl_;
    impl.sampleRate = config.sampleRate;
    impl.blockSize = config.blockSize;

    impl.trackParams.clear();
    impl.trackParams.reserve(impl.snapshot.tracks.size());
    for (const RenderTrack& track : impl.snapshot.tracks) {
        impl.trackParams.push_back(makeTrackVoiceParams(track.preset, config.sampleRate));
    }

    impl.scheduled.clear();
    impl.scheduled.reserve(impl.snapshot.events.size());
    for (const RenderEvent& event : impl.snapshot.events) {
        if (event.kind != RenderEventKind::NoteOn && event.kind != RenderEventKind::NoteOff) {
            continue;
        }
        if (event.trackIndex >= impl.trackParams.size()) {
            throw std::invalid_argument("RenderSnapshot: event references an unknown track");
        }
        ScheduledEvent scheduled;
        scheduled.sample =
            static_cast<std::size_t>(tempoMap.framesForTick(event.tick, config.sampleRate));
        scheduled.trackIndex = event.trackIndex;
        scheduled.pitch = event.pitch;
        scheduled.velocity = event.velocity;
        scheduled.noteInstance = event.noteInstance;
        scheduled.kind = event.kind;
        scheduled.channel = event.channel;
        impl.scheduled.push_back(scheduled);
    }
    // Stable: same-sample events keep the snapshot's tick -> kind -> noteInstance order.
    std::stable_sort(impl.scheduled.begin(), impl.scheduled.end(),
                     [](const ScheduledEvent& left, const ScheduledEvent& right) {
                         return left.sample < right.sample;
                     });

    impl.totalFrames = 0;
    std::vector<std::size_t> lastNoteOff(impl.trackParams.size(), 0);
    std::vector<bool> hasNoteOff(impl.trackParams.size(), false);
    for (const ScheduledEvent& event : impl.scheduled) {
        if (event.kind != RenderEventKind::NoteOff) continue;
        lastNoteOff[event.trackIndex] =
            std::max(lastNoteOff[event.trackIndex], event.sample);
        hasNoteOff[event.trackIndex] = true;
    }
    for (std::size_t track = 0; track < impl.trackParams.size(); ++track) {
        if (!hasNoteOff[track]) continue;
        impl.totalFrames = std::max(
            impl.totalFrames, lastNoteOff[track] + impl.trackParams[track].releaseSamples);
    }

    impl.trackLeft.assign(impl.trackParams.size(), 0.0);
    impl.trackRight.assign(impl.trackParams.size(), 0.0);
    for (Voice& voice : impl.voices) {
        voice = Voice{};
    }
    impl.eventCursor = 0;
    impl.currentSample = 0;
    impl.ignoredNoteOns = 0;
}

std::size_t Renderer::renderBlock(std::span<float> interleaved, std::size_t frames) {
    Impl& impl = *impl_;
    if (impl.currentSample >= impl.totalFrames) {
        return 0;
    }
    const std::size_t remaining = impl.totalFrames - impl.currentSample;
    const std::size_t count = std::min(
        {frames, static_cast<std::size_t>(impl.blockSize), remaining});
    for (std::size_t i = 0; i < count; ++i) {
        impl.renderSample(impl.currentSample, interleaved.data() + i * 2);
        impl.currentSample += 1;
    }
    return count;
}

std::size_t Renderer::totalFrames() const {
    return impl_->totalFrames;
}

std::size_t Renderer::ignoredNoteOns() const {
    return impl_->ignoredNoteOns;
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
