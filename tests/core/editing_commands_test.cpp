#include "test_framework.hpp"

#include "daw/core/commands.hpp"
#include "daw/core/document.hpp"
#include "daw/core/editor.hpp"
#include "daw/io/project_json.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

using namespace daw::core;
using namespace daw::test;

namespace {

// Valid base project for editing-command tests: tempo/4-4 at tick 0, key 0/0; track t1
// "Piano" (channel 0) with clip c2 (start 0, length 480) holding note n3 (60, velocity
// 100, tick 0, duration 240) and CC e4 (tick 0, number 7, value 100); markers m5@0
// "Intro" and m6@960 "Verse"; nextId is 7.
Project makeMarkerProject() {
    Project project;
    project.tempoMap = {TempoEvent{0, 500000}};
    project.timeSignatures = {TimeSignatureEvent{0, 4, 4}};
    project.keySignatures = {KeySignatureEvent{0, 0, false}};
    Track track;
    track.id = "t1";
    track.name = "Piano";
    Clip clip;
    clip.id = "c2";
    clip.startTick = 0;
    clip.lengthTicks = 480;
    clip.notes = {Note{"n3", 60, 100, 0, 0, 240}};
    clip.controlEvents = {ControlEvent{"e4", 0, ControlEventType::ControlChange, 0, 7, 100, 0}};
    track.clips = {clip};
    project.tracks = {track};
    project.markers = {Marker{"m5", 0, "Intro"}, Marker{"m6", 960, "Verse"}};
    project.nextId = 7;
    return project;
}

CommandResult execEditorCommand(Editor& editor, EditCommand command) {
    const std::vector<EditCommand> commands{std::move(command)};
    return editor.executeBatch(commands, editor.version());
}

template <typename Fn>
bool throwsCommandError(Fn&& fn) {
    try {
        fn();
    } catch (const CommandError&) {
        return true;
    }
    return false;
}

std::string markerErrorMessage(Editor& editor, EditCommand command) {
    try {
        (void)execEditorCommand(editor, std::move(command));
    } catch (const CommandError& error) {
        return error.what();
    }
    return {};
}

}  // namespace

TEST_CASE(editingCommandsAddMarkerAllocatesIdAndSorts) {
    Editor editor(makeMarkerProject());
    const CommandResult result = execEditorCommand(editor, AddMarkerCommand{240, "A"});
    CHECK(result.createdIds == std::vector<std::string>{"m7"});
    CHECK(result.affectedMarkers == 1U);
    CHECK(result.affectedTracks == 0U);
    CHECK(result.affectedClips == 0U);
    CHECK(result.affectedNotes == 0U);
    CHECK(result.affectedControlEvents == 0U);
    CHECK(result.affectedAutomationLanes == 0U);
    CHECK(result.affectedAutomationPoints == 0U);
    CHECK(editor.project().markers ==
          (std::vector<Marker>{Marker{"m5", 0, "Intro"}, Marker{"m7", 240, "A"},
                               Marker{"m6", 960, "Verse"}}));
    CHECK(editor.project().nextId == 8U);
    CHECK(editor.version() == 1U);
}

TEST_CASE(editingCommandsAddMarkerSortsSameTickByIdString) {
    Editor editor(makeMarkerProject());
    const CommandResult first = execEditorCommand(editor, AddMarkerCommand{960, "Chorus"});
    const CommandResult second = execEditorCommand(editor, AddMarkerCommand{960, "Bridge"});
    CHECK(first.createdIds == std::vector<std::string>{"m7"});
    CHECK(second.createdIds == std::vector<std::string>{"m8"});
    CHECK(editor.project().markers ==
          (std::vector<Marker>{Marker{"m5", 0, "Intro"}, Marker{"m6", 960, "Verse"},
                               Marker{"m7", 960, "Chorus"}, Marker{"m8", 960, "Bridge"}}));

    // At the same tick IDs compare lexicographically as strings: "m10" sorts before "m5".
    Editor lexEditor(makeMarkerProject());
    for (const char* name : {"A", "B", "C", "D"}) {
        const CommandResult added = execEditorCommand(lexEditor, AddMarkerCommand{0, name});
        CHECK(added.affectedMarkers == 1U);
    }
    CHECK(lexEditor.project().markers ==
          (std::vector<Marker>{Marker{"m10", 0, "D"}, Marker{"m5", 0, "Intro"},
                               Marker{"m7", 0, "A"}, Marker{"m8", 0, "B"},
                               Marker{"m9", 0, "C"}, Marker{"m6", 960, "Verse"}}));
}

TEST_CASE(editingCommandsSetMarkerUpdatesOnlyGivenFields) {
    Editor editor(makeMarkerProject());

    CommandResult result = execEditorCommand(editor, SetMarkerCommand{"m5", 100, std::nullopt});
    CHECK(result.affectedMarkers == 1U);
    CHECK(result.createdIds.empty());
    CHECK(editor.project().markers ==
          (std::vector<Marker>{Marker{"m5", 100, "Intro"}, Marker{"m6", 960, "Verse"}}));

    result = execEditorCommand(editor, SetMarkerCommand{"m5", std::nullopt, std::string("Start")});
    CHECK(result.affectedMarkers == 1U);
    CHECK(result.createdIds.empty());
    CHECK(editor.project().markers ==
          (std::vector<Marker>{Marker{"m5", 100, "Start"}, Marker{"m6", 960, "Verse"}}));

    result = execEditorCommand(editor, SetMarkerCommand{"m5", 1920, std::string("End")});
    CHECK(result.affectedMarkers == 1U);
    CHECK(editor.project().markers ==
          (std::vector<Marker>{Marker{"m6", 960, "Verse"}, Marker{"m5", 1920, "End"}}));

    // Moving a marker onto a shared tick re-sorts by ID string.
    result = execEditorCommand(editor, SetMarkerCommand{"m5", 960, std::nullopt});
    CHECK(result.affectedMarkers == 1U);
    CHECK(editor.project().markers ==
          (std::vector<Marker>{Marker{"m5", 960, "End"}, Marker{"m6", 960, "Verse"}}));

    // Both fields omitted succeeds, counts once and leaves content unchanged.
    const Project before = editor.project();
    const std::uint64_t version = editor.version();
    result = execEditorCommand(editor, SetMarkerCommand{"m5"});
    CHECK(result.affectedMarkers == 1U);
    CHECK(result.createdIds.empty());
    CHECK(editor.project() == before);
    CHECK(editor.version() == version + 1U);
}

TEST_CASE(editingCommandsRemoveMarkerDeletesAndCounts) {
    Editor editor(makeMarkerProject());
    const CommandResult result = execEditorCommand(editor, RemoveMarkerCommand{"m5"});
    CHECK(result.affectedMarkers == 1U);
    CHECK(result.createdIds.empty());
    CHECK(editor.project().markers == (std::vector<Marker>{Marker{"m6", 960, "Verse"}}));

    const CommandResult last = execEditorCommand(editor, RemoveMarkerCommand{"m6"});
    CHECK(last.affectedMarkers == 1U);
    CHECK(editor.project().markers.empty());
}

TEST_CASE(editingCommandsMarkerErrorsLeaveStateUntouched) {
    Editor editor(makeMarkerProject());
    const auto expectError = [&editor](EditCommand command, const std::string& expected) {
        const Project before = editor.project();
        const std::uint64_t version = editor.version();
        const bool canUndo = editor.canUndo();
        const bool canRedo = editor.canRedo();
        const std::string message = markerErrorMessage(editor, std::move(command));
        CHECK(message == expected);
        CHECK(editor.project() == before);
        CHECK(editor.version() == version);
        CHECK(editor.canUndo() == canUndo);
        CHECK(editor.canRedo() == canRedo);
    };

    expectError(AddMarkerCommand{-1, "A"}, "tick out of range 0..0x0FFFFFFF");
    expectError(AddMarkerCommand{kMaxTick + 1, "A"}, "tick out of range 0..0x0FFFFFFF");
    expectError(AddMarkerCommand{0, ""}, "name must not be empty");
    expectError(RemoveMarkerCommand{"m999"}, "marker 'm999' does not exist");
    expectError(RemoveMarkerCommand{""}, "marker '' does not exist");
    expectError(SetMarkerCommand{"m999", 0, std::nullopt}, "marker 'm999' does not exist");
    expectError(SetMarkerCommand{"m999", std::nullopt, std::string("A")},
                "marker 'm999' does not exist");
    expectError(SetMarkerCommand{"m5", -1, std::nullopt}, "tick out of range 0..0x0FFFFFFF");
    expectError(SetMarkerCommand{"m5", kMaxTick + 1, std::nullopt},
                "tick out of range 0..0x0FFFFFFF");
    expectError(SetMarkerCommand{"m5", std::nullopt, std::string()}, "name must not be empty");
    // A missing marker is reported before its field values are validated.
    expectError(SetMarkerCommand{"m999", -1, std::string()}, "marker 'm999' does not exist");

    CHECK(editor.version() == 0U);
    CHECK(!editor.canUndo());
    CHECK(!editor.canRedo());
    CHECK(editor.project() == makeMarkerProject());
}

