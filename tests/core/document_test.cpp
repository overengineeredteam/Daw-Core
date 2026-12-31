#include "test_framework.hpp"

#include "daw/core/document.hpp"
#include "daw/core/editor.hpp"
#include "daw/io/project_json.hpp"

#include <new>
#include <stdexcept>

#include <string>
#include <vector>

using namespace daw::core;
using namespace daw::test;

TEST_CASE(documentControlEventTypeNamesRoundTrip) {
    const ControlEventType types[] = {
        ControlEventType::ControlChange,
        ControlEventType::ProgramChange,
        ControlEventType::PitchBend,
        ControlEventType::PolyPressure,
        ControlEventType::ChannelPressure,
    };
    CHECK(controlEventTypeName(ControlEventType::ControlChange) == "control_change");
    CHECK(controlEventTypeName(ControlEventType::ProgramChange) == "program_change");
    CHECK(controlEventTypeName(ControlEventType::PitchBend) == "pitch_bend");
    CHECK(controlEventTypeName(ControlEventType::PolyPressure) == "poly_pressure");
    CHECK(controlEventTypeName(ControlEventType::ChannelPressure) == "channel_pressure");
    for (const auto type : types) {
        const auto parsed = parseControlEventType(controlEventTypeName(type));
        CHECK(parsed.has_value());
        CHECK(*parsed == type);
    }
    CHECK(!parseControlEventType("unknown").has_value());
    CHECK(!parseControlEventType("").has_value());
}

TEST_CASE(documentControlEventTypeOrderIsFixed) {
    CHECK(controlEventTypeOrder(ControlEventType::ControlChange) <
          controlEventTypeOrder(ControlEventType::ProgramChange));
    CHECK(controlEventTypeOrder(ControlEventType::ProgramChange) <
          controlEventTypeOrder(ControlEventType::PitchBend));
    CHECK(controlEventTypeOrder(ControlEventType::PitchBend) <
          controlEventTypeOrder(ControlEventType::PolyPressure));
    CHECK(controlEventTypeOrder(ControlEventType::PolyPressure) <
          controlEventTypeOrder(ControlEventType::ChannelPressure));
}

TEST_CASE(documentNoteSortOrder) {
    std::vector<Note> notes = {
        Note{"n7", 64, 80, 0, 960, 480},
        Note{"n6", 60, 90, 1, 0, 960},
        Note{"n5", 60, 100, 0, 0, 960},
        Note{"n4", 60, 50, 0, 0, 480},
        Note{"n3", 60, 100, 0, 0, 960},
        Note{"n2", 62, 70, 0, 0, 960},
    };
    sortNotes(notes);
    CHECK((notes[0] == Note{"n4", 60, 50, 0, 0, 480}));
    CHECK((notes[1] == Note{"n5", 60, 100, 0, 0, 960}));
    CHECK((notes[2] == Note{"n3", 60, 100, 0, 0, 960}));
    CHECK((notes[3] == Note{"n6", 60, 90, 1, 0, 960}));
    CHECK((notes[4] == Note{"n2", 62, 70, 0, 0, 960}));
    CHECK((notes[5] == Note{"n7", 64, 80, 0, 960, 480}));
}

