#include "daw/engine/render_snapshot.hpp"

#include "daw/engine/effects.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace daw::engine {
namespace {

constexpr core::TempoEvent kDefaultTempo{0, 500000};
constexpr core::TimeSignatureEvent kDefaultTimeSignature{0, 4, 4};
constexpr const char* kSamplerInstrumentId = "builtin.sampler";

bool isSamplerInstrument(const core::Track& track) {
    return track.instrument.id == kSamplerInstrumentId;
}

bool isStrictlySortedFromZero(const std::vector<core::TempoEvent>& events) {
    if (events.empty() || events.front().tick != 0) return false;
    for (std::size_t i = 1; i < events.size(); ++i) {
        if (events[i].tick <= events[i - 1].tick) return false;
    }
    return true;
}

bool isStrictlySortedFromZero(const std::vector<core::TimeSignatureEvent>& events) {
    if (events.empty() || events.front().tick != 0) return false;
    for (std::size_t i = 1; i < events.size(); ++i) {
        if (events[i].tick <= events[i - 1].tick) return false;
    }
    return true;
}

// Validated projects pass through untouched (docs/data-models.md 9.5); the fallback
// repairs unvalidated input just enough for TempoMap to accept it. Negative first
// ticks are left for TempoMap to reject rather than silently rewritten here.
template <typename Event>
std::vector<Event> normalizeTimeline(const std::vector<Event>& input, const Event& fallback) {
    if (isStrictlySortedFromZero(input)) return input;
    if (input.empty()) return {fallback};

    std::vector<Event> sorted = input;
    std::stable_sort(sorted.begin(), sorted.end(),
                     [](const Event& left, const Event& right) { return left.tick < right.tick; });

    std::vector<Event> deduplicated;
    deduplicated.reserve(sorted.size());
    // Later entries at the same tick win, matching the "last writer overwrites" rule.
    for (const Event& event : sorted) {
        if (!deduplicated.empty() && deduplicated.back().tick == event.tick) {
            deduplicated.back() = event;
        } else {
            deduplicated.push_back(event);
        }
    }
    if (deduplicated.front().tick > 0) deduplicated.insert(deduplicated.begin(), fallback);
    return deduplicated;
}

void validateTrack(const core::Track& track, std::size_t index) {
    const std::string where = "track " + std::to_string(index) + " ";
    if (!std::isfinite(track.gain)) {
        throw std::invalid_argument(where + "gain must be finite");
    }
    if (!(track.pan >= -1.0 && track.pan <= 1.0)) {
        throw std::invalid_argument(where + "pan must be in -1..1");
    }
    // builtin.sampler names an audio source in instrument.preset; it has no synth preset.
    if (!isSamplerInstrument(track) &&
        !findBuiltinPreset(track.instrument.id, track.instrument.preset).has_value()) {
        throw std::invalid_argument(where + "uses unknown instrument '" + track.instrument.id +
                                    "' / preset '" + track.instrument.preset + "'");
    }
}

RenderTrack makeRenderTrack(const core::Track& track, bool anySolo) {
    RenderTrack result;
    result.gain = track.gain;
    result.pan = track.pan;
    result.audible = anySolo ? (track.solo && !track.mute) : !track.mute;
    // Leave RenderTrack.preset at SynthPreset{} for the sampler: the renderer never reads
    // preset parameters of a sampler track (docs/requirements.md v0.8.0 FR-3).
    if (!isSamplerInstrument(track)) {
        result.preset = *findBuiltinPreset(track.instrument.id, track.instrument.preset);
    }
    for (const auto& lane : track.automation) {
        if (core::isAutomationParameter(lane.parameter)) {
            result.automation.push_back(RenderAutomationLane{lane.parameter, lane.points});
        }
    }
    // Chain order is semantic (docs/data-models.md 15.1): copy as-is, never sort here.
    result.effects = track.effects;
    return result;
}

std::vector<core::Clip> canonicalClips(const core::Track& track) {
    std::vector<core::Clip> clips = track.clips;
    std::stable_sort(clips.begin(), clips.end(), core::clipLess);
    return clips;
}

std::vector<core::Note> canonicalNotes(const core::Clip& clip) {
    std::vector<core::Note> notes = clip.notes;
    std::stable_sort(notes.begin(), notes.end(), core::noteLess);
    return notes;
}

bool renderEventLess(const RenderEvent& left, const RenderEvent& right) {
    if (left.tick != right.tick) return left.tick < right.tick;
    const int leftKind = static_cast<int>(left.kind);
    const int rightKind = static_cast<int>(right.kind);
    if (leftKind != rightKind) return leftKind < rightKind;
    return left.noteInstance < right.noteInstance;
}

bool isExpandedControlEvent(const core::ControlEvent& event) {
    if (event.type == core::ControlEventType::PitchBend) return true;
    return event.type == core::ControlEventType::ControlChange &&
           (event.number == 7 || event.number == 11 || event.number == 64);
}

void validateControlEvent(const core::Clip& clip, const core::ControlEvent& event) {
    const bool isPitchBend = event.type == core::ControlEventType::PitchBend;
    if (event.tick < 0 || clip.startTick > core::kMaxTick - event.tick) {
        throw std::invalid_argument("render snapshot: control event tick out of range");
    }
    if (event.channel < 0 || event.channel > 15) {
        throw std::invalid_argument("render snapshot: control event channel out of range");
    }
    const int maxValue = isPitchBend ? 16383 : 127;
    if (event.value < 0 || event.value > maxValue) {
        throw std::invalid_argument("render snapshot: control event value out of range");
    }
}

RenderEvent makeControlRenderEvent(std::size_t trackIndex, const core::ControlEvent& event,
                                   core::Tick tick) {
    const bool isPitchBend = event.type == core::ControlEventType::PitchBend;
    return RenderEvent{tick,
                       isPitchBend ? RenderEventKind::PitchBend
                                   : RenderEventKind::ControlChange,
                       trackIndex,
                       0,
                       0,
                       0,
                       event.channel,
                       isPitchBend ? 0 : event.number,
                       event.value};
}

void appendControlEvent(std::vector<RenderEvent>& events, std::size_t trackIndex,
                        const core::Clip& clip, core::Tick windowStart, core::Tick windowEnd,
                        const core::ControlEvent& event) {
    if (!isExpandedControlEvent(event)) return;
    validateControlEvent(clip, event);

    const core::Tick tick = clip.startTick + event.tick;
    if (tick < windowStart || tick >= windowEnd) return;
    events.push_back(makeControlRenderEvent(trackIndex, event, tick));
}

// Looped control events repeat at rel + k * loopTicks (docs/data-models.md 14.5). Events
// at rel >= loopTicks are hidden by the loop region; validation still runs first, as for
// out-of-window events in non-looped clips.
void appendLoopedControlEvent(std::vector<RenderEvent>& events, std::size_t trackIndex,
                              const core::Clip& clip, core::Tick windowStart,
                              core::Tick windowEnd, const core::ControlEvent& event) {
    if (!isExpandedControlEvent(event)) return;
    validateControlEvent(clip, event);
    if (event.tick >= clip.loopTicks) return;

    for (core::Tick cycleStart = 0; cycleStart < clip.lengthTicks;) {
        // Overflow-safe form of rel + k * loopTicks < clip.lengthTicks and the cycle end.
        if (event.tick >= clip.lengthTicks - cycleStart) break;
        const bool finalCycle = clip.loopTicks > clip.lengthTicks - cycleStart;
        const core::Tick relStart = event.tick + cycleStart;
        if (clip.startTick > core::kMaxTick - relStart) {
            throw std::invalid_argument("render snapshot: control event tick out of range");
        }
        const core::Tick tick = clip.startTick + relStart;
        if (tick >= windowStart && tick < windowEnd) {
            events.push_back(makeControlRenderEvent(trackIndex, event, tick));
        }
        if (finalCycle) break;
        cycleStart += clip.loopTicks;
    }
}

void appendNoteEvents(std::vector<RenderEvent>& events, std::size_t trackIndex,
                      core::Tick start, core::Tick end, const core::Note& note,
                      std::uint32_t instance) {
    events.push_back(RenderEvent{start, RenderEventKind::NoteOn, trackIndex, note.pitch,
                                 note.velocity, instance, note.channel, 0, 0});
    events.push_back(RenderEvent{end, RenderEventKind::NoteOff, trackIndex, note.pitch,
                                 note.velocity, instance, note.channel, 0, 0});
}

void appendClipNotes(std::vector<RenderEvent>& events, std::size_t trackIndex,
                     const core::Clip& clip, std::uint32_t& nextInstance) {
    const core::Tick windowStart = clip.startTick;
    const core::Tick windowEnd = clip.startTick + clip.lengthTicks;
    const std::vector<core::Note> notes = canonicalNotes(clip);
    // Unvalidated loop fields fall back to non-looped expansion (14.5); validation owns
    // the loopEnabled/loopTicks combination rules.
    const bool looped = clip.loopEnabled && clip.loopTicks > 0;
    if (!looped) {
        for (const auto& note : notes) {
            if (note.durationTicks == 0 || note.velocity == 0) continue;
            const core::Tick start = clip.startTick + note.startTick;
            if (start < windowStart || start >= windowEnd) continue;
            const core::Tick end = std::min(start + note.durationTicks, windowEnd);
            const std::uint32_t instance = nextInstance++;
            appendNoteEvents(events, trackIndex, start, end, note, instance);
        }
        return;
    }

    // Instance order: k ascending, then canonical note order within each cycle (14.5).
    for (core::Tick cycleStart = 0; cycleStart < clip.lengthTicks;) {
        const bool finalCycle = clip.loopTicks > clip.lengthTicks - cycleStart;
        const core::Tick cycleEnd = finalCycle ? clip.lengthTicks : cycleStart + clip.loopTicks;
        for (const auto& note : notes) {
            if (note.durationTicks == 0 || note.velocity == 0) continue;
            if (note.startTick < 0 || note.startTick >= clip.loopTicks) continue;
            if (note.startTick >= clip.lengthTicks - cycleStart) continue;
            const core::Tick relStart = note.startTick + cycleStart;
            // The end is truncated to the cycle end first, then (via cycleEnd) to the window.
            const core::Tick relEnd = note.durationTicks > cycleEnd - relStart
                                          ? cycleEnd
                                          : relStart + note.durationTicks;
            if (relEnd <= relStart) continue;
            const core::Tick start = clip.startTick + relStart;
            if (start < windowStart || start >= windowEnd) continue;
            const core::Tick end = clip.startTick + relEnd;
            const std::uint32_t instance = nextInstance++;
            appendNoteEvents(events, trackIndex, start, end, note, instance);
        }
        if (finalCycle) break;
        cycleStart += clip.loopTicks;
    }
}

const core::AudioSource* findProjectAudioSource(const core::Project& project,
                                                const std::string& id) {
    for (const auto& source : project.audioSources) {
        if (source.id == id) return &source;
    }
    return nullptr;
}

// Resolves one referenced audio source (audio clip sourceId or sampler preset) once,
// validating its Project.audioSources entry and its AudioSourceTable buffer
// (docs/data-models.md 14.6). With a null table the table-less overload reports that
// audio data is required.
void resolveAudioSource(const core::Project& project, const AudioSourceTable* audio,
                        const std::string& sourceId, bool fromAudioClip,
                        std::map<std::string, RenderAudioSource>& resolved) {
    if (resolved.find(sourceId) != resolved.end()) return;
    if (audio == nullptr) {
        throw std::invalid_argument("render snapshot: audio data is required for '" + sourceId +
                                    "'");
    }
    const core::AudioSource* source = findProjectAudioSource(project, sourceId);
    if (source == nullptr) {
        // The sampler has no dedicated snapshot message for a missing project entry; it
        // folds into the missing-data message (v0.8.0 FR-3 / data-models 14.6).
        if (fromAudioClip) {
            throw std::invalid_argument("render snapshot: audio clip source '" + sourceId +
                                        "' does not exist");
        }
        throw std::invalid_argument("render snapshot: audio data is missing for '" + sourceId +
                                    "'");
    }
    const auto tableIt = audio->find(sourceId);
    if (tableIt == audio->end()) {
        throw std::invalid_argument("render snapshot: audio data is missing for '" + sourceId +
                                    "'");
    }
    if (source->sampleRate < 1 || source->sampleRate > 0x7FFFFFFF) {
        throw std::invalid_argument("render snapshot: audio source '" + sourceId +
                                    "' has invalid sample rate");
    }
    if (source->channels != 2) {
        throw std::invalid_argument("render snapshot: audio source '" + sourceId +
                                    "' channels must be 2");
    }
    const AudioSourceBuffer& buffer = tableIt->second;
    if (buffer.sampleRate != source->sampleRate ||
        static_cast<std::uint64_t>(buffer.frameCount) != source->frameCount ||
        !buffer.interleaved || buffer.interleaved->size() != buffer.frameCount * 2) {
        throw std::invalid_argument("render snapshot: audio data for '" + sourceId +
                                    "' does not match the project");
    }
    RenderAudioSource renderSource;
    renderSource.id = sourceId;
    renderSource.sampleRate = source->sampleRate;
    renderSource.frameCount = static_cast<std::size_t>(source->frameCount);
    renderSource.interleaved = buffer.interleaved;
    resolved.emplace(sourceId, std::move(renderSource));
}

struct PendingAudioClip {
    RenderAudioClip clip;
    std::string sourceId;
};

RenderSnapshot buildSnapshot(const core::Project& project, const AudioSourceTable* audio) {
    RenderSnapshot snapshot;
    snapshot.ppq = project.ppq;
    snapshot.tempoMap = normalizeTimeline(project.tempoMap, kDefaultTempo);
    snapshot.timeSignatures = normalizeTimeline(project.timeSignatures, kDefaultTimeSignature);

    bool anySolo = false;
    for (const auto& track : project.tracks) anySolo = anySolo || track.solo;

    snapshot.tracks.reserve(project.tracks.size());
    std::uint32_t nextInstance = 1;
    std::map<std::string, RenderAudioSource> resolvedSources;
    std::vector<PendingAudioClip> pendingClips;
    std::vector<std::pair<std::size_t, std::string>> pendingSamplers;

    for (std::size_t trackIndex = 0; trackIndex < project.tracks.size(); ++trackIndex) {
        const core::Track& track = project.tracks[trackIndex];
        validateTrack(track, trackIndex);
        snapshot.tracks.push_back(makeRenderTrack(track, anySolo));
        // Per track the instrument is inspected before the track's clips (14.6).
        if (isSamplerInstrument(track)) {
            resolveAudioSource(project, audio, track.instrument.preset, false,
                               resolvedSources);
            pendingSamplers.emplace_back(trackIndex, track.instrument.preset);
        }
        // Effects are validated after the track fields and sampler reference but before
        // the track's clips (docs/data-models.md 15.5), in chain order.
        for (const auto& effect : track.effects) {
            validateEffectParameters(effect, "render snapshot: ");
        }

        for (const auto& clip : canonicalClips(track)) {
            if (clip.kind == core::ClipKind::Audio) {
                resolveAudioSource(project, audio, clip.sourceId, true, resolvedSources);
                if (!std::isfinite(clip.gain)) {
                    throw std::invalid_argument("render snapshot: audio clip gain must be finite");
                }
                if (clip.gain < 0) {
                    throw std::invalid_argument(
                        "render snapshot: audio clip gain must not be negative");
                }
                RenderAudioClip renderClip;
                renderClip.startTick = clip.startTick;
                renderClip.lengthTicks = clip.lengthTicks;
                renderClip.trackIndex = trackIndex;
                renderClip.sourceOffsetTicks = clip.sourceOffsetTicks;
                renderClip.gain = clip.gain;
                renderClip.fadeInTicks = clip.fadeInTicks;
                renderClip.fadeOutTicks = clip.fadeOutTicks;
                renderClip.loopEnabled = clip.loopEnabled;
                renderClip.loopTicks = clip.loopTicks;
                pendingClips.push_back(PendingAudioClip{renderClip, clip.sourceId});
                continue;
            }

            appendClipNotes(snapshot.events, trackIndex, clip, nextInstance);
            const core::Tick windowStart = clip.startTick;
            const core::Tick windowEnd = clip.startTick + clip.lengthTicks;
            const bool looped = clip.loopEnabled && clip.loopTicks > 0;
            // Array order is canonical for validated projects; unvalidated input keeps it
            // so same-tick same-kind control events retain their insertion order.
            for (const auto& event : clip.controlEvents) {
                if (looped) {
                    appendLoopedControlEvent(snapshot.events, trackIndex, clip, windowStart,
                                             windowEnd, event);
                } else {
                    appendControlEvent(snapshot.events, trackIndex, clip, windowStart, windowEnd,
                                       event);
                }
            }
        }
    }

    // Stable so same-tick same-kind control events keep their insertion order.
    std::stable_sort(snapshot.events.begin(), snapshot.events.end(), renderEventLess);

    snapshot.audioSources.reserve(resolvedSources.size());
    for (auto& entry : resolvedSources) {
        snapshot.audioSources.push_back(std::move(entry.second));
    }
    std::sort(snapshot.audioSources.begin(), snapshot.audioSources.end(),
              [](const RenderAudioSource& left, const RenderAudioSource& right) {
                  return left.id < right.id;
              });
    std::map<std::string, std::size_t> sourceIndices;
    for (std::size_t i = 0; i < snapshot.audioSources.size(); ++i) {
        sourceIndices.emplace(snapshot.audioSources[i].id, i);
    }

    snapshot.audioClips.reserve(pendingClips.size());
    for (auto& pending : pendingClips) {
        pending.clip.sourceIndex = sourceIndices.at(pending.sourceId);
        snapshot.audioClips.push_back(pending.clip);
    }
    for (const auto& sampler : pendingSamplers) {
        snapshot.tracks[sampler.first].samplerSourceIndex =
            static_cast<int>(sourceIndices.at(sampler.second));
    }

    core::Tick endTick = snapshot.events.empty() ? 0 : snapshot.events.back().tick;
    for (const auto& clip : snapshot.audioClips) {
        if (clip.lengthTicks > 0) {
            endTick = std::max(endTick, clip.startTick + clip.lengthTicks);
        }
    }
    snapshot.endTick = endTick;
    return snapshot;
}

}  // namespace

RenderSnapshot buildRenderSnapshot(const core::Project& project) {
    return buildSnapshot(project, nullptr);
}

RenderSnapshot buildRenderSnapshot(const core::Project& project, const AudioSourceTable& audio) {
    return buildSnapshot(project, &audio);
}

}  // namespace daw::engine