TEST_CASE(editingCommandsMarkerTickBoundariesAreAccepted) {
    Editor editor(makeMarkerProject());
    const CommandResult low = execEditorCommand(editor, AddMarkerCommand{0, "Zero"});
    const CommandResult high = execEditorCommand(editor, AddMarkerCommand{kMaxTick, "Last"});
    CHECK(low.createdIds == std::vector<std::string>{"m7"});
    CHECK(high.createdIds == std::vector<std::string>{"m8"});
    CHECK(editor.project().markers.back() == (Marker{"m8", kMaxTick, "Last"}));

    const CommandResult moved =
        execEditorCommand(editor, SetMarkerCommand{"m5", kMaxTick, std::nullopt});
    CHECK(moved.affectedMarkers == 1U);
    // Same tick as m8: "m5" sorts before "m8".
    CHECK(editor.project().markers ==
          (std::vector<Marker>{Marker{"m7", 0, "Zero"}, Marker{"m6", 960, "Verse"},
                               Marker{"m5", kMaxTick, "Intro"},
                               Marker{"m8", kMaxTick, "Last"}}));
}

TEST_CASE(editingCommandsMarkerUndoRedoRoundTrips) {
    // add_marker
    {
        Editor editor(makeMarkerProject());
        const Project before = editor.project();
        execEditorCommand(editor, AddMarkerCommand{240, "A"});
        const Project after = editor.project();
        CHECK(after.markers.size() == 3U);
        CHECK(editor.undo());
        Project restored = editor.project();
        CHECK(restored.nextId == 8U);  // nextId stays monotonic across undo
        restored.nextId = before.nextId;
        CHECK(restored == before);
        CHECK(editor.redo());
        CHECK(editor.project() == after);
    }
    // set_marker
    {
        Editor editor(makeMarkerProject());
        const Project before = editor.project();
        execEditorCommand(editor, SetMarkerCommand{"m6", 120, std::string("Hook")});
        const Project after = editor.project();
        CHECK(after != before);
        CHECK(editor.undo());
        CHECK(editor.project() == before);
        CHECK(editor.redo());
        CHECK(editor.project() == after);
    }
    // remove_marker
    {
        Editor editor(makeMarkerProject());
        const Project before = editor.project();
        execEditorCommand(editor, RemoveMarkerCommand{"m6"});
        const Project after = editor.project();
        CHECK(after != before);
        CHECK(editor.undo());
        CHECK(editor.project() == before);
        CHECK(editor.redo());
        CHECK(editor.project() == after);
    }
}

TEST_CASE(editingCommandsMarkerBatchAccumulatesCountsAndCreatedIds) {
    Editor editor(makeMarkerProject());
    const std::vector<EditCommand> commands{
        AddMarkerCommand{240, "A"},
        AddMarkerCommand{480, "B"},
        RemoveMarkerCommand{"m5"},
    };
    const CommandResult result = editor.executeBatch(commands, editor.version());
    CHECK(result.affectedMarkers == 3U);
    CHECK(result.createdIds == (std::vector<std::string>{"m7", "m8"}));
    CHECK(result.affectedTracks == 0U);
    CHECK(result.affectedClips == 0U);
    CHECK(result.affectedNotes == 0U);
    CHECK(result.affectedControlEvents == 0U);
    CHECK(result.affectedAutomationLanes == 0U);
    CHECK(result.affectedAutomationPoints == 0U);
    CHECK(editor.project().markers ==
          (std::vector<Marker>{Marker{"m7", 240, "A"}, Marker{"m8", 480, "B"},
                               Marker{"m6", 960, "Verse"}}));
    CHECK(editor.project().nextId == 9U);
    CHECK(editor.version() == 1U);
}

TEST_CASE(editingCommandsFailedMarkerBatchRollsBack) {
    Editor editor(makeMarkerProject());
    execEditorCommand(editor, SetMarkerCommand{"m5", 100, std::nullopt});
    execEditorCommand(editor, SetMarkerCommand{"m6", 200, std::nullopt});
    CHECK(editor.undo());
    const Project before = editor.project();
    const std::uint64_t version = editor.version();
    const std::size_t undoDepth = editor.undoDepth();
    const std::size_t redoDepth = editor.redoDepth();
    CHECK(editor.canUndo());
    CHECK(editor.canRedo());

    const std::vector<EditCommand> failing{
        AddMarkerCommand{480, "B"},
        RemoveMarkerCommand{"m5"},
        SetMarkerCommand{"m999", 0, std::nullopt},
    };
    std::string message;
    try {
        editor.executeBatch(failing, version);
    } catch (const CommandError& error) {
        message = error.what();
    }
    CHECK(message == "marker 'm999' does not exist");
    CHECK(editor.project() == before);
    CHECK(editor.version() == version);
    CHECK(editor.undoDepth() == undoDepth);
    CHECK(editor.redoDepth() == redoDepth);
    CHECK(editor.canUndo());
    CHECK(editor.canRedo());

    // The rolled-back batch consumed no marker ID.
    const CommandResult next = execEditorCommand(editor, AddMarkerCommand{480, "B"});
    CHECK(next.createdIds == std::vector<std::string>{"m7"});
    CHECK(editor.project().nextId == 8U);
    CHECK(!editor.canRedo());
}

TEST_CASE(editingCommandsMarkerIdsAreNotReused) {
    Editor editor(makeMarkerProject());
    const CommandResult added = execEditorCommand(editor, AddMarkerCommand{240, "A"});
    CHECK(added.createdIds == std::vector<std::string>{"m7"});
    execEditorCommand(editor, RemoveMarkerCommand{"m7"});
    const CommandResult again = execEditorCommand(editor, AddMarkerCommand{240, "B"});
    CHECK(again.createdIds == std::vector<std::string>{"m8"});
    CHECK(editor.project().nextId == 9U);

    // Undo does not rewind nextId either.
    CHECK(editor.undo());
    CHECK(editor.project().nextId == 9U);
    CHECK(editor.undo());
    CHECK(editor.project().nextId == 9U);
    CHECK(editor.undo());
    CHECK(editor.project().nextId == 9U);
    CHECK(editor.project().markers == makeMarkerProject().markers);
}

TEST_CASE(editingCommandsMarkerThrowHelperDetectsCommandError) {
    Editor editor(makeMarkerProject());
    CHECK(throwsCommandError([&] {
        execEditorCommand(editor, AddMarkerCommand{0, ""});
    }));
    CHECK(!throwsCommandError([&] {
        execEditorCommand(editor, AddMarkerCommand{0, "Ok"});
    }));
}

namespace {

// Clip c2 on t1 with the given start/length and notes; markers stay from
// makeMarkerProject() and nextId is raised so the note IDs used here stay valid.
Project makeQuantizeProject(Tick clipStart, Tick lengthTicks, std::vector<Note> notes) {
    Project project = makeMarkerProject();
    Clip& clip = project.tracks[0].clips[0];
    clip.startTick = clipStart;
    clip.lengthTicks = lengthTicks;
    clip.notes = std::move(notes);
    clip.controlEvents.clear();
    project.nextId = 100;
    return project;
}

}  // namespace