TEST_CASE(documentControlEventSortOrder) {
    std::vector<ControlEvent> events = {
        ControlEvent{"e9", 960, ControlEventType::ControlChange, 0, 64, 127, 0},
        ControlEvent{"e8", 0, ControlEventType::PolyPressure, 0, 60, 40, 0},
        ControlEvent{"e7", 0, ControlEventType::ControlChange, 1, 7, 100, 0},
        ControlEvent{"e6", 0, ControlEventType::ControlChange, 0, 64, 127, 0},
        ControlEvent{"e5", 0, ControlEventType::ControlChange, 0, 7, 127, 0},
        ControlEvent{"e4", 0, ControlEventType::ProgramChange, 0, 0, 0, 5},
        ControlEvent{"e3", 0, ControlEventType::ControlChange, 0, 64, 0, 0},
        ControlEvent{"e2", 0, ControlEventType::ChannelPressure, 0, 0, 50, 0},
        ControlEvent{"e1", 0, ControlEventType::PitchBend, 0, 0, 8192, 0},
    };
    sortControlEvents(events);
    CHECK((events[0] == ControlEvent{"e5", 0, ControlEventType::ControlChange, 0, 7, 127, 0}));
    CHECK((events[1] == ControlEvent{"e3", 0, ControlEventType::ControlChange, 0, 64, 0, 0}));
    CHECK((events[2] == ControlEvent{"e6", 0, ControlEventType::ControlChange, 0, 64, 127, 0}));
    CHECK((events[3] == ControlEvent{"e7", 0, ControlEventType::ControlChange, 1, 7, 100, 0}));
    CHECK((events[4] == ControlEvent{"e4", 0, ControlEventType::ProgramChange, 0, 0, 0, 5}));
    CHECK((events[5] == ControlEvent{"e1", 0, ControlEventType::PitchBend, 0, 0, 8192, 0}));
    CHECK((events[6] == ControlEvent{"e8", 0, ControlEventType::PolyPressure, 0, 60, 40, 0}));
    CHECK((events[7] == ControlEvent{"e2", 0, ControlEventType::ChannelPressure, 0, 0, 50, 0}));
    CHECK((events[8] == ControlEvent{"e9", 960, ControlEventType::ControlChange, 0, 64, 127, 0}));
}

TEST_CASE(documentDefaultsMatchSpec) {
    const Project project;
    CHECK(project.ppq == 960);
    CHECK(project.nextId == 1U);
    CHECK(project.tempoMap.empty());
    CHECK(project.timeSignatures.empty());
    CHECK(project.keySignatures.empty());
    CHECK(project.tracks.empty());
    CHECK(kMaxTick == 0x0FFFFFFF);

    const Track track;
    CHECK(track.channel == 0);
    CHECK(track.gain == 1.0);
    CHECK(track.pan == 0.0);
    CHECK(!track.mute);
    CHECK(!track.solo);
    CHECK(track.route == "master");
    CHECK(track.instrument == (Instrument{"builtin.synth", "default"}));
    CHECK(track.clips.empty());
    CHECK(track.automation.empty());
}

TEST_CASE(documentClipAndAutomationOrdering) {
    std::vector<Clip> clips = {
        Clip{"c10", 960, 0, {}, {}},
        Clip{"c9", 960, 0, {}, {}},
        Clip{"c2", 480, 0, {}, {}},
    };
    sortClips(clips);
    CHECK(clips[0].id == "c2");
    CHECK(clips[1].id == "c10");
    CHECK(clips[2].id == "c9");

    std::vector<AutomationLane> lanes = {
        AutomationLane{"a2", "pan", {{960, 1.0}, {0, 0.0}}},
        AutomationLane{"a1", "gain", {}},
    };
    sortAutomation(lanes);
    for (auto& lane : lanes) sortAutomationPoints(lane.points);
    CHECK(lanes[0].parameter == "gain");
    CHECK(lanes[1].parameter == "pan");
    CHECK(lanes[1].points[0].tick == 0);
    CHECK(lanes[1].points[1].tick == 960);
    CHECK(isAutomationParameter("gain"));
    CHECK(isAutomationParameter("pan"));
    CHECK(!isAutomationParameter("volume"));
    CHECK(isValidRoute("master"));
    CHECK(!isValidRoute("bus"));
}

namespace {

// Minimal valid project: one track with no clips; callers swap in the automation lanes under test.
Project documentProjectWithAutomation(std::vector<AutomationLane> automation) {
    Project project;
    project.nextId = 20;
    project.tempoMap = {TempoEvent{0, 500000}};
    project.timeSignatures = {TimeSignatureEvent{0, 4, 4}};
    Track track;
    track.id = "t1";
    track.name = "T";
    track.automation = std::move(automation);
    project.tracks = {track};
    return project;
}

bool documentHasIssue(const Project& project, const std::string& needle) {
    for (const auto& issue : validateProject(project)) {
        if (issue.find(needle) != std::string::npos) return true;
    }
    return false;
}

}  // namespace

