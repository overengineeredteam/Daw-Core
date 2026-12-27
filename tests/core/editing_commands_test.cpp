#include "test_framework.hpp"

#include "daw/core/commands.hpp"
#include "daw/core/document.hpp"
#include "daw/core/editor.hpp"

#include <cstddef>
#include <cstdint>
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