TEST_CASE(editingCommandsQuantizeGrid240RoundsHalfUp) {
    Editor editor(makeQuantizeProject(0, 480, {
        Note{"n3", 60, 100, 0, 0, 10},
        Note{"n4", 61, 100, 0, 119, 20},
        Note{"n5", 62, 100, 0, 120, 30},
        Note{"n6", 63, 100, 0, 240, 40},
        Note{"n7", 64, 100, 0, 360, 50},
        Note{"n8", 65, 100, 0, 480, 60},
    }));
    const CommandResult result =
        execEditorCommand(editor, QuantizeNotesCommand{"c2", 240, std::nullopt});
    CHECK(result.affectedNotes == 6U);
    CHECK(result.affectedTracks == 0U);
    CHECK(result.affectedClips == 0U);
    CHECK(result.affectedControlEvents == 0U);
    CHECK(result.affectedAutomationLanes == 0U);
    CHECK(result.affectedAutomationPoints == 0U);
    CHECK(result.affectedMarkers == 0U);
    CHECK(result.createdIds.empty());
    // 120 (absolute 120) and 360 round half up to the larger multiple; every other note
    // keeps its duration and other fields.
    CHECK(editor.project().tracks[0].clips[0].notes ==
          (std::vector<Note>{
              Note{"n3", 60, 100, 0, 0, 10},
              Note{"n4", 61, 100, 0, 0, 20},
              Note{"n5", 62, 100, 0, 240, 30},
              Note{"n6", 63, 100, 0, 240, 40},
              Note{"n7", 64, 100, 0, 480, 50},
              Note{"n8", 65, 100, 0, 480, 60},
          }));
    CHECK(editor.project().nextId == 100U);
    CHECK(editor.version() == 1U);
}

TEST_CASE(editingCommandsQuantizeAlignsToAbsoluteTickZero) {
    Editor editor(makeQuantizeProject(100, 480, {
        Note{"n3", 60, 100, 0, 20, 100},
    }));
    const CommandResult result =
        execEditorCommand(editor, QuantizeNotesCommand{"c2", 240, std::nullopt});
    CHECK(result.affectedNotes == 1U);
    CHECK(result.createdIds.empty());
    // Relative 20 -> absolute 120 -> snapped absolute 240 -> relative 140.
    CHECK(editor.project().tracks[0].clips[0].notes ==
          (std::vector<Note>{Note{"n3", 60, 100, 0, 140, 100}}));
    CHECK(editor.project().nextId == 100U);
    CHECK(editor.version() == 1U);
}

TEST_CASE(editingCommandsQuantizeRejectsRoundingBelowClipStart) {
    const Project base = makeQuantizeProject(100, 480, {
        Note{"n3", 60, 100, 0, 0, 0},
    });
    Editor editor(base);
    const Project before = editor.project();
    const std::uint64_t version = editor.version();
    // Absolute 100 rounds down to 0, which would be relative -100.
    const std::string message =
        markerErrorMessage(editor, QuantizeNotesCommand{"c2", 240, std::nullopt});
    CHECK(message == "note 'n3' would fall outside clip tick range after quantize");
    CHECK(editor.project() == before);
    CHECK(editor.version() == version);
    CHECK(!editor.canUndo());
    CHECK(!editor.canRedo());
}

TEST_CASE(editingCommandsQuantizeFailedBatchRollsBack) {
    // n3 (absolute 120 -> 240) validates, n4 (absolute 100 -> 0 -> relative -100) fails;
    // the failing note is reported in clip.notes order and nothing is written.
    const Project base = makeQuantizeProject(100, 480, {
        Note{"n3", 60, 100, 0, 20, 10},
        Note{"n4", 61, 100, 0, 0, 0},
    });
    Editor editor(base);
    const std::vector<EditCommand> commands{
        SetMarkerCommand{"m5", 50, std::nullopt},
        QuantizeNotesCommand{"c2", 240, std::nullopt},
    };
    std::string message;
    try {
        editor.executeBatch(commands, 0);
    } catch (const CommandError& error) {
        message = error.what();
    }
    CHECK(message == "note 'n4' would fall outside clip tick range after quantize");
    CHECK(editor.project() == base);
    CHECK(editor.version() == 0U);
    CHECK(!editor.canUndo());
    CHECK(!editor.canRedo());
}

TEST_CASE(editingCommandsQuantizeOddGridAndGridOne) {
    Editor oddEditor(makeQuantizeProject(0, 480, {
        Note{"n3", 60, 100, 0, 1, 10},
        Note{"n4", 61, 100, 0, 2, 10},
    }));
    const CommandResult odd =
        execEditorCommand(oddEditor, QuantizeNotesCommand{"c2", 3, std::nullopt});
    CHECK(odd.affectedNotes == 2U);
    // Absolute 1: 2*1 < 3 -> 0; absolute 2: 2*2 >= 3 -> 3.
    CHECK(oddEditor.project().tracks[0].clips[0].notes ==
          (std::vector<Note>{Note{"n3", 60, 100, 0, 0, 10}, Note{"n4", 61, 100, 0, 3, 10}}));

    Editor unitEditor(makeQuantizeProject(0, 480, {
        Note{"n3", 60, 100, 0, 0, 10},
        Note{"n4", 61, 100, 0, 119, 10},
        Note{"n5", 62, 100, 0, 360, 10},
    }));
    const Project before = unitEditor.project();
    const CommandResult unit =
        execEditorCommand(unitEditor, QuantizeNotesCommand{"c2", 1, std::nullopt});
    CHECK(unit.affectedNotes == 3U);
    CHECK(unitEditor.project() == before);
    CHECK(unitEditor.version() == 1U);
}

TEST_CASE(editingCommandsQuantizeGridAtMaxTickBoundary) {
    Editor editor(makeQuantizeProject(0, 0, {
        Note{"n3", 60, 100, 0, 0, 0},
        Note{"n4", 61, 100, 0, 0x07FFFFFF, 0},
        Note{"n5", 62, 100, 0, 0x08000000, 0},
    }));
    const CommandResult result =
        execEditorCommand(editor, QuantizeNotesCommand{"c2", kMaxTick, std::nullopt});
    CHECK(result.affectedNotes == 3U);
    // kMaxTick is odd, so there is no exact half: 0x07FFFFFF stays below the half and
    // rounds down, 0x08000000 is past the half and rounds up to kMaxTick.
    CHECK(editor.project().tracks[0].clips[0].notes ==
          (std::vector<Note>{
              Note{"n3", 60, 100, 0, 0, 0},
              Note{"n4", 61, 100, 0, 0, 0},
              Note{"n5", 62, 100, 0, kMaxTick, 0},
          }));

    // A positive duration on the note that rounds up to kMaxTick no longer fits.
    const Project base = makeQuantizeProject(0, 0, {
        Note{"n5", 62, 100, 0, 0x08000000, 1},
    });
    Editor failingEditor(base);
    const std::string message = markerErrorMessage(
        failingEditor, QuantizeNotesCommand{"c2", kMaxTick, std::nullopt});
    CHECK(message == "note 'n5' would fall outside clip tick range after quantize");
    CHECK(failingEditor.project() == base);
    CHECK(failingEditor.version() == 0U);
}

TEST_CASE(editingCommandsQuantizeNoteIdsSelectsSubsets) {
    const auto makeProject = [] {
        return makeQuantizeProject(0, 480, {
            Note{"n3", 60, 100, 0, 119, 10},
            Note{"n5", 62, 100, 0, 120, 10},
            Note{"n4", 61, 100, 0, 360, 10},
        });
    };

    // A subset only moves the selected note.
    Editor subsetEditor(makeProject());
    const CommandResult subset = execEditorCommand(
        subsetEditor, QuantizeNotesCommand{"c2", 240, std::vector<std::string>{"n4"}});
    CHECK(subset.affectedNotes == 1U);
    CHECK(subsetEditor.project().tracks[0].clips[0].notes ==
          (std::vector<Note>{
              Note{"n3", 60, 100, 0, 119, 10},
              Note{"n5", 62, 100, 0, 120, 10},
              Note{"n4", 61, 100, 0, 480, 10},
          }));

    // An empty list succeeds without touching anything but still commits a version.
    Editor emptyEditor(makeProject());
    const Project before = emptyEditor.project();
    const CommandResult empty = execEditorCommand(
        emptyEditor, QuantizeNotesCommand{"c2", 240, std::vector<std::string>()});
    CHECK(empty.affectedNotes == 0U);
    CHECK(empty.createdIds.empty());
    CHECK(emptyEditor.project() == before);
    CHECK(emptyEditor.version() == 1U);

    // Duplicate IDs count once.
    Editor duplicateEditor(makeProject());
    const CommandResult duplicate = execEditorCommand(
        duplicateEditor, QuantizeNotesCommand{"c2", 240, std::vector<std::string>{"n4", "n4"}});
    CHECK(duplicate.affectedNotes == 1U);
    CHECK(duplicateEditor.project().tracks[0].clips[0].notes ==
          (std::vector<Note>{
              Note{"n3", 60, 100, 0, 119, 10},
              Note{"n5", 62, 100, 0, 120, 10},
              Note{"n4", 61, 100, 0, 480, 10},
          }));
}