TEST_CASE(documentRejectsDuplicateAutomationParameter) {
    // Two gain lanes: the second occurrence is flagged at its own index and nothing else.
    {
        const Project project = documentProjectWithAutomation({
            AutomationLane{"a2", "gain", {}},
            AutomationLane{"a3", "gain", {}},
        });
        const std::vector<std::string> issues = validateProject(project);
        CHECK(issues.size() == 1);
        CHECK(issues[0] == "automation parameter 'gain' is duplicated at /tracks/0/automation/1");
    }
    {
        const Project project = documentProjectWithAutomation({
            AutomationLane{"a2", "pan", {}},
            AutomationLane{"a3", "pan", {}},
        });
        const std::vector<std::string> issues = validateProject(project);
        CHECK(issues.size() == 1);
        CHECK(issues[0] == "automation parameter 'pan' is duplicated at /tracks/0/automation/1");
    }
    // Strictly ascending parameters stay valid.
    CHECK(validateProject(documentProjectWithAutomation({
              AutomationLane{"a2", "gain", {}},
              AutomationLane{"a3", "pan", {}},
          })).empty());
    // Reverse order is still a sort error, not a duplicate.
    {
        const Project project = documentProjectWithAutomation({
            AutomationLane{"a2", "pan", {}},
            AutomationLane{"a3", "gain", {}},
        });
        const std::vector<std::string> issues = validateProject(project);
        CHECK(issues.size() == 1);
        CHECK(issues[0] == "automation must be sorted by parameter at /tracks/0/automation/1");
        CHECK(!documentHasIssue(project, "duplicated"));
    }
    // Three gain lanes: both later lanes are duplicates (index 2 repeats index 1).
    {
        const Project project = documentProjectWithAutomation({
            AutomationLane{"a2", "gain", {}},
            AutomationLane{"a3", "gain", {}},
            AutomationLane{"a4", "gain", {}},
        });
        const std::vector<std::string> issues = validateProject(project);
        CHECK(issues.size() == 2);
        CHECK(issues[0] == "automation parameter 'gain' is duplicated at /tracks/0/automation/1");
        CHECK(issues[1] == "automation parameter 'gain' is duplicated at /tracks/0/automation/2");
    }
    // Per-lane checks still run for duplicate lanes: an invalid ID and unsorted points are reported.
    {
        const Project project = documentProjectWithAutomation({
            AutomationLane{"a2", "gain", {}},
            AutomationLane{"t3", "gain", {{10, 0.5}, {5, 1.0}}},
        });
        CHECK(documentHasIssue(project, "automation parameter 'gain' is duplicated at /tracks/0/automation/1"));
        CHECK(documentHasIssue(project, "invalid ID 't3' at /tracks/0/automation/1/id"));
        CHECK(documentHasIssue(project,
                               "automation points must be strictly sorted by tick at /tracks/0/automation/1/points/1/tick"));
    }
}

namespace {

Project idLimitEmptyProject() {
    Project project;
    project.tempoMap = {TempoEvent{0, 500000}};
    project.timeSignatures = {TimeSignatureEvent{0, 4, 4}};
    return project;
}

template <typename Fn>
bool throwsOutOfRange(Fn&& fn) {
    try {
        fn();
    } catch (const std::out_of_range&) {
        return true;
    }
    return false;
}

}  // namespace

