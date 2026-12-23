#pragma once

#include "daw/core/document.hpp"
#include "daw/core/query.hpp"

#include <string>

namespace daw::io {

// JSON text for CLI query output (docs/requirements.md v0.2.0 FR-4, FR-5). Field names
// and key order match daw.project v2 (io/src/project_json.cpp) and the FR-3 command args:
//   showLine:   ppq=960 tracks=N clips=N notes=N controlEvents=N
//   notes:      compact single-line array of
//               { "id": ..., "pitch": ..., "velocity": ..., "channel": ...,
//                 "startTick": ..., "durationTicks": ... }  (same shape as daw.project notes)
//   controls:   compact single-line array of ControlEvent objects in the same shape and
//               type-specific key sets as daw.project controlEvents
//   track/clip: compact single-line object with the daw.project field layout
class QueryJson {
public:
    static std::string showLine(const core::ProjectSummary& summary);
    static std::string notes(const std::vector<core::Note>& notes);
    static std::string controlEvents(const std::vector<core::ControlEvent>& events);
    static std::string track(const core::Track& track);
    static std::string clip(const core::Clip& clip);
    static std::string timeline(const core::TimelineView& timeline);
};

}  // namespace daw::io