TEST_CASE(editingCommandsQuantizeOmittedNoteIdsOnEmptyClip) {
    Editor editor(makeQuantizeProject(0, 480, {}));
    const Project before = editor.project();
    const CommandResult result =
        execEditorCommand(editor, QuantizeNotesCommand{"c2", 240, std::nullopt});
    CHECK(result.affectedNotes == 0U);
    CHECK(result.createdIds.empty());
    CHECK(editor.project() == before);
    CHECK(editor.version() == 1U);
}

TEST_CASE(editingCommandsQuantizeRejectsSnappedDurationOverflow) {
    // n3 (duration 10) is fine; n4 snaps to absolute 240 and its duration would end at
    // kMaxTick + 1. The whole command fails and n3 is not written either.
    const Project base = makeQuantizeProject(100, 0, {
        Note{"n3", 60, 100, 0, 20, 10},
        Note{"n4", 61, 100, 0, 20, kMaxTick - 240 + 1},
    });
    Editor editor(base);
    const std::string message =
        markerErrorMessage(editor, QuantizeNotesCommand{"c2", 240, std::nullopt});
    CHECK(message == "note 'n4' would fall outside clip tick range after quantize");
    CHECK(editor.project() == base);
    CHECK(editor.version() == 0U);
    CHECK(!editor.canUndo());

    // Exactly ending at kMaxTick is still accepted.
    Editor boundaryEditor(makeQuantizeProject(100, 0, {
        Note{"n3", 60, 100, 0, 20, kMaxTick - 240},
    }));
    const CommandResult boundary = execEditorCommand(
        boundaryEditor, QuantizeNotesCommand{"c2", 240, std::nullopt});
    CHECK(boundary.affectedNotes == 1U);
    CHECK(boundaryEditor.project().tracks[0].clips[0].notes ==
          (std::vector<Note>{Note{"n3", 60, 100, 0, 140, kMaxTick - 240}}));
}

TEST_CASE(editingCommandsQuantizePreservesFieldsAndSorts) {
    Project project = makeQuantizeProject(0, 480, {
        Note{"n3", 60, 100, 0, 239, 50},
        Note{"n4", 62, 80, 2, 360, 70},
        Note{"n5", 61, 90, 1, 121, 30},
    });
    project.tracks[0].clips[0].controlEvents = {
        ControlEvent{"e4", 0, ControlEventType::ControlChange, 0, 7, 100, 0}};
    Editor editor(project);
    const CommandResult result =
        execEditorCommand(editor, QuantizeNotesCommand{"c2", 240, std::nullopt});
    CHECK(result.affectedNotes == 3U);
    // n3 and n5 both land on 240 and are re-sorted by pitch; duration, velocity, pitch
    // and channel are preserved; control events are untouched.
    CHECK(editor.project().tracks[0].clips[0].notes ==
          (std::vector<Note>{
              Note{"n3", 60, 100, 0, 240, 50},
              Note{"n5", 61, 90, 1, 240, 30},
              Note{"n4", 62, 80, 2, 480, 70},
          }));
    CHECK(editor.project().tracks[0].clips[0].controlEvents ==
          (std::vector<ControlEvent>{
              ControlEvent{"e4", 0, ControlEventType::ControlChange, 0, 7, 100, 0}}));
}

TEST_CASE(editingCommandsQuantizeUndoRedoRoundTrips) {
    Editor editor(makeQuantizeProject(0, 480, {
        Note{"n3", 60, 100, 0, 119, 10},
        Note{"n4", 61, 100, 0, 120, 10},
    }));
    const Project before = editor.project();
    execEditorCommand(editor, QuantizeNotesCommand{"c2", 240, std::nullopt});
    const Project after = editor.project();
    CHECK(after != before);
    CHECK(editor.undo());
    CHECK(editor.project() == before);
    CHECK(editor.redo());
    CHECK(editor.project() == after);
    CHECK(editor.project().tracks[0].clips[0].notes ==
          (std::vector<Note>{
              Note{"n3", 60, 100, 0, 0, 10},
              Note{"n4", 61, 100, 0, 240, 10},
          }));
}

TEST_CASE(editingCommandsQuantizeErrorsLeaveStateUntouched) {
    Editor editor(makeMarkerProject());
    const auto expectError = [&editor](EditCommand command, const std::string& expected) {
        const Project before = editor.project();
        const std::uint64_t version = editor.version();
        const bool canUndo = editor.canUndo();
        const bool canRedo = editor.canRedo();
        const std::string message = markerErrorMessage(editor, std::move(command));
        CHECK(message == expected);
        CHECK(editor.project() == before);
        CHECK(editor.version() == version);
        CHECK(editor.canUndo() == canUndo);
        CHECK(editor.canRedo() == canRedo);
    };

    // clipId is checked before gridTicks, and gridTicks before noteIds.
    expectError(QuantizeNotesCommand{"c999", 0, std::nullopt},
                "clip 'c999' does not exist");
    expectError(QuantizeNotesCommand{"", 240, std::nullopt}, "clip '' does not exist");
    expectError(QuantizeNotesCommand{"c999", 240, std::vector<std::string>{"n999"}},
                "clip 'c999' does not exist");
    expectError(QuantizeNotesCommand{"c2", 0, std::nullopt},
                "gridTicks out of range 1..0x0FFFFFFF");
    expectError(QuantizeNotesCommand{"c2", -1, std::nullopt},
                "gridTicks out of range 1..0x0FFFFFFF");
    expectError(QuantizeNotesCommand{"c2", kMaxTick + 1, std::nullopt},
                "gridTicks out of range 1..0x0FFFFFFF");
    expectError(QuantizeNotesCommand{"c2", 0, std::vector<std::string>{"n999"}},
                "gridTicks out of range 1..0x0FFFFFFF");
    expectError(QuantizeNotesCommand{"c2", 240, std::vector<std::string>{"n999"}},
                "note 'n999' does not belong to clip 'c2'");
    // Multiple unknown IDs report the first in lexicographic set order.
    expectError(QuantizeNotesCommand{"c2", 240, std::vector<std::string>{"n999", "n998"}},
                "note 'n998' does not belong to clip 'c2'");

    // Unknown noteIds are reported before fitsInClip of an otherwise failing selection.
    const Project fitsBase = makeQuantizeProject(100, 480, {
        Note{"n3", 60, 100, 0, 0, 0},
    });
    Editor fitsEditor(fitsBase);
    const std::string unknown = markerErrorMessage(
        fitsEditor, QuantizeNotesCommand{"c2", 240, std::vector<std::string>{"n999"}});
    CHECK(unknown == "note 'n999' does not belong to clip 'c2'");
    const std::string fits = markerErrorMessage(
        fitsEditor, QuantizeNotesCommand{"c2", 240, std::nullopt});
    CHECK(fits == "note 'n3' would fall outside clip tick range after quantize");
    CHECK(fitsEditor.project() == fitsBase);
    CHECK(fitsEditor.version() == 0U);

    CHECK(editor.version() == 0U);
    CHECK(!editor.canUndo());
    CHECK(!editor.canRedo());
    CHECK(editor.project() == makeMarkerProject());
    CHECK(throwsCommandError([&] {
        execEditorCommand(editor, QuantizeNotesCommand{"c2", 0, std::nullopt});
    }));
    CHECK(!throwsCommandError([&] {
        execEditorCommand(editor, QuantizeNotesCommand{"c2", 240, std::nullopt});
    }));

    // Two failing notes: the first in traversal order is reported (array order when noteIds
    // is omitted, lexicographic set order when given).
    const Project twoFits = makeQuantizeProject(100, 480, {
        Note{"n4", 60, 100, 0, 0, 0},
        Note{"n3", 62, 100, 0, 0, 0},
    });
    Editor twoFitsEditor(twoFits);
    const std::string firstAll = markerErrorMessage(
        twoFitsEditor, QuantizeNotesCommand{"c2", 240, std::nullopt});
    CHECK(firstAll == "note 'n4' would fall outside clip tick range after quantize");
    const std::string firstLex = markerErrorMessage(
        twoFitsEditor, QuantizeNotesCommand{"c2", 240, std::vector<std::string>{"n4", "n3"}});
    CHECK(firstLex == "note 'n3' would fall outside clip tick range after quantize");
    CHECK(twoFitsEditor.project() == twoFits);
    CHECK(twoFitsEditor.version() == 0U);
}