TEST_CASE(documentAllocateIdRejectsAtMaxIdSequence) {
    // The largest allocatable sequence is kMaxIdSequence - 1; afterwards nextId equals
    // kMaxIdSequence, which is a legal and saveable project state (docs/data-models.md 17.5).
    {
        Project project = idLimitEmptyProject();
        project.nextId = kMaxIdSequence - 1;
        CHECK(validateProject(project).empty());
        CHECK(allocateId(project, IdKind::Track) == "t4294967294");
        CHECK(project.nextId == kMaxIdSequence);
        CHECK(validateProject(project).empty());

        Project withTrack = project;
        Track track;
        track.id = "t4294967294";
        track.name = "T";
        withTrack.tracks.push_back(track);
        CHECK(validateProject(withTrack).empty());
        const std::string json = daw::io::ProjectJson::serialize(withTrack);
        CHECK(daw::io::ProjectJson::deserialize(json) == withTrack);
    }
    {
        Project project = idLimitEmptyProject();
        project.nextId = kMaxIdSequence;
        CHECK(validateProject(project).empty());
        CHECK(throwsOutOfRange([&] { (void)allocateId(project, IdKind::Track); }));
        CHECK(project.nextId == kMaxIdSequence);
        CHECK(validateProject(project).empty());
    }
    {
        Project project = idLimitEmptyProject();
        project.nextId = kMaxIdSequence + 1;
        CHECK(throwsOutOfRange([&] { (void)allocateId(project, IdKind::Track); }));
        CHECK(project.nextId == kMaxIdSequence + 1);
    }
}

TEST_CASE(documentExhaustedIdSequenceRollsBackEditorBatch) {
    {
        // nextId already at kMaxIdSequence: AddTrackCommand throws std::out_of_range, the
        // batch rolls back completely and the still-valid project can be serialized.
        Project project = idLimitEmptyProject();
        project.nextId = kMaxIdSequence;
        Editor limited(project);
        const std::vector<EditCommand> commands{AddTrackCommand{"T"}};
        const bool caught = throwsOutOfRange([&] { limited.executeBatch(commands, 0); });
        CHECK(caught);
        CHECK(limited.version() == 0U);
        CHECK(limited.project() == project);
        CHECK(limited.undoDepth() == 0U);
        CHECK(limited.redoDepth() == 0U);
        const std::string json = daw::io::ProjectJson::serialize(limited.project());
        CHECK(daw::io::ProjectJson::deserialize(json) == project);
    }
    // Batch with several ID-allocating commands crossing the limit: the first allocation
    // succeeds (t4294967294), the second throws, and the whole batch rolls back.
    {
        Project project = idLimitEmptyProject();
        project.nextId = kMaxIdSequence - 1;
        Editor editor(project);
        const std::vector<EditCommand> commands{AddTrackCommand{"Track"}, AddMarkerCommand{0, "Marker"}};
        const bool caught = throwsOutOfRange([&] { editor.executeBatch(commands, 0); });
        CHECK(caught);
        CHECK(editor.version() == 0U);
        CHECK(editor.project() == project);
        CHECK(editor.project().nextId == kMaxIdSequence - 1);
        CHECK(editor.undoDepth() == 0U);
        CHECK(editor.redoDepth() == 0U);
        const std::string json = daw::io::ProjectJson::serialize(editor.project());
        CHECK(daw::io::ProjectJson::deserialize(json) == project);

        // The same two allocations one sequence below the crossing point commit both
        // objects and leave nextId at the cap.
        Project lower = project;
        lower.nextId = kMaxIdSequence - 2;
        Editor ok(lower);
        ok.executeBatch(commands, 0);
        CHECK(ok.version() == 1U);
        CHECK(ok.project().tracks.size() == 1U);
        CHECK(ok.project().tracks[0].id == "t4294967293");
        CHECK(ok.project().markers.size() == 1U);
        CHECK(ok.project().markers[0].id == "m4294967294");
        CHECK(ok.project().nextId == kMaxIdSequence);
        CHECK(validateProject(ok.project()).empty());
        const std::string okJson = daw::io::ProjectJson::serialize(ok.project());
        CHECK(daw::io::ProjectJson::deserialize(okJson) == ok.project());
    }
}
