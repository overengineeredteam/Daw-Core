#pragma once

#include "daw/core/document.hpp"

#include <cstddef>
#include <optional>
#include <string_view>
#include <vector>

namespace daw::core {

// Read-only queries over a Project for command/query consumers
// (docs/requirements.md v0.2.0 FR-4). Queries never modify the project and are
// independent of Editor::version() / baseVersion. Results are value copies, so callers
// can hold them after the Project changes.
//
// Unknown-ID behavior, fixed per function and covered by tests; none of these throw:
//   find*          return std::nullopt when the requested object, or any parent ID it
//                  belongs to, does not exist.
//   notesOfClip / controlEventsOfClip / automationOfTrack / automationPoints
//                  return std::nullopt when the parent ID (or lane parameter) does not
//                  exist; an existing parent with no children yields an empty vector.
//   listClips      returns an empty vector when trackId does not exist.
//   timelineOf     cannot fail.
//
// Copy semantics: collection results are sorted into canonical order
// (docs/data-models.md 8.2) regardless of the storage order in the given Project:
//   notes: startTick, pitch, channel, durationTicks, velocity
//   controlEvents: tick, type order, channel, number, value, program
//   clips: startTick, then id string
//   automation: parameter; points: tick
//   tracks and timeline events: project array order (already canonical in a valid Project)

struct ProjectSummary {
    int ppq = 0;
    std::size_t tracks = 0;
    std::size_t clips = 0;
    std::size_t notes = 0;
    std::size_t controlEvents = 0;
    std::size_t audioSources = 0;
};

struct TimelineView {
    std::vector<TempoEvent> tempoMap;
    std::vector<TimeSignatureEvent> timeSignatures;
    std::vector<KeySignatureEvent> keySignatures;
};

ProjectSummary summarizeProject(const Project& project);

std::vector<Track> listTracks(const Project& project);
// Canonical order (markerLess: tick, then id string); never fails.
std::vector<Marker> listMarkers(const Project& project);
// Audio sources keep the project array order (docs/data-models.md 14.1); never fails.
std::vector<AudioSource> listAudioSources(const Project& project);
std::optional<AudioSource> findAudioSource(const Project& project, std::string_view sourceId);
std::optional<Track> findTrack(const Project& project, std::string_view trackId);

std::optional<Clip> findClip(const Project& project, std::string_view clipId);
std::vector<Clip> listClips(const Project& project, std::string_view trackId);

std::optional<std::vector<Note>> notesOfClip(const Project& project, std::string_view clipId);
std::optional<std::vector<ControlEvent>> controlEventsOfClip(
    const Project& project, std::string_view clipId);
std::optional<Note> findNote(const Project& project, std::string_view clipId,
                             std::string_view noteId);
std::optional<ControlEvent> findControlEvent(const Project& project, std::string_view clipId,
                                             std::string_view eventId);

// Automation lanes are addressed by parameter ("gain"/"pan"), not by lane ID.
std::optional<std::vector<AutomationLane>> automationOfTrack(const Project& project,
                                                             std::string_view trackId);
std::optional<AutomationLane> findAutomationLane(const Project& project,
                                                 std::string_view trackId,
                                                 std::string_view parameter);
std::optional<std::vector<AutomationPoint>> automationPoints(const Project& project,
                                                             std::string_view trackId,
                                                             std::string_view parameter);
std::optional<AutomationPoint> findAutomationPoint(const Project& project,
                                                   std::string_view trackId,
                                                   std::string_view parameter, Tick tick);

TimelineView timelineOf(const Project& project);

}  // namespace daw::core