TEST_CASE(editingCommandsQuantizeThousandNotePerformance) {
    Project project;
    project.tempoMap = {TempoEvent{0, 500000}};
    project.timeSignatures = {TimeSignatureEvent{0, 4, 4}};
    Track track;
    track.id = allocateId(project, IdKind::Track);
    track.name = "Piano";
    Clip clip;
    clip.id = allocateId(project, IdKind::Clip);
    clip.startTick = 0;
    clip.lengthTicks = 1000 * 120;
    clip.notes.reserve(1000);
    for (int i = 0; i < 1000; ++i) {
        Note note;
        note.id = allocateId(project, IdKind::Note);
        note.pitch = 48 + (i % 36);
        note.velocity = 100;
        note.channel = 0;
        note.startTick = static_cast<Tick>(i) * 120 + (i % 7) * 10;
        note.durationTicks = 60;
        clip.notes.push_back(std::move(note));
    }
    track.clips.push_back(std::move(clip));
    project.tracks.push_back(std::move(track));
    Editor editor(std::move(project));

    const auto start = std::chrono::steady_clock::now();
    const CommandResult result =
        execEditorCommand(editor, QuantizeNotesCommand{"c2", 240, std::nullopt});
    const auto end = std::chrono::steady_clock::now();
    const double elapsedMs = std::chrono::duration<double, std::milli>(end - start).count();
    std::cout << "quantize_notes perf (1000 notes): " << elapsedMs << "ms\n";

    // Target is under 100ms (docs/requirements.md v0.7.0 NFR-5); the bound is generous so
    // slow CI machines do not fail, the printed number is the real check.
    constexpr double kGenerousLimitMs = 100.0;
    CHECK(elapsedMs < kGenerousLimitMs);
    CHECK(result.affectedNotes == 1000U);
    CHECK(editor.project().tracks[0].clips[0].notes.size() == 1000U);
}

namespace {

// FR-4 example clip: c2 (0..1920) with n3 (0..240), n4 (480..960), n5 (900..1380) and
// CC events e6@120, e7@960; nextId is 8 so split allocates c8 and n9.
Project makeSplitMergeProject() {
    Project project;
    project.tempoMap = {TempoEvent{0, 500000}};
    project.timeSignatures = {TimeSignatureEvent{0, 4, 4}};
    project.keySignatures = {KeySignatureEvent{0, 0, false}};
    Track track;
    track.id = "t1";
    track.name = "Piano";
    Clip clip;
    clip.id = "c2";
    clip.startTick = 0;
    clip.lengthTicks = 1920;
    clip.notes = {
        Note{"n3", 60, 100, 0, 0, 240},
        Note{"n4", 62, 90, 1, 480, 480},
        Note{"n5", 64, 80, 2, 900, 480},
    };
    clip.controlEvents = {
        ControlEvent{"e6", 120, ControlEventType::ControlChange, 0, 7, 100, 0},
        ControlEvent{"e7", 960, ControlEventType::ControlChange, 0, 7, 64, 0},
    };
    track.clips = {clip};
    project.tracks = {track};
    project.nextId = 8;
    return project;
}

}  // namespace

TEST_CASE(editingCommandsSplitClipSplitsCrossingNoteAndMovesEvents) {
    Editor editor(makeSplitMergeProject());
    const CommandResult result = execEditorCommand(editor, SplitClipCommand{"c2", 960});
    // New IDs: the new clip first, then the right half of the crossing note.
    CHECK(result.createdIds == (std::vector<std::string>{"c8", "n9"}));
    CHECK(result.affectedClips == 2U);
    CHECK(result.affectedNotes == 2U);  // 1 truncated crossing note + 1 note in the right clip
    CHECK(result.affectedControlEvents == 1U);
    CHECK(result.affectedTracks == 0U);
    CHECK(result.affectedAutomationLanes == 0U);
    CHECK(result.affectedAutomationPoints == 0U);
    CHECK(result.affectedMarkers == 0U);

    const std::vector<Clip>& clips = editor.project().tracks[0].clips;
    CHECK(clips.size() == 2U);
    CHECK(clips[0] == (Clip{
                          "c2", 0, 960,
                          {
                              Note{"n3", 60, 100, 0, 0, 240},
                              Note{"n4", 62, 90, 1, 480, 480},
                              Note{"n5", 64, 80, 2, 900, 60},
                          },
                          {ControlEvent{"e6", 120, ControlEventType::ControlChange, 0, 7, 100, 0}},
                      }));
    CHECK(clips[1] == (Clip{
                          "c8", 960, 960,
                          {
                              Note{"n9", 64, 80, 2, 0, 420},
                          },
                          {ControlEvent{"e7", 0, ControlEventType::ControlChange, 0, 7, 64, 0}},
                      }));
    CHECK(editor.project().nextId == 10U);
    CHECK(editor.version() == 1U);
}

TEST_CASE(editingCommandsMergeClipsJoinsAdjacentClips) {
    Editor editor(makeSplitMergeProject());
    execEditorCommand(editor, SplitClipCommand{"c2", 960});
    const CommandResult result = execEditorCommand(editor, MergeClipsCommand{"c2", "c8"});
    CHECK(result.createdIds.empty());
    CHECK(result.affectedClips == 2U);
    CHECK(result.affectedNotes == 1U);
    CHECK(result.affectedControlEvents == 1U);
    CHECK(result.affectedTracks == 0U);

    const std::vector<Clip>& clips = editor.project().tracks[0].clips;
    CHECK(clips.size() == 1U);
    // The crossing note stays split: n5 remains truncated at 900..960 and its right half
    // n9 lands at 960..1380; e7 returns to relative tick 960.
    CHECK(clips[0] == (Clip{
                          "c2", 0, 1920,
                          {
                              Note{"n3", 60, 100, 0, 0, 240},
                              Note{"n4", 62, 90, 1, 480, 480},
                              Note{"n5", 64, 80, 2, 900, 60},
                              Note{"n9", 64, 80, 2, 960, 420},
                          },
                          {
                              ControlEvent{"e6", 120, ControlEventType::ControlChange, 0, 7, 100, 0},
                              ControlEvent{"e7", 960, ControlEventType::ControlChange, 0, 7, 64, 0},
                          },
                      }));
    CHECK(editor.project().nextId == 10U);  // merge allocates no ID and never rewinds nextId
    CHECK(editor.version() == 2U);
}

TEST_CASE(editingCommandsSplitClipNoteBoundaries) {
    Project project = makeSplitMergeProject();
    Clip& clip = project.tracks[0].clips[0];
    clip.notes = {
        Note{"n3", 60, 100, 0, 940, 20},  // ends exactly at the cut: stays left untouched
        Note{"n4", 61, 100, 0, 960, 120},  // starts at the cut: moves right, relative 0
        Note{"n5", 62, 100, 0, 950, 0},    // zero duration before the cut: stays left
        Note{"n6", 63, 100, 0, 990, 0},    // zero duration after the cut: moves right
    };
    clip.controlEvents = {
        ControlEvent{"e7", 959, ControlEventType::ControlChange, 0, 7, 100, 0},
        ControlEvent{"e8", 960, ControlEventType::ControlChange, 0, 7, 64, 0},
    };
    project.nextId = 9;
    Editor editor(project);
    const CommandResult result = execEditorCommand(editor, SplitClipCommand{"c2", 960});
    CHECK(result.createdIds == std::vector<std::string>{"c9"});
    CHECK(result.affectedClips == 2U);
    CHECK(result.affectedNotes == 2U);  // both right-clip notes, none truncated
    CHECK(result.affectedControlEvents == 1U);

    const std::vector<Clip>& clips = editor.project().tracks[0].clips;
    CHECK(clips[0].notes ==
          (std::vector<Note>{
              Note{"n3", 60, 100, 0, 940, 20},
              Note{"n5", 62, 100, 0, 950, 0},
          }));
    CHECK(clips[0].controlEvents ==
          (std::vector<ControlEvent>{
              ControlEvent{"e7", 959, ControlEventType::ControlChange, 0, 7, 100, 0},
          }));
    CHECK(clips[1].notes ==
          (std::vector<Note>{
              Note{"n4", 61, 100, 0, 0, 120},
              Note{"n6", 63, 100, 0, 30, 0},
          }));
    CHECK(clips[1].controlEvents ==
          (std::vector<ControlEvent>{
              ControlEvent{"e8", 0, ControlEventType::ControlChange, 0, 7, 64, 0},
          }));
}

