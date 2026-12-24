#include "daw/engine/render_snapshot.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string>
#include <utility>

namespace daw::engine {
namespace {

constexpr core::TempoEvent kDefaultTempo{0, 500000};
constexpr core::TimeSignatureEvent kDefaultTimeSignature{0, 4, 4};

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
    if (!findBuiltinPreset(track.instrument.id, track.instrument.preset).has_value()) {
        throw std::invalid_argument(where + "uses unknown instrument '" + track.instrument.id +
                                    "' / preset '" + track.instrument.preset + "'");
    }
}

RenderTrack makeRenderTrack(const core::Track& track, bool anySolo) {
    RenderTrack result;
    result.gain = track.gain;
    result.pan = track.pan;
    result.audible = anySolo ? (track.solo && !track.mute) : !track.mute;
    result.preset = *findBuiltinPreset(track.instrument.id, track.instrument.preset);
    for (const auto& lane : track.automation) {
        if (core::isAutomationParameter(lane.parameter)) {
            result.automation.push_back(RenderAutomationLane{lane.parameter, lane.points});
        }
    }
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

}  // namespace

RenderSnapshot buildRenderSnapshot(const core::Project& project) {
    RenderSnapshot snapshot;
    snapshot.ppq = project.ppq;
    snapshot.tempoMap = normalizeTimeline(project.tempoMap, kDefaultTempo);
    snapshot.timeSignatures = normalizeTimeline(project.timeSignatures, kDefaultTimeSignature);

    bool anySolo = false;
    for (const auto& track : project.tracks) anySolo = anySolo || track.solo;

    snapshot.tracks.reserve(project.tracks.size());
    std::uint32_t nextInstance = 1;
    for (std::size_t trackIndex = 0; trackIndex < project.tracks.size(); ++trackIndex) {
        const core::Track& track = project.tracks[trackIndex];
        validateTrack(track, trackIndex);
        snapshot.tracks.push_back(makeRenderTrack(track, anySolo));

        for (const auto& clip : canonicalClips(track)) {
            const core::Tick windowStart = clip.startTick;
            const core::Tick windowEnd = clip.startTick + clip.lengthTicks;
            for (const auto& note : canonicalNotes(clip)) {
                if (note.durationTicks == 0 || note.velocity == 0) continue;
                const core::Tick start = clip.startTick + note.startTick;
                if (start < windowStart || start >= windowEnd) continue;
                const core::Tick end = std::min(start + note.durationTicks, windowEnd);
                const std::uint32_t instance = nextInstance++;
                snapshot.events.push_back(RenderEvent{start, RenderEventKind::NoteOn, trackIndex,
                                                      note.pitch, note.velocity, instance,
                                                      note.channel, 0, 0});
                snapshot.events.push_back(RenderEvent{end, RenderEventKind::NoteOff, trackIndex,
                                                      note.pitch, note.velocity, instance,
                                                      note.channel, 0, 0});
            }
        }
    }

    std::sort(snapshot.events.begin(), snapshot.events.end(), renderEventLess);
    snapshot.endTick = snapshot.events.empty() ? 0 : snapshot.events.back().tick;
    return snapshot;
}

}  // namespace daw::engine
