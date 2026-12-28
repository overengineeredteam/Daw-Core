#include "daw/core/query.hpp"

#include <algorithm>

namespace daw::core {
namespace {

const Track* locateTrack(const Project& project, std::string_view trackId) {
    for (const Track& track : project.tracks) {
        if (track.id == trackId) return &track;
    }
    return nullptr;
}

struct ClipLocation {
    const Track* track = nullptr;
    const Clip* clip = nullptr;
};

ClipLocation locateClip(const Project& project, std::string_view clipId) {
    for (const Track& track : project.tracks) {
        for (const Clip& clip : track.clips) {
            if (clip.id == clipId) return ClipLocation{&track, &clip};
        }
    }
    return ClipLocation{};
}

Clip sortedClip(const Clip& clip) {
    Clip copy = clip;
    sortNotes(copy.notes);
    sortControlEvents(copy.controlEvents);
    return copy;
}

Track sortedTrack(const Track& track) {
    Track copy = track;
    for (Clip& clip : copy.clips) clip = sortedClip(clip);
    for (AutomationLane& lane : copy.automation) sortAutomationPoints(lane.points);
    sortAutomation(copy.automation);
    return copy;
}

}  // namespace

ProjectSummary summarizeProject(const Project& project) {
    ProjectSummary summary;
    summary.ppq = project.ppq;
    summary.tracks = project.tracks.size();
    summary.audioSources = project.audioSources.size();
    for (const Track& track : project.tracks) {
        summary.clips += track.clips.size();
        for (const Clip& clip : track.clips) {
            summary.notes += clip.notes.size();
            summary.controlEvents += clip.controlEvents.size();
        }
    }
    return summary;
}

std::vector<Track> listTracks(const Project& project) {
    std::vector<Track> tracks;
    tracks.reserve(project.tracks.size());
    for (const Track& track : project.tracks) tracks.push_back(sortedTrack(track));
    return tracks;
}

std::vector<Marker> listMarkers(const Project& project) {
    std::vector<Marker> markers = project.markers;
    sortMarkers(markers);
    return markers;
}

std::vector<AudioSource> listAudioSources(const Project& project) {
    return project.audioSources;
}

std::optional<AudioSource> findAudioSource(const Project& project, std::string_view sourceId) {
    for (const AudioSource& source : project.audioSources) {
        if (source.id == sourceId) return source;
    }
    return std::nullopt;
}

std::optional<Track> findTrack(const Project& project, std::string_view trackId) {
    const Track* track = locateTrack(project, trackId);
    if (track == nullptr) return std::nullopt;
    return sortedTrack(*track);
}

std::optional<Clip> findClip(const Project& project, std::string_view clipId) {
    const ClipLocation location = locateClip(project, clipId);
    if (location.clip == nullptr) return std::nullopt;
    return sortedClip(*location.clip);
}

std::vector<Clip> listClips(const Project& project, std::string_view trackId) {
    const Track* track = locateTrack(project, trackId);
    if (track == nullptr) return {};
    std::vector<Clip> clips;
    clips.reserve(track->clips.size());
    for (const Clip& clip : track->clips) clips.push_back(sortedClip(clip));
    // Same order as sortClips (docs/data-models.md 8.2): startTick, then id lexicographically.
    std::stable_sort(clips.begin(), clips.end(), clipLess);
    return clips;
}

std::optional<std::vector<Note>> notesOfClip(const Project& project, std::string_view clipId) {
    const ClipLocation location = locateClip(project, clipId);
    if (location.clip == nullptr) return std::nullopt;
    std::vector<Note> notes = location.clip->notes;
    sortNotes(notes);
    return notes;
}

std::optional<std::vector<ControlEvent>> controlEventsOfClip(
    const Project& project, std::string_view clipId) {
    const ClipLocation location = locateClip(project, clipId);
    if (location.clip == nullptr) return std::nullopt;
    std::vector<ControlEvent> events = location.clip->controlEvents;
    sortControlEvents(events);
    return events;
}

std::optional<Note> findNote(const Project& project, std::string_view clipId,
                             std::string_view noteId) {
    const ClipLocation location = locateClip(project, clipId);
    if (location.clip == nullptr) return std::nullopt;
    for (const Note& note : location.clip->notes) {
        if (note.id == noteId) return note;
    }
    return std::nullopt;
}

std::optional<ControlEvent> findControlEvent(const Project& project, std::string_view clipId,
                                             std::string_view eventId) {
    const ClipLocation location = locateClip(project, clipId);
    if (location.clip == nullptr) return std::nullopt;
    for (const ControlEvent& event : location.clip->controlEvents) {
        if (event.id == eventId) return event;
    }
    return std::nullopt;
}

std::optional<std::vector<AutomationLane>> automationOfTrack(const Project& project,
                                                             std::string_view trackId) {
    const Track* track = locateTrack(project, trackId);
    if (track == nullptr) return std::nullopt;
    std::vector<AutomationLane> lanes = track->automation;
    for (AutomationLane& lane : lanes) sortAutomationPoints(lane.points);
    sortAutomation(lanes);
    return lanes;
}

std::optional<AutomationLane> findAutomationLane(const Project& project,
                                                 std::string_view trackId,
                                                 std::string_view parameter) {
    const Track* track = locateTrack(project, trackId);
    if (track == nullptr) return std::nullopt;
    for (const AutomationLane& lane : track->automation) {
        if (lane.parameter == parameter) {
            AutomationLane copy = lane;
            sortAutomationPoints(copy.points);
            return copy;
        }
    }
    return std::nullopt;
}

std::optional<std::vector<AutomationPoint>> automationPoints(const Project& project,
                                                             std::string_view trackId,
                                                             std::string_view parameter) {
    const auto lane = findAutomationLane(project, trackId, parameter);
    if (!lane) return std::nullopt;
    return lane->points;
}

std::optional<AutomationPoint> findAutomationPoint(const Project& project,
                                                   std::string_view trackId,
                                                   std::string_view parameter, Tick tick) {
    const Track* track = locateTrack(project, trackId);
    if (track == nullptr) return std::nullopt;
    for (const AutomationLane& lane : track->automation) {
        if (lane.parameter != parameter) continue;
        for (const AutomationPoint& point : lane.points) {
            if (point.tick == tick) return point;
        }
        return std::nullopt;
    }
    return std::nullopt;
}

TimelineView timelineOf(const Project& project) {
    TimelineView view;
    view.tempoMap = project.tempoMap;
    view.timeSignatures = project.timeSignatures;
    view.keySignatures = project.keySignatures;
    return view;
}

}  // namespace daw::core