TEST_CASE(editingCommandsSplitClipOrdersRightHalfIdsByCanonicalNoteOrder) {
    // Notes are stored out of canonical order: n3 (start 0, pitch 66) sorts before n6
    // (start 480, pitch 61), so n3's right half gets n8 and n6's gets n9. In the new
    // right clip both halves sit at relative 0, where pitch 61 sorts before 66, so the
    // right clip order (n9, n8) differs from the allocation order.
    Project project = makeSplitMergeProject();
    Clip& clip = project.tracks[0].clips[0];
    clip.notes = {
        Note{"n6", 61, 100, 0, 480, 520},  // crossing, sorts second
        Note{"n3", 66, 100, 0, 0, 1200},   // crossing, sorts first
    };
    clip.controlEvents.clear();
    project.nextId = 7;
    Editor editor(project);
    const CommandResult result = execEditorCommand(editor, SplitClipCommand{"c2", 960});
    CHECK(result.createdIds == (std::vector<std::string>{"c7", "n8", "n9"}));
    CHECK(result.affectedNotes == 4U);  // 2 truncated + 2 right-clip notes

    const std::vector<Clip>& clips = editor.project().tracks[0].clips;
    CHECK(clips[0].notes ==
          (std::vector<Note>{
              Note{"n3", 66, 100, 0, 0, 960},
              Note{"n6", 61, 100, 0, 480, 480},
          }));
    CHECK(clips[1].notes ==
          (std::vector<Note>{
              Note{"n9", 61, 100, 0, 0, 40},
              Note{"n8", 66, 100, 0, 0, 240},
          }));
}

TEST_CASE(editingCommandsSplitClipOnOffsetClip) {
    // Clip c2 starts at 100 and ends at 600; the cut at absolute 300 splits n4 (200..400).
    Project project = makeSplitMergeProject();
    Clip& clip = project.tracks[0].clips[0];
    clip.startTick = 100;
    clip.lengthTicks = 500;
    clip.notes = {
        Note{"n3", 60, 100, 0, 20, 60},    // absolute 120..180, stays left
        Note{"n4", 62, 100, 0, 100, 200},  // absolute 200..400, split at 300
        Note{"n5", 64, 100, 0, 250, 100},  // absolute 350..450, moves right
    };
    clip.controlEvents = {
        ControlEvent{"e6", 199, ControlEventType::ControlChange, 0, 7, 100, 0},  // abs 299
        ControlEvent{"e7", 200, ControlEventType::ControlChange, 0, 7, 64, 0},   // abs 300
    };
    project.nextId = 8;
    Editor editor(project);
    const CommandResult result = execEditorCommand(editor, SplitClipCommand{"c2", 300});
    CHECK(result.createdIds == (std::vector<std::string>{"c8", "n9"}));
    CHECK(result.affectedClips == 2U);
    CHECK(result.affectedNotes == 3U);  // truncated n4 + right clip notes n5 and n9
    CHECK(result.affectedControlEvents == 1U);

    const std::vector<Clip>& clips = editor.project().tracks[0].clips;
    CHECK(clips[0] == (Clip{
                          "c2", 100, 200,
                          {
                              Note{"n3", 60, 100, 0, 20, 60},
                              Note{"n4", 62, 100, 0, 100, 100},
                          },
                          {ControlEvent{"e6", 199, ControlEventType::ControlChange, 0, 7, 100, 0}},
                      }));
    CHECK(clips[1] == (Clip{
                          "c8", 300, 300,
                          {
                              Note{"n9", 62, 100, 0, 0, 100},
                              Note{"n5", 64, 100, 0, 50, 100},
                          },
                          {ControlEvent{"e7", 0, ControlEventType::ControlChange, 0, 7, 64, 0}},
                      }));

    // A cut before the clip start is reported as outside the clip, not out of range.
    Editor beforeEditor(project);
    CHECK(markerErrorMessage(beforeEditor, SplitClipCommand{"c2", 100}) ==
          "split tick must be strictly inside clip 'c2'");
    CHECK(markerErrorMessage(beforeEditor, SplitClipCommand{"c2", 50}) ==
          "split tick must be strictly inside clip 'c2'");
}

TEST_CASE(editingCommandsSplitClipAllowsEmptyHalves) {
    Project project = makeSplitMergeProject();
    project.tracks[0].clips[0].notes.clear();
    project.tracks[0].clips[0].controlEvents.clear();
    Editor editor(project);
    const CommandResult result = execEditorCommand(editor, SplitClipCommand{"c2", 960});
    CHECK(result.createdIds == std::vector<std::string>{"c8"});
    CHECK(result.affectedClips == 2U);
    CHECK(result.affectedNotes == 0U);
    CHECK(result.affectedControlEvents == 0U);
    const std::vector<Clip>& clips = editor.project().tracks[0].clips;
    CHECK(clips[0] == (Clip{"c2", 0, 960, {}, {}}));
    CHECK(clips[1] == (Clip{"c8", 960, 960, {}, {}}));
}

TEST_CASE(editingCommandsSplitClipHandlesNearMaxTick) {
    Project project = makeSplitMergeProject();
    Clip& clip = project.tracks[0].clips[0];
    clip.startTick = kMaxTick - 1000;
    clip.lengthTicks = 1000;
    clip.notes = {
        Note{"n3", 60, 100, 0, 0, 400},    // ends before the cut
        Note{"n4", 62, 100, 0, 400, 200},  // crosses the cut at kMaxTick - 500
        Note{"n5", 64, 100, 0, 900, 100},  // ends at kMaxTick
    };
    clip.controlEvents = {
        ControlEvent{"e6", 500, ControlEventType::ControlChange, 0, 7, 100, 0},
    };
    project.nextId = 8;
    Editor editor(project);
    const CommandResult result =
        execEditorCommand(editor, SplitClipCommand{"c2", kMaxTick - 500});
    CHECK(result.createdIds == (std::vector<std::string>{"c8", "n9"}));
    CHECK(result.affectedClips == 2U);
    CHECK(result.affectedNotes == 3U);  // truncated n4 + right clip notes n9 and n5
    CHECK(result.affectedControlEvents == 1U);
    const std::vector<Clip>& clips = editor.project().tracks[0].clips;
    CHECK(clips[0] == (Clip{
                          "c2", kMaxTick - 1000, 500,
                          {
                              Note{"n3", 60, 100, 0, 0, 400},
                              Note{"n4", 62, 100, 0, 400, 100},
                          },
                          {},
                      }));
    CHECK(clips[1] == (Clip{
                          "c8", kMaxTick - 500, 500,
                          {
                              Note{"n9", 62, 100, 0, 0, 100},
                              Note{"n5", 64, 100, 0, 400, 100},
                          },
                          {ControlEvent{"e6", 0, ControlEventType::ControlChange, 0, 7, 100, 0}},
                      }));
    CHECK(clips[1].startTick + clips[1].lengthTicks == kMaxTick);

    // The same clip merges back into one span ending at kMaxTick.
    const CommandResult mergeResult = execEditorCommand(editor, MergeClipsCommand{"c2", "c8"});
    CHECK(mergeResult.affectedClips == 2U);
    CHECK(mergeResult.affectedNotes == 2U);
    CHECK(mergeResult.affectedControlEvents == 1U);
    CHECK(mergeResult.createdIds.empty());
    CHECK(editor.project().tracks[0].clips.size() == 1U);
    const Clip& merged = editor.project().tracks[0].clips[0];
    CHECK(merged.startTick == kMaxTick - 1000);
    CHECK(merged.lengthTicks == 1000);
    CHECK(merged.notes ==
          (std::vector<Note>{
              Note{"n3", 60, 100, 0, 0, 400},
              Note{"n4", 62, 100, 0, 400, 100},
              Note{"n9", 62, 100, 0, 500, 100},
              Note{"n5", 64, 100, 0, 900, 100},
          }));
}

