#pragma once

#include "daw/core/document.hpp"
#include "daw/core/query.hpp"

#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace daw::io {

// Rejection of a query file: bad JSON, bad envelope, unknown query op, missing or
// wrong-typed args, or an unknown track/clip ID (docs/data-models.md 11.3).
class QueryJsonError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

// JSON text for CLI query output (docs/requirements.md v0.2.0 FR-4, FR-5). Field names
// and key order match daw.project v2 (io/src/project_json.cpp) and the FR-3 command args:
//   showLine:   ppq=960 tracks=N clips=N notes=N controlEvents=N
//   summary:    compact single-line object
//               { "ppq": ..., "tracks": ..., "clips": ..., "notes": ..., "controlEvents": ... }
//   notes:      compact single-line array of
//               { "id": ..., "pitch": ..., "velocity": ..., "channel": ...,
//                 "startTick": ..., "durationTicks": ... }  (same shape as daw.project notes)
//   controls:   compact single-line array of ControlEvent objects in the same shape and
//               type-specific key sets as daw.project controlEvents
//   track/clip: compact single-line object with the daw.project field layout
//   tracks:     compact single-line array of Track objects (as in track)
//   automation: compact single-line array of AutomationLane objects (as in track)
//   markers:    compact single-line array of
//               { "id": ..., "tick": ..., "name": ... }  (same shape as daw.project markers)
//   audioSources: compact single-line array of
//               { "id": ..., "path": ..., "sampleRate": ..., "channels": ...,
//                 "frameCount": ... }  (same shape as daw.project audioSources)
//   run:        runs a daw.query file (docs/data-models.md 11.1-11.3) against a project
//               and returns the compact single-line array of results in query order
class QueryJson {
public:
    static std::string showLine(const core::ProjectSummary& summary);
    static std::string summary(const core::ProjectSummary& summary);
    static std::string notes(const std::vector<core::Note>& notes);
    static std::string controlEvents(const std::vector<core::ControlEvent>& events);
    static std::string track(const core::Track& track);
    static std::string tracks(const std::vector<core::Track>& tracks);
    static std::string automation(const std::vector<core::AutomationLane>& lanes);
    static std::string markers(const std::vector<core::Marker>& items);
    static std::string audioSources(const std::vector<core::AudioSource>& items);
    static std::string clip(const core::Clip& clip);
    static std::string timeline(const core::TimelineView& timeline);
    static std::string run(const core::Project& project, std::string_view queryJson);
};

}  // namespace daw::io