TEST_CASE(editingCommandsSplitAndMergeRestoreTextWithoutCrossingNotes) {
    Project project = makeSplitMergeProject();
    Clip& clip = project.tracks[0].clips[0];
    clip.notes = {
        Note{"n3", 60, 100, 0, 0, 240},
        Note{"n4", 62, 90, 1, 480, 420},
    };
    clip.controlEvents.clear();
    const std::string before = daw::io::ProjectJson::serialize(project);
    Editor editor(project);
    execEditorCommand(editor, SplitClipCommand{"c2", 960});
    CHECK(daw::io::ProjectJson::serialize(editor.project()) != before);
    execEditorCommand(editor, MergeClipsCommand{"c2", "c8"});
    // Only nextId stays advanced; the structure and serialized text match the original.
    Project restored = editor.project();
    CHECK(restored.nextId == 9U);
    restored.nextId = project.nextId;
    CHECK(restored == project);
    CHECK(daw::io::ProjectJson::serialize(restored) == before);
}

TEST_CASE(editingCommandsSplitClipOnMarkerProjectLeavesAllNotesLeft) {
    // makeMarkerProject: c2 (0..480), n3 (0..240), e4@0. Splitting at 240 keeps both
    // events in the left clip, so the right clip is empty and nothing is counted.
    Editor editor(makeMarkerProject());
    const Project before = editor.project();
    const CommandResult splitResult = execEditorCommand(editor, SplitClipCommand{"c2", 240});
    CHECK(splitResult.createdIds == std::vector<std::string>{"c7"});
    CHECK(splitResult.affectedClips == 2U);
    CHECK(splitResult.affectedNotes == 0U);
    CHECK(splitResult.affectedControlEvents == 0U);
    const std::vector<Clip>& splitClips = editor.project().tracks[0].clips;
    CHECK(splitClips.size() == 2U);
    CHECK(splitClips[0] == (Clip{
                               "c2", 0, 240,
                               {
                                   Note{"n3", 60, 100, 0, 0, 240},
                               },
                               {ControlEvent{"e4", 0, ControlEventType::ControlChange, 0, 7, 100, 0}},
                           }));
    CHECK(splitClips[1] == (Clip{"c7", 240, 240, {}, {}}));

    const CommandResult mergeResult = execEditorCommand(editor, MergeClipsCommand{"c2", "c7"});
    CHECK(mergeResult.createdIds.empty());
    CHECK(mergeResult.affectedClips == 2U);
    CHECK(mergeResult.affectedNotes == 0U);
    CHECK(mergeResult.affectedControlEvents == 0U);
    Project restored = editor.project();
    CHECK(restored.nextId == 8U);  // merge leaves the split-allocated ID taken
    restored.nextId = before.nextId;
    CHECK(restored == before);
}

TEST_CASE(editingCommandsSplitAndMergeUndoRedoRoundTrip) {
    // split_clip undo/redo
    {
        Editor editor(makeSplitMergeProject());
        const Project before = editor.project();
        execEditorCommand(editor, SplitClipCommand{"c2", 960});
        const Project after = editor.project();
        CHECK(after != before);
        CHECK(editor.undo());
        Project restored = editor.project();
        CHECK(restored.nextId == 10U);  // IDs allocated by split stay taken
        restored.nextId = before.nextId;
        CHECK(restored == before);
        CHECK(editor.redo());
        CHECK(editor.project() == after);
    }
    // merge_clips undo/redo
    {
        Editor editor(makeSplitMergeProject());
        execEditorCommand(editor, SplitClipCommand{"c2", 960});
        const Project before = editor.project();
        execEditorCommand(editor, MergeClipsCommand{"c2", "c8"});
        const Project after = editor.project();
        CHECK(after != before);
        CHECK(editor.undo());
        CHECK(editor.project() == before);
        CHECK(editor.canRedo());
        CHECK(editor.redo());
        CHECK(editor.project() == after);
    }
}

TEST_CASE(editingCommandsSplitClipErrorsLeaveStateUntouched) {
    Editor editor(makeSplitMergeProject());
    const auto expectError = [&editor](EditCommand command, const std::string& expected) {
        const Project before = editor.project();
        const std::uint64_t version = editor.version();
        const bool canUndo = editor.canUndo();
        const bool canRedo = editor.canRedo();
        const std::string message = markerErrorMessage(editor, std::move(command));
        CHECK(message == expected);
        CHECK(editor.project() == before);
        CHECK(editor.version() == version);
        CHECK(editor.canUndo() == canUndo);
        CHECK(editor.canRedo() == canRedo);
    };

    // Validation order: clipId, then tick range, then strictly-inside.
    expectError(SplitClipCommand{"c999", -1}, "clip 'c999' does not exist");
    expectError(SplitClipCommand{"", 0}, "clip '' does not exist");
    expectError(SplitClipCommand{"c2", -1}, "tick out of range 0..0x0FFFFFFF");
    expectError(SplitClipCommand{"c2", kMaxTick + 1}, "tick out of range 0..0x0FFFFFFF");
    expectError(SplitClipCommand{"c2", 0}, "split tick must be strictly inside clip 'c2'");
    expectError(SplitClipCommand{"c2", 1920}, "split tick must be strictly inside clip 'c2'");
    expectError(SplitClipCommand{"c2", 1921}, "split tick must be strictly inside clip 'c2'");
    expectError(SplitClipCommand{"c2", kMaxTick}, "split tick must be strictly inside clip 'c2'");

    // A zero-length clip has no legal split tick: every in-range tick is outside it.
    Project zeroLength = makeSplitMergeProject();
    zeroLength.tracks[0].clips[0].lengthTicks = 0;
    zeroLength.tracks[0].clips[0].notes.clear();
    zeroLength.tracks[0].clips[0].controlEvents.clear();
    Editor zeroEditor(zeroLength);
    for (Tick tick : {Tick{0}, Tick{1}, Tick{960}, Tick{kMaxTick}}) {
        const std::string message =
            markerErrorMessage(zeroEditor, SplitClipCommand{"c2", tick});
        CHECK(message == "split tick must be strictly inside clip 'c2'");
    }
    CHECK(markerErrorMessage(zeroEditor, SplitClipCommand{"c2", -1}) ==
          "tick out of range 0..0x0FFFFFFF");
    CHECK(markerErrorMessage(zeroEditor, SplitClipCommand{"c2", kMaxTick + 1}) ==
          "tick out of range 0..0x0FFFFFFF");
    CHECK(zeroEditor.project() == zeroLength);
    CHECK(zeroEditor.version() == 0U);

    // Clip c2 (0..480) only accepts ticks 1..479.
    Editor markerEditor(makeMarkerProject());
    CHECK(markerErrorMessage(markerEditor, SplitClipCommand{"c2", 0}) ==
          "split tick must be strictly inside clip 'c2'");
    CHECK(markerErrorMessage(markerEditor, SplitClipCommand{"c2", 480}) ==
          "split tick must be strictly inside clip 'c2'");

    CHECK(editor.version() == 0U);
    CHECK(!editor.canUndo());
    CHECK(!editor.canRedo());
    CHECK(editor.project() == makeSplitMergeProject());
    CHECK(throwsCommandError([&] {
        execEditorCommand(editor, SplitClipCommand{"c2", 0});
    }));
}

TEST_CASE(editingCommandsMergeClipsErrorsLeaveStateUntouched) {
    Project project = makeSplitMergeProject();
    // t1 also gets c9 (1920..2400) right after c2, c10 (2400..2880) after c9 and c11
    // (1000..1100) overlapping c2; t7 gets its own c8 (0..960).
    Track other;
    other.id = "t7";
    other.name = "Lead";
    other.clips = {Clip{"c8", 0, 960, {}, {}}};
    project.tracks.push_back(other);
    project.tracks[0].clips.push_back(Clip{"c9", 1920, 480, {}, {}});
    project.tracks[0].clips.push_back(Clip{"c10", 2400, 480, {}, {}});
    project.tracks[0].clips.push_back(Clip{"c11", 1000, 100, {}, {}});
    sortClips(project.tracks[0].clips);
    project.nextId = 12;

    Editor editor(project);
    const auto expectError = [&editor](EditCommand command, const std::string& expected) {
        const Project before = editor.project();
        const std::uint64_t version = editor.version();
        const bool canUndo = editor.canUndo();
        const bool canRedo = editor.canRedo();
        const std::string message = markerErrorMessage(editor, std::move(command));
        CHECK(message == expected);
        CHECK(editor.project() == before);
        CHECK(editor.version() == version);
        CHECK(editor.canUndo() == canUndo);
        CHECK(editor.canRedo() == canRedo);
    };

    // Both IDs are resolved before any other check, first then second.
    expectError(MergeClipsCommand{"c999", "c2"}, "clip 'c999' does not exist");
    expectError(MergeClipsCommand{"c2", "c999"}, "clip 'c999' does not exist");
    expectError(MergeClipsCommand{"c999", "c998"}, "clip 'c999' does not exist");
    expectError(MergeClipsCommand{"", ""}, "clip '' does not exist");
    expectError(MergeClipsCommand{"c2", "c2"}, "clip 'c2' cannot be merged with itself");
    expectError(MergeClipsCommand{"c2", "c8"},
                "clip 'c8' is not on the same track as 'c2'");
    expectError(MergeClipsCommand{"c8", "c2"},
                "clip 'c2' is not on the same track as 'c8'");
    // Overlap and gap both fail the adjacency check; first must come before second.
    expectError(MergeClipsCommand{"c9", "c2"},
                "clip 'c2' must start at the end of clip 'c9'");
    expectError(MergeClipsCommand{"c2", "c10"},
                "clip 'c10' must start at the end of clip 'c2'");
    expectError(MergeClipsCommand{"c2", "c11"},
                "clip 'c11' must start at the end of clip 'c2'");
    expectError(MergeClipsCommand{"c11", "c2"},
                "clip 'c2' must start at the end of clip 'c11'");
    expectError(MergeClipsCommand{"c10", "c9"},
                "clip 'c9' must start at the end of clip 'c10'");

    CHECK(editor.version() == 0U);
    CHECK(!editor.canUndo());
    CHECK(!editor.canRedo());
    CHECK(editor.project() == project);

    // A batch whose split succeeds and merge fails rolls the split back too, leaving no
    // consumed IDs behind.
    const std::vector<EditCommand> failing{
        SplitClipCommand{"c2", 960},
        MergeClipsCommand{"c2", "c999"},
    };
    std::string message;
    try {
        editor.executeBatch(failing, 0);
    } catch (const CommandError& error) {
        message = error.what();
    }
    CHECK(message == "clip 'c999' does not exist");
    CHECK(editor.project() == project);
    CHECK(editor.version() == 0U);
    CHECK(!editor.canUndo());
    CHECK(!editor.canRedo());
}

TEST_CASE(editingCommandsMergeClipsSortsMergedEventsAndDoesNotAllocateIds) {
    // Adjacent clips starting at 100 and 500; the right clip's events shift by 400 and
    // are folded into canonical order with the left clip's events.
    Project project = makeSplitMergeProject();
    Clip& left = project.tracks[0].clips[0];
    left.startTick = 100;
    left.lengthTicks = 400;
    left.notes = {
        Note{"n3", 60, 100, 0, 0, 100},
        Note{"n4", 62, 100, 0, 300, 100},
    };
    left.controlEvents = {
        ControlEvent{"e6", 300, ControlEventType::ControlChange, 0, 7, 100, 0},
    };
    Clip right;
    right.id = "c8";
    right.startTick = 500;
    right.lengthTicks = 400;
    right.notes = {
        Note{"n5", 61, 90, 1, 0, 80},
        Note{"n9", 64, 80, 2, 100, 60},
    };
    right.controlEvents = {
        ControlEvent{"e7", 0, ControlEventType::ControlChange, 0, 7, 64, 0},
    };
    project.tracks[0].clips.push_back(right);
    project.nextId = 10;
    Editor editor(project);
    const CommandResult result = execEditorCommand(editor, MergeClipsCommand{"c2", "c8"});
    CHECK(result.createdIds.empty());
    CHECK(result.affectedClips == 2U);
    CHECK(result.affectedNotes == 2U);
    CHECK(result.affectedControlEvents == 1U);
    CHECK(editor.project().nextId == 10U);
    const std::vector<Clip>& clips = editor.project().tracks[0].clips;
    CHECK(clips.size() == 1U);
    CHECK(clips[0] == (Clip{
                          "c2", 100, 800,
                          {
                              Note{"n3", 60, 100, 0, 0, 100},
                              Note{"n4", 62, 100, 0, 300, 100},
                              Note{"n5", 61, 90, 1, 400, 80},
                              Note{"n9", 64, 80, 2, 500, 60},
                          },
                          {
                              ControlEvent{"e6", 300, ControlEventType::ControlChange, 0, 7, 100, 0},
                              ControlEvent{"e7", 400, ControlEventType::ControlChange, 0, 7, 64, 0},
                          },
                      }));
}

TEST_CASE(editingCommandsSplitClipThousandNotePerformance) {
    Project project;
    project.tempoMap = {TempoEvent{0, 500000}};
    project.timeSignatures = {TimeSignatureEvent{0, 4, 4}};
    Track track;
    track.id = allocateId(project, IdKind::Track);
    track.name = "Piano";
    Clip clip;
    clip.id = allocateId(project, IdKind::Clip);
    clip.startTick = 0;
    clip.lengthTicks = 1000 * 120;
    clip.notes.reserve(1000);
    for (int i = 0; i < 1000; ++i) {
        Note note;
        note.id = allocateId(project, IdKind::Note);
        note.pitch = 48 + (i % 36);
        note.velocity = 100;
        note.channel = 0;
        note.startTick = static_cast<Tick>(i) * 120 + (i % 7) * 10;
        note.durationTicks = 60;
        clip.notes.push_back(std::move(note));
    }
    track.clips.push_back(std::move(clip));
    project.tracks.push_back(std::move(track));
    Editor editor(std::move(project));

    // The cut at 500 * 120 falls in the gap after note 499, so no note crosses it and
    // exactly 500 notes move to the right clip.
    const auto splitStart = std::chrono::steady_clock::now();
    const CommandResult splitResult =
        execEditorCommand(editor, SplitClipCommand{"c2", 500 * 120});
    const auto splitEnd = std::chrono::steady_clock::now();
    const double splitMs =
        std::chrono::duration<double, std::milli>(splitEnd - splitStart).count();
    std::cout << "split_clip perf (1000 notes): " << splitMs << "ms\n";

    const std::string rightId = editor.project().tracks[0].clips[1].id;
    const auto mergeStart = std::chrono::steady_clock::now();
    const CommandResult mergeResult = execEditorCommand(editor, MergeClipsCommand{"c2", rightId});
    const auto mergeEnd = std::chrono::steady_clock::now();
    const double mergeMs =
        std::chrono::duration<double, std::milli>(mergeEnd - mergeStart).count();
    std::cout << "merge_clips perf (1000 notes): " << mergeMs << "ms\n";

    // Target is under 100ms (docs/requirements.md v0.7.0 NFR-5); the bound is generous so
    // slow CI machines do not fail, the printed number is the real check.
    constexpr double kGenerousLimitMs = 100.0;
    CHECK(splitMs < kGenerousLimitMs);
    CHECK(mergeMs < kGenerousLimitMs);
    CHECK(splitResult.affectedClips == 2U);
    CHECK(splitResult.affectedNotes == 500U);
    CHECK(mergeResult.affectedClips == 2U);
    CHECK(mergeResult.affectedNotes == 500U);
    CHECK(editor.project().tracks[0].clips.size() == 1U);
    CHECK(editor.project().tracks[0].clips[0].notes.size() == 1000U);
}
