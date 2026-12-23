#include "test_framework.hpp"

#include "daw/core/commands.hpp"
#include "daw/core/document.hpp"
#include "daw/core/editor.hpp"

#include <cstdint>
#include <limits>
#include <string>
#include <utility>
#include <vector>

using namespace daw::core;
using namespace daw::test;

namespace {

// Valid project: tempo/4-4 at tick 0, track t1 (channel 3) with clip c2 (start 100,
// length 1000); nextId is 3.
Project makeProject() {
    Project project;
    project.tempoMap.push_back(TempoEvent{0, 500000});
    project.timeSignatures.push_back(TimeSignatureEvent{0, 4, 4});
    Track track;
    track.id = allocateId(project, IdKind::Track);
    track.name = "Piano";
    track.channel = 3;
    Clip clip;
    clip.id = allocateId(project, IdKind::Clip);
    clip.startTick = 100;
    clip.lengthTicks = 1000;
    track.clips.push_back(std::move(clip));
    project.tracks.push_back(std::move(track));
    return project;
}

// t1: clip c2 (start 100) with notes n3, n4 and event e5; clip c6 (start 500) with note n7;
// automation lane a8 with two points. t9 is an empty second track; nextId is 10.
Project makeRichProject() {
    Project project = makeProject();
    Clip& clip = project.tracks[0].clips[0];
    clip.notes.push_back(Note{allocateId(project, IdKind::Note), 60, 100, 3, 0, 100});
    clip.notes.push_back(Note{allocateId(project, IdKind::Note), 64, 90, 3, 50, 50});
    clip.controlEvents.push_back(ControlEvent{allocateId(project, IdKind::ControlEvent), 10,
                                              ControlEventType::ControlChange, 3, 7, 100, 0});
    Clip second;
    second.id = allocateId(project, IdKind::Clip);
    second.startTick = 500;
    second.lengthTicks = 200;
    second.notes.push_back(Note{allocateId(project, IdKind::Note), 62, 80, 3, 0, 20});
    project.tracks[0].clips.push_back(std::move(second));
    sortClips(project.tracks[0].clips);
    AutomationLane lane;
    lane.id = allocateId(project, IdKind::AutomationLane);
    lane.parameter = "gain";
    lane.points = {{0, 1.0}, {100, 0.5}};
    project.tracks[0].automation.push_back(std::move(lane));
    Track other;
    other.id = allocateId(project, IdKind::Track);
    other.name = "Other";
    project.tracks.push_back(std::move(other));
    return project;
}

CommandResult exec(Editor& editor, EditCommand command) {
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

// A failed command must not change project, version or undo availability.
template <typename Command>
void expectRejected(Editor& editor, const Command& command) {
    const Project before = editor.project();
    const std::uint64_t version = editor.version();
    const bool canUndo = editor.canUndo();
    const bool canRedo = editor.canRedo();
    CHECK(throwsCommandError([&] { exec(editor, EditCommand{command}); }));
    CHECK(editor.project() == before);
    CHECK(editor.version() == version);
    CHECK(editor.canUndo() == canUndo);
    CHECK(editor.canRedo() == canRedo);
}

// Undo restores the pre-command content (nextId stays monotonic); redo restores the result.
template <typename Command>
void expectUndoRedo(Editor& editor, const Command& command) {
    const Project before = editor.project();
    exec(editor, EditCommand{command});
    const Project after = editor.project();
    CHECK(after != before);
    CHECK(editor.undo());
    Project restored = editor.project();
    Project expectedBefore = before;
    restored.nextId = 0;
    expectedBefore.nextId = 0;
    CHECK(restored == expectedBefore);
    CHECK(editor.redo());
    CHECK(editor.project() == after);
}

const Note* findNote(const Clip& clip, const std::string& id) {
    for (const Note& note : clip.notes) {
        if (note.id == id) return &note;
    }
    return nullptr;
}

const ControlEvent* findEvent(const Clip& clip, const std::string& id) {
    for (const ControlEvent& event : clip.controlEvents) {
        if (event.id == id) return &event;
    }
    return nullptr;
}

}  // namespace

TEST_CASE(commandsAddTrackDefaults) {
    Editor editor(makeProject());
    const CommandResult result = exec(editor, AddTrackCommand{"Lead"});

    const Track& track = editor.project().tracks.back();
    CHECK(track.id == "t3");
    CHECK(track.name == "Lead");
    CHECK(track.channel == 0);
    CHECK(track.gain == 1.0);
    CHECK(track.pan == 0.0);
    CHECK(!track.mute);
    CHECK(!track.solo);
    CHECK(track.route == "master");
    CHECK(track.instrument == (Instrument{"builtin.synth", "default"}));
    CHECK(track.clips.empty());
    CHECK(track.automation.empty());
    CHECK(result.affectedTracks == 1U);
    CHECK((result.createdIds == std::vector<std::string>{"t3"}));
    CHECK(editor.project().nextId == 4U);
    CHECK(validateProject(editor.project()).empty());
}

TEST_CASE(commandsAddTrackWritesOptionalFields) {
    Editor editor(makeProject());
    AddTrackCommand command{"Synth"};
    command.channel = 15;
    command.gain = 0.25;
    command.pan = -1.0;
    command.mute = true;
    command.solo = true;
    command.instrument = Instrument{"custom.pack", "pad"};
    const CommandResult result = exec(editor, command);

    const Track& track = editor.project().tracks.back();
    CHECK(track.id == "t3");
    CHECK(track.channel == 15);
    CHECK(track.gain == 0.25);
    CHECK(track.pan == -1.0);
    CHECK(track.mute);
    CHECK(track.solo);
    CHECK(track.instrument == (Instrument{"custom.pack", "pad"}));
    CHECK((result.createdIds == std::vector<std::string>{"t3"}));
    CHECK(validateProject(editor.project()).empty());

    // Values that happen to equal the defaults are still written explicitly.
    AddTrackCommand explicitDefaults{"Defaults"};
    explicitDefaults.channel = 0;
    explicitDefaults.gain = 1.0;
    explicitDefaults.pan = 0.0;
    explicitDefaults.mute = false;
    explicitDefaults.solo = false;
    exec(editor, explicitDefaults);
    const Track& second = editor.project().tracks.back();
    CHECK(second.id == "t4");
    CHECK(second.channel == 0);
    CHECK(second.gain == 1.0);
    CHECK(second.pan == 0.0);
    CHECK(!second.mute);
    CHECK(!second.solo);
}

TEST_CASE(commandsAddTrackRejectsInvalidFields) {
    Editor editor(makeProject());
    expectRejected(editor, AddTrackCommand{""});

    AddTrackCommand badChannel{"T"};
    badChannel.channel = -1;
    expectRejected(editor, badChannel);
    badChannel.channel = 16;
    expectRejected(editor, badChannel);

    AddTrackCommand badPan{"T"};
    badPan.pan = -1.0001;
    expectRejected(editor, badPan);
    badPan.pan = 1.0001;
    expectRejected(editor, badPan);
    badPan.pan = std::numeric_limits<double>::quiet_NaN();
    expectRejected(editor, badPan);

    AddTrackCommand badGain{"T"};
    badGain.gain = std::numeric_limits<double>::infinity();
    expectRejected(editor, badGain);
    badGain.gain = -std::numeric_limits<double>::infinity();
    expectRejected(editor, badGain);
    badGain.gain = std::numeric_limits<double>::quiet_NaN();
    expectRejected(editor, badGain);

    AddTrackCommand badInstrument{"T"};
    badInstrument.instrument = Instrument{"", "default"};
    expectRejected(editor, badInstrument);
    badInstrument.instrument = Instrument{"builtin.synth", ""};
    expectRejected(editor, badInstrument);

    // Validation runs before any ID allocation.
    CHECK(editor.project().nextId == 3U);
}

TEST_CASE(commandsRemoveTrackCascades) {
    Editor editor(makeRichProject());
    const CommandResult result = exec(editor, RemoveTrackCommand{"t1"});

    CHECK(editor.project().tracks.size() == 1U);
    CHECK(editor.project().tracks[0].id == "t9");
    CHECK(result.affectedTracks == 1U);
    CHECK(result.affectedClips == 2U);
    CHECK(result.affectedNotes == 3U);
    CHECK(result.affectedControlEvents == 1U);
    CHECK(result.affectedAutomationLanes == 1U);
    CHECK(result.affectedAutomationPoints == 2U);
    CHECK(result.createdIds.empty());
    CHECK(validateProject(editor.project()).empty());

    // Commands referencing the deleted track's content now fail.
    expectRejected(editor, AddNotesCommand{"c2", {NewNote{60, 100, std::nullopt, 0, 10}}});
    expectRejected(editor, RemoveNotesCommand{"c2", {"n3"}});
    expectRejected(editor, SetTrackNameCommand{"t1", "X"});
}

TEST_CASE(commandsRemoveTrackRejectsUnknownId) {
    Editor editor(makeRichProject());
    expectRejected(editor, RemoveTrackCommand{"t99"});
    expectRejected(editor, RemoveTrackCommand{""});
    expectRejected(editor, RemoveTrackCommand{"c2"});
}

TEST_CASE(commandsSetTrackNameAndChannel) {
    Editor editor(makeProject());
    const CommandResult renamed = exec(editor, SetTrackNameCommand{"t1", "Strings"});
    CHECK(editor.project().tracks[0].name == "Strings");
    CHECK(renamed.affectedTracks == 1U);
    CHECK(renamed.createdIds.empty());

    exec(editor, AddNotesCommand{"c2", {NewNote{60, 100, std::nullopt, 0, 10}}});
    const CommandResult rechanneled = exec(editor, SetTrackChannelCommand{"t1", 15});
    CHECK(editor.project().tracks[0].channel == 15);
    CHECK(rechanneled.affectedTracks == 1U);
    // Track.channel is only the default for new events; existing notes keep their channel.
    CHECK(editor.project().tracks[0].clips[0].notes[0].channel == 3);
    exec(editor, AddNotesCommand{"c2", {NewNote{62, 100, std::nullopt, 0, 10}}});
    CHECK(editor.project().tracks[0].clips[0].notes.back().channel == 15);

    expectRejected(editor, SetTrackNameCommand{"t1", ""});
    expectRejected(editor, SetTrackNameCommand{"t99", "X"});
    expectRejected(editor, SetTrackChannelCommand{"t1", -1});
    expectRejected(editor, SetTrackChannelCommand{"t1", 16});
    expectRejected(editor, SetTrackChannelCommand{"t99", 1});
}

TEST_CASE(commandsAddNotesDefaultsAndCanonicalOrder) {
    Editor editor(makeProject());
    AddNotesCommand command{"c2", {}};
    command.notes.push_back(NewNote{64, 80, std::nullopt, 100, 50});
    command.notes.push_back(NewNote{60, 90, std::nullopt, 0, 100});
    command.notes.push_back(NewNote{60, 70, 7, 0, 100});
    command.notes.push_back(NewNote{60, 60, std::nullopt, 0, 50});
    const CommandResult result = exec(editor, command);

    CHECK(result.affectedNotes == 4U);
    CHECK((result.createdIds == std::vector<std::string>{"n3", "n4", "n5", "n6"}));
    CHECK(editor.project().nextId == 7U);
    const Clip& clip = editor.project().tracks[0].clips[0];
    CHECK(clip.notes.size() == 4U);
    // Omitted channel takes the owning track's channel; explicit channel wins.
    CHECK((clip.notes[0] == Note{"n6", 60, 60, 3, 0, 50}));
    CHECK((clip.notes[1] == Note{"n4", 60, 90, 3, 0, 100}));
    CHECK((clip.notes[2] == Note{"n5", 60, 70, 7, 0, 100}));
    CHECK((clip.notes[3] == Note{"n3", 64, 80, 3, 100, 50}));
    CHECK(validateProject(editor.project()).empty());

    // Zero duration and an end exactly at kMaxTick are allowed.
    Editor boundary(makeProject());
    const Tick maxStart = kMaxTick - 100;
    const CommandResult edge = exec(boundary, AddNotesCommand{
                                               "c2", {NewNote{60, 1, std::nullopt, maxStart, 0}}});
    CHECK(edge.affectedNotes == 1U);
    CHECK(boundary.project().tracks[0].clips[0].notes[0].startTick == maxStart);
    CHECK(validateProject(boundary.project()).empty());
}

TEST_CASE(commandsAddNotesRejectsInvalidAndIsAtomic) {
    Editor editor(makeProject());
    const auto withNote = [&](NewNote note) {
        AddNotesCommand command{"c2", {NewNote{60, 100, std::nullopt, 0, 10}, note}};
        expectRejected(editor, command);
    };
    expectRejected(editor, AddNotesCommand{"c99", {NewNote{60, 100, std::nullopt, 0, 10}}});
    withNote(NewNote{-1, 100, std::nullopt, 0, 10});
    withNote(NewNote{128, 100, std::nullopt, 0, 10});
    withNote(NewNote{60, 0, std::nullopt, 0, 10});
    withNote(NewNote{60, 128, std::nullopt, 0, 10});
    withNote(NewNote{60, 100, -1, 0, 10});
    withNote(NewNote{60, 100, 16, 0, 10});
    withNote(NewNote{60, 100, std::nullopt, -1, 10});
    withNote(NewNote{60, 100, std::nullopt, 0, -1});
    withNote(NewNote{60, 100, std::nullopt, kMaxTick - 100, 1});
    withNote(NewNote{60, 100, std::nullopt, kMaxTick, 0});
    CHECK(editor.project().nextId == 3U);
}

TEST_CASE(commandsRemoveNotes) {
    Editor editor(makeRichProject());
    const CommandResult result = exec(editor, RemoveNotesCommand{"c2", {"n3", "n4"}});
    CHECK(result.affectedNotes == 2U);
    CHECK(result.createdIds.empty());
    CHECK(editor.project().tracks[0].clips[0].notes.empty());
    CHECK(editor.project().tracks[0].clips[1].notes.size() == 1U);

    // Whole command fails if any ID is unknown or belongs to another clip.
    expectRejected(editor, RemoveNotesCommand{"c2", {"n7"}});
    expectRejected(editor, RemoveNotesCommand{"c2", {"n99"}});
    expectRejected(editor, RemoveNotesCommand{"c99", {"n7"}});
}

TEST_CASE(commandsMoveNotes) {
    Editor editor(makeRichProject());
    const auto clip = [&]() -> const Clip& { return editor.project().tracks[0].clips[0]; };
    // n3 starts at 0, n4 at 50; moving n3 by +60 puts n4 first in canonical order.
    const CommandResult result = exec(editor, MoveNotesCommand{"c2", {"n3"}, 60});
    CHECK(result.affectedNotes == 1U);
    CHECK(clip().notes[0].id == "n4");
    CHECK(clip().notes[1].id == "n3");
    CHECK(clip().notes[1].startTick == 60);
    CHECK(clip().notes[1].durationTicks == 100);

    // Negative delta: n4 at 50 moves back to 0.
    exec(editor, MoveNotesCommand{"c2", {"n4"}, -50});
    CHECK(findNote(clip(), "n4")->startTick == 0);

    // Moving n4 (now at 0) below zero fails.
    expectRejected(editor, MoveNotesCommand{"c2", {"n4"}, -1});

    // Upper bound: clip.startTick (100) + newStart + duration (50 for n4) <= kMaxTick.
    const Tick maxDelta = kMaxTick - 100 - 50;
    expectRejected(editor, MoveNotesCommand{"c2", {"n4"}, maxDelta + 1});
    expectRejected(editor, MoveNotesCommand{"c2", {"n4"}, std::numeric_limits<Tick>::min()});
    exec(editor, MoveNotesCommand{"c2", {"n4"}, maxDelta});
    CHECK(findNote(clip(), "n4")->startTick == maxDelta);
    CHECK(findNote(clip(), "n4")->startTick + findNote(clip(), "n4")->durationTicks == kMaxTick - 100);
    CHECK(validateProject(editor.project()).empty());

    // Atomic: one bad ID rejects the whole command.
    expectRejected(editor, MoveNotesCommand{"c2", {"n4", "n7"}, -1});
    expectRejected(editor, MoveNotesCommand{"c2", {"n99"}, 0});
    expectRejected(editor, MoveNotesCommand{"c99", {"n4"}, 0});
}

TEST_CASE(commandsSetNoteVelocityAndDuration) {
    Editor editor(makeRichProject());
    const CommandResult velocity = exec(editor, SetNoteVelocityCommand{"c2", {"n3", "n4"}, 127});
    CHECK(velocity.affectedNotes == 2U);
    CHECK(editor.project().tracks[0].clips[0].notes[0].velocity == 127);
    CHECK(editor.project().tracks[0].clips[0].notes[1].velocity == 127);

    expectRejected(editor, SetNoteVelocityCommand{"c2", {"n3"}, 0});
    expectRejected(editor, SetNoteVelocityCommand{"c2", {"n3"}, 128});
    expectRejected(editor, SetNoteVelocityCommand{"c2", {"n7"}, 100});
    expectRejected(editor, SetNoteVelocityCommand{"c2", {"n99"}, 100});
    expectRejected(editor, SetNoteVelocityCommand{"c99", {"n3"}, 100});

    const CommandResult duration = exec(editor, SetNoteDurationCommand{"c2", {"n3"}, 0});
    CHECK(duration.affectedNotes == 1U);
    CHECK(findNote(editor.project().tracks[0].clips[0], "n3")->durationTicks == 0);
    const Tick maxDuration =
        kMaxTick - 100 - findNote(editor.project().tracks[0].clips[0], "n4")->startTick;
    exec(editor, SetNoteDurationCommand{"c2", {"n4"}, maxDuration});
    CHECK(findNote(editor.project().tracks[0].clips[0], "n4")->durationTicks == maxDuration);
    CHECK(validateProject(editor.project()).empty());

    expectRejected(editor, SetNoteDurationCommand{"c2", {"n4"}, -1});
    expectRejected(editor, SetNoteDurationCommand{"c2", {"n4"}, maxDuration + 1});
    expectRejected(editor, SetNoteDurationCommand{"c2", {"n3", "n7"}, 10});
    expectRejected(editor, SetNoteDurationCommand{"c2", {"n99"}, 10});
    expectRejected(editor, SetNoteDurationCommand{"c99", {"n3"}, 10});
}

TEST_CASE(commandsSetNoteDurationResortsCanonicalOrder) {
    Editor editor(makeProject());
    exec(editor, AddNotesCommand{"c2", {NewNote{60, 100, std::nullopt, 0, 100},
                                        NewNote{60, 100, std::nullopt, 0, 200}}});
    const std::string firstId = editor.project().tracks[0].clips[0].notes[0].id;
    CHECK(editor.project().tracks[0].clips[0].notes[0].durationTicks == 100);
    exec(editor, SetNoteDurationCommand{"c2", {firstId}, 300});
    const Clip& after = editor.project().tracks[0].clips[0];
    CHECK(after.notes[0].durationTicks == 200);
    CHECK(after.notes[1].durationTicks == 300);
}

TEST_CASE(commandsAddControlEventsAllTypes) {
    Editor editor(makeProject());
    AddControlEventsCommand command{"c2", {}};
    command.events.push_back(NewControlEvent{50, ControlEventType::ChannelPressure, 2,
                                             std::nullopt, 40, std::nullopt});
    command.events.push_back(NewControlEvent{0, ControlEventType::ControlChange, 3, 7, 100,
                                             std::nullopt});
    command.events.push_back(NewControlEvent{0, ControlEventType::ProgramChange, 3, std::nullopt,
                                             std::nullopt, 5});
    command.events.push_back(NewControlEvent{0, ControlEventType::PitchBend, 3, std::nullopt, 8192,
                                             std::nullopt});
    command.events.push_back(NewControlEvent{0, ControlEventType::PolyPressure, 3, 60, 30,
                                             std::nullopt});
    const CommandResult result = exec(editor, command);

    CHECK(result.affectedControlEvents == 5U);
    CHECK(result.createdIds == (std::vector<std::string>{"e3", "e4", "e5", "e6", "e7"}));
    CHECK(editor.project().nextId == 8U);
    const Clip& clip = editor.project().tracks[0].clips[0];
    CHECK(clip.controlEvents.size() == 5U);
    // Canonical order: tick, type order (cc, program, bend, poly, channel pressure).
    // IDs follow input order: e3=channel_pressure@50, e4=cc, e5=program, e6=bend, e7=poly.
    CHECK((clip.controlEvents[0] == ControlEvent{"e4", 0, ControlEventType::ControlChange, 3, 7, 100, 0}));
    CHECK((clip.controlEvents[1] == ControlEvent{"e5", 0, ControlEventType::ProgramChange, 3, 0, 0, 5}));
    CHECK((clip.controlEvents[2] == ControlEvent{"e6", 0, ControlEventType::PitchBend, 3, 0, 8192, 0}));
    CHECK((clip.controlEvents[3] == ControlEvent{"e7", 0, ControlEventType::PolyPressure, 3, 60, 30, 0}));
    CHECK((clip.controlEvents[4] == ControlEvent{"e3", 50, ControlEventType::ChannelPressure, 2, 0, 40, 0}));
    CHECK(validateProject(editor.project()).empty());
}

TEST_CASE(commandsAddControlEventsRejectsInvalid) {
    Editor editor(makeProject());
    const auto withEvent = [&](NewControlEvent event) {
        AddControlEventsCommand command{"c2", {}};
        command.events.push_back(NewControlEvent{0, ControlEventType::ControlChange, 3, 7, 100,
                                                 std::nullopt});
        command.events.push_back(event);
        expectRejected(editor, command);
    };
    expectRejected(editor, AddControlEventsCommand{"c99", {}});

    // channel is required for every type; out-of-range fails.
    withEvent(NewControlEvent{0, ControlEventType::ControlChange, -1, 7, 100, std::nullopt});
    withEvent(NewControlEvent{0, ControlEventType::ControlChange, 16, 7, 100, std::nullopt});
    withEvent(NewControlEvent{0, ControlEventType::PitchBend, 16, std::nullopt, 8192, std::nullopt});

    // tick bounds: relative >= 0, absolute clip.startTick + tick <= kMaxTick.
    withEvent(NewControlEvent{-1, ControlEventType::ControlChange, 3, 7, 100, std::nullopt});
    withEvent(NewControlEvent{kMaxTick - 100 + 1, ControlEventType::ControlChange, 3, 7, 100,
                              std::nullopt});

    // Type-specific fields are required and range-checked.
    withEvent(NewControlEvent{0, ControlEventType::ControlChange, 3, std::nullopt, 100, std::nullopt});
    withEvent(NewControlEvent{0, ControlEventType::ControlChange, 3, 7, std::nullopt, std::nullopt});
    withEvent(NewControlEvent{0, ControlEventType::ControlChange, 3, 128, 100, std::nullopt});
    withEvent(NewControlEvent{0, ControlEventType::ControlChange, 3, -1, 100, std::nullopt});
    withEvent(NewControlEvent{0, ControlEventType::ControlChange, 3, 7, 128, std::nullopt});
    withEvent(NewControlEvent{0, ControlEventType::ControlChange, 3, 7, -1, std::nullopt});
    withEvent(NewControlEvent{0, ControlEventType::ProgramChange, 3, std::nullopt, std::nullopt,
                              std::nullopt});
    withEvent(NewControlEvent{0, ControlEventType::ProgramChange, 3, std::nullopt, std::nullopt, 128});
    withEvent(NewControlEvent{0, ControlEventType::ProgramChange, 3, std::nullopt, std::nullopt, -1});
    withEvent(NewControlEvent{0, ControlEventType::PitchBend, 3, std::nullopt, std::nullopt, std::nullopt});
    withEvent(NewControlEvent{0, ControlEventType::PitchBend, 3, std::nullopt, 16384, std::nullopt});
    withEvent(NewControlEvent{0, ControlEventType::PitchBend, 3, std::nullopt, -1, std::nullopt});
    withEvent(NewControlEvent{0, ControlEventType::PolyPressure, 3, std::nullopt, 30, std::nullopt});
    withEvent(NewControlEvent{0, ControlEventType::PolyPressure, 3, 60, std::nullopt, std::nullopt});
    withEvent(NewControlEvent{0, ControlEventType::PolyPressure, 3, 128, 30, std::nullopt});
    withEvent(NewControlEvent{0, ControlEventType::PolyPressure, 3, 60, 128, std::nullopt});
    withEvent(NewControlEvent{0, ControlEventType::ChannelPressure, 3, std::nullopt, std::nullopt,
                              std::nullopt});
    withEvent(NewControlEvent{0, ControlEventType::ChannelPressure, 3, std::nullopt, 128, std::nullopt});
    withEvent(NewControlEvent{0, ControlEventType::ChannelPressure, 3, std::nullopt, -1, std::nullopt});
    CHECK(editor.project().nextId == 3U);

    // Values at the inclusive upper bounds succeed; fields not belonging to the type are zeroed.
    AddControlEventsCommand edge{"c2", {}};
    edge.events.push_back(NewControlEvent{kMaxTick - 100, ControlEventType::PitchBend, 0, 99, 16383, 99});
    edge.events.push_back(NewControlEvent{0, ControlEventType::ProgramChange, 15, 99, 99, 127});
    edge.events.push_back(NewControlEvent{0, ControlEventType::ChannelPressure, 0, 99, 127, 99});
    exec(editor, edge);
    const Clip& clip = editor.project().tracks[0].clips[0];
    CHECK(clip.controlEvents[2].tick == kMaxTick - 100);
    CHECK(clip.controlEvents[2].number == 0);
    CHECK(clip.controlEvents[2].program == 0);
    CHECK(clip.controlEvents[0].number == 0);
    CHECK(clip.controlEvents[0].value == 0);
    CHECK(clip.controlEvents[1].number == 0);
    CHECK(clip.controlEvents[1].program == 0);
    CHECK(validateProject(editor.project()).empty());
}

TEST_CASE(commandsRemoveControlEvents) {
    Editor editor(makeRichProject());
    const CommandResult result = exec(editor, RemoveControlEventsCommand{"c2", {"e5"}});
    CHECK(result.affectedControlEvents == 1U);
    CHECK(result.createdIds.empty());
    CHECK(editor.project().tracks[0].clips[0].controlEvents.empty());

    expectRejected(editor, RemoveControlEventsCommand{"c2", {"e5"}});
    expectRejected(editor, RemoveControlEventsCommand{"c2", {"e99"}});
    expectRejected(editor, RemoveControlEventsCommand{"c99", {"e5"}});
}

TEST_CASE(commandsSetControlEventPartialUpdate) {
    Editor editor(makeRichProject());
    SetControlEventCommand command{"c2", "e5"};
    command.number = 64;
    command.value = 127;
    const CommandResult result = exec(editor, command);
    CHECK(result.affectedControlEvents == 1U);
    CHECK(result.createdIds.empty());
    const ControlEvent* event = findEvent(editor.project().tracks[0].clips[0], "e5");
    CHECK(*event == (ControlEvent{"e5", 10, ControlEventType::ControlChange, 3, 64, 127, 0}));

    SetControlEventCommand retime{"c2", "e5"};
    retime.tick = 200;
    retime.channel = 1;
    exec(editor, retime);
    event = findEvent(editor.project().tracks[0].clips[0], "e5");
    CHECK(*event == (ControlEvent{"e5", 200, ControlEventType::ControlChange, 1, 64, 127, 0}));
    CHECK(validateProject(editor.project()).empty());
}

TEST_CASE(commandsSetControlEventRejectsInvalid) {
    Editor editor(makeRichProject());
    const auto base = [](std::optional<Tick> tick, std::optional<ControlEventType> type,
                         std::optional<int> channel, std::optional<int> number,
                         std::optional<int> value, std::optional<int> program) {
        SetControlEventCommand command{"c2", "e5"};
        command.tick = tick;
        command.type = type;
        command.channel = channel;
        command.number = number;
        command.value = value;
        command.program = program;
        return command;
    };
    expectRejected(editor, SetControlEventCommand{"c99", "e5"});
    expectRejected(editor, SetControlEventCommand{"c2", "e99"});
    // e5 belongs to c2, not to the other clip.
    expectRejected(editor, SetControlEventCommand{"c6", "e5"});
    expectRejected(editor, base(std::nullopt, std::nullopt, -1, std::nullopt, std::nullopt, std::nullopt));
    expectRejected(editor, base(std::nullopt, std::nullopt, 16, std::nullopt, std::nullopt, std::nullopt));
    expectRejected(editor, base(-1, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt));
    expectRejected(editor, base(kMaxTick - 100 + 1, std::nullopt, std::nullopt, std::nullopt,
                                std::nullopt, std::nullopt));
    expectRejected(editor, base(std::nullopt, std::nullopt, std::nullopt, 128, std::nullopt, std::nullopt));
    expectRejected(editor, base(std::nullopt, std::nullopt, std::nullopt, std::nullopt, 128, std::nullopt));
    // program is not part of control_change, so it is ignored and stays 0.
    exec(editor, base(std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, 999));
    CHECK(findEvent(editor.project().tracks[0].clips[0], "e5")->program == 0);
}

TEST_CASE(commandsSetControlEventTypeChange) {
    Editor editor(makeRichProject());
    // Changing type without the new type's required fields fails and changes nothing.
    SetControlEventCommand toProgram{"c2", "e5"};
    toProgram.type = ControlEventType::ProgramChange;
    expectRejected(editor, toProgram);
    toProgram.program = 128;
    expectRejected(editor, toProgram);

    SetControlEventCommand toBend{"c2", "e5"};
    toBend.type = ControlEventType::PitchBend;
    expectRejected(editor, toBend);
    toBend.value = 16384;
    expectRejected(editor, toBend);

    // Changing type with the required fields clears old-type fields (number/value here).
    toProgram.program = 12;
    exec(editor, toProgram);
    CHECK(*findEvent(editor.project().tracks[0].clips[0], "e5") ==
          (ControlEvent{"e5", 10, ControlEventType::ProgramChange, 3, 0, 0, 12}));

    // Same-type partial update afterwards keeps the program.
    SetControlEventCommand retime{"c2", "e5"};
    retime.tick = 20;
    exec(editor, retime);
    CHECK(*findEvent(editor.project().tracks[0].clips[0], "e5") ==
          (ControlEvent{"e5", 20, ControlEventType::ProgramChange, 3, 0, 0, 12}));

    // Changing back to control_change requires both number and value in this command.
    SetControlEventCommand toCc{"c2", "e5"};
    toCc.type = ControlEventType::ControlChange;
    toCc.number = 7;
    expectRejected(editor, toCc);
    toCc.value = 64;
    exec(editor, toCc);
    CHECK(*findEvent(editor.project().tracks[0].clips[0], "e5") ==
          (ControlEvent{"e5", 20, ControlEventType::ControlChange, 3, 7, 64, 0}));

    // Setting the same type explicitly behaves like a partial update.
    SetControlEventCommand sameType{"c2", "e5"};
    sameType.type = ControlEventType::ControlChange;
    sameType.value = 65;
    exec(editor, sameType);
    CHECK(*findEvent(editor.project().tracks[0].clips[0], "e5") ==
          (ControlEvent{"e5", 20, ControlEventType::ControlChange, 3, 7, 65, 0}));
    CHECK(validateProject(editor.project()).empty());
}

TEST_CASE(commandsTimelineTempo) {
    Editor editor(makeProject());
    // Insert out of order keeps the list strictly ascending.
    CommandResult result = exec(editor, SetTempoCommand{960, 250000});
    CHECK(result.createdIds.empty());
    CHECK(result.affectedTracks == 0U);
    exec(editor, SetTempoCommand{480, 400000});
    CHECK((editor.project().tempoMap ==
           std::vector<TempoEvent>{{0, 500000}, {480, 400000}, {960, 250000}}));

    // Same tick overwrites in place; tick 0 can be overwritten.
    exec(editor, SetTempoCommand{480, 300000});
    exec(editor, SetTempoCommand{0, 600000});
    CHECK((editor.project().tempoMap ==
           std::vector<TempoEvent>{{0, 600000}, {480, 300000}, {960, 250000}}));

    expectRejected(editor, SetTempoCommand{-1, 500000});
    expectRejected(editor, SetTempoCommand{kMaxTick + 1, 500000});
    expectRejected(editor, SetTempoCommand{100, 0});
    expectRejected(editor, SetTempoCommand{100, 0x1000000});
    expectRejected(editor, RemoveTempoCommand{0});
    expectRejected(editor, RemoveTempoCommand{100});
    expectRejected(editor, RemoveTempoCommand{-1});

    exec(editor, RemoveTempoCommand{480});
    CHECK((editor.project().tempoMap ==
           std::vector<TempoEvent>{{0, 600000}, {960, 250000}}));
    exec(editor, SetTempoCommand{kMaxTick, 0xFFFFFF});
    CHECK(editor.project().tempoMap.back() == (TempoEvent{kMaxTick, 0xFFFFFF}));
    CHECK(validateProject(editor.project()).empty());

    // A timeline with entries must keep a tick-0 entry.
    Editor empty;
    expectRejected(empty, SetTempoCommand{480, 500000});
}

TEST_CASE(commandsTimelineTimeSignature) {
    Editor editor(makeProject());
    exec(editor, SetTimeSignatureCommand{1920, 3, 8});
    exec(editor, SetTimeSignatureCommand{960, 6, 16});
    CHECK((editor.project().timeSignatures ==
           std::vector<TimeSignatureEvent>{{0, 4, 4}, {960, 6, 16}, {1920, 3, 8}}));
    exec(editor, SetTimeSignatureCommand{960, 2, 2});
    exec(editor, SetTimeSignatureCommand{0, 7, 8});
    CHECK((editor.project().timeSignatures ==
           std::vector<TimeSignatureEvent>{{0, 7, 8}, {960, 2, 2}, {1920, 3, 8}}));

    expectRejected(editor, SetTimeSignatureCommand{-1, 4, 4});
    expectRejected(editor, SetTimeSignatureCommand{kMaxTick + 1, 4, 4});
    expectRejected(editor, SetTimeSignatureCommand{100, 0, 4});
    expectRejected(editor, SetTimeSignatureCommand{100, 256, 4});
    expectRejected(editor, SetTimeSignatureCommand{100, 4, 0});
    expectRejected(editor, SetTimeSignatureCommand{100, 4, 3});
    expectRejected(editor, SetTimeSignatureCommand{100, 4, 65536});
    expectRejected(editor, SetTimeSignatureCommand{100, 4, -4});
    expectRejected(editor, RemoveTimeSignatureCommand{0});
    expectRejected(editor, RemoveTimeSignatureCommand{100});

    exec(editor, SetTimeSignatureCommand{kMaxTick, 255, 32768});
    CHECK(editor.project().timeSignatures.back() == (TimeSignatureEvent{kMaxTick, 255, 32768}));
    exec(editor, RemoveTimeSignatureCommand{1920});
    CHECK(editor.project().timeSignatures.size() == 3U);
    CHECK(editor.project().timeSignatures[1].tick == 960);
    CHECK(validateProject(editor.project()).empty());

    Editor empty;
    expectRejected(empty, SetTimeSignatureCommand{480, 4, 4});
}

TEST_CASE(commandsTimelineKeySignature) {
    Editor editor(makeProject());
    // Key signatures have no tick-0 requirement, and the list may start non-empty.
    CommandResult result = exec(editor, SetKeySignatureCommand{960, 2, false});
    CHECK(result.createdIds.empty());
    exec(editor, SetKeySignatureCommand{480, -3, true});
    CHECK((editor.project().keySignatures ==
           std::vector<KeySignatureEvent>{{480, -3, true}, {960, 2, false}}));
    exec(editor, SetKeySignatureCommand{480, 7, false});
    exec(editor, SetKeySignatureCommand{0, -7, true});
    CHECK((editor.project().keySignatures ==
           std::vector<KeySignatureEvent>{{0, -7, true}, {480, 7, false}, {960, 2, false}}));

    expectRejected(editor, SetKeySignatureCommand{-1, 0, false});
    expectRejected(editor, SetKeySignatureCommand{kMaxTick + 1, 0, false});
    expectRejected(editor, SetKeySignatureCommand{100, -8, false});
    expectRejected(editor, SetKeySignatureCommand{100, 8, false});
    expectRejected(editor, RemoveKeySignatureCommand{100});
    expectRejected(editor, RemoveKeySignatureCommand{-1});

    exec(editor, RemoveKeySignatureCommand{0});
    CHECK(editor.project().keySignatures.size() == 2U);
    exec(editor, RemoveKeySignatureCommand{960});
    exec(editor, RemoveKeySignatureCommand{480});
    CHECK(editor.project().keySignatures.empty());
    CHECK(validateProject(editor.project()).empty());

    // Unlike tempo/meter, a key signature list without tick 0 is valid.
    exec(editor, SetKeySignatureCommand{480, 1, false});
    CHECK(validateProject(editor.project()).empty());
}

TEST_CASE(commandsUndoRedoEachCommand) {
    {
        Editor editor(makeProject());
        expectUndoRedo(editor, AddTrackCommand{"Lead"});
    }
    {
        Editor editor(makeRichProject());
        expectUndoRedo(editor, RemoveTrackCommand{"t1"});
    }
    {
        Editor editor(makeProject());
        expectUndoRedo(editor, SetTrackNameCommand{"t1", "Strings"});
    }
    {
        Editor editor(makeProject());
        expectUndoRedo(editor, SetTrackChannelCommand{"t1", 9});
    }
    {
        Editor editor(makeProject());
        expectUndoRedo(editor, AddNotesCommand{"c2", {NewNote{60, 100, std::nullopt, 0, 10}}});
    }
    {
        Editor editor(makeRichProject());
        expectUndoRedo(editor, RemoveNotesCommand{"c2", {"n3"}});
    }
    {
        Editor editor(makeRichProject());
        expectUndoRedo(editor, MoveNotesCommand{"c2", {"n3"}, 25});
    }
    {
        Editor editor(makeRichProject());
        expectUndoRedo(editor, SetNoteVelocityCommand{"c2", {"n3"}, 50});
    }
    {
        Editor editor(makeRichProject());
        expectUndoRedo(editor, SetNoteDurationCommand{"c2", {"n3"}, 300});
    }
    {
        Editor editor(makeProject());
        expectUndoRedo(editor, AddControlEventsCommand{
                                   "c2", {NewControlEvent{0, ControlEventType::ControlChange, 1, 7, 100,
                                                          std::nullopt}}});
    }
    {
        Editor editor(makeRichProject());
        expectUndoRedo(editor, RemoveControlEventsCommand{"c2", {"e5"}});
    }
    {
        Editor editor(makeRichProject());
        SetControlEventCommand command{"c2", "e5"};
        command.type = ControlEventType::ProgramChange;
        command.program = 3;
        expectUndoRedo(editor, command);
    }
    {
        Editor editor(makeProject());
        expectUndoRedo(editor, SetTempoCommand{480, 400000});
    }
    {
        Editor editor(makeProject());
        exec(editor, SetTempoCommand{480, 400000});
        expectUndoRedo(editor, RemoveTempoCommand{480});
    }
    {
        Editor editor(makeProject());
        expectUndoRedo(editor, SetTimeSignatureCommand{480, 3, 4});
    }
    {
        Editor editor(makeProject());
        exec(editor, SetTimeSignatureCommand{480, 3, 4});
        expectUndoRedo(editor, RemoveTimeSignatureCommand{480});
    }
    {
        Editor editor(makeProject());
        expectUndoRedo(editor, SetKeySignatureCommand{480, -2, true});
    }
    {
        Editor editor(makeProject());
        exec(editor, SetKeySignatureCommand{480, -2, true});
        expectUndoRedo(editor, RemoveKeySignatureCommand{480});
    }
}

TEST_CASE(commandsBatchAccumulatesResultAndRollsBack) {
    Editor editor(makeProject());
    const Project before = editor.project();
    const std::vector<EditCommand> commands{
        AddTrackCommand{"Lead"},
        AddNotesCommand{"c2", {NewNote{60, 100, std::nullopt, 0, 10}, NewNote{64, 100, std::nullopt, 20, 10}}},
        AddControlEventsCommand{"c2", {NewControlEvent{0, ControlEventType::ControlChange, 0, 7, 100,
                                                       std::nullopt}}},
        SetTempoCommand{480, 400000},
    };
    const CommandResult result = editor.executeBatch(commands, 0);
    CHECK(result.affectedTracks == 1U);
    CHECK(result.affectedNotes == 2U);
    CHECK(result.affectedControlEvents == 1U);
    CHECK(result.createdIds == (std::vector<std::string>{"t3", "n4", "n5", "e6"}));
    CHECK(editor.version() == 1U);
    CHECK(validateProject(editor.project()).empty());

    // A failure in the middle of a batch discards earlier mutations and allocations.
    Editor failing(makeProject());
    const std::vector<EditCommand> badBatch{
        AddTrackCommand{"Lead"},
        AddNotesCommand{"c2", {NewNote{60, 100, std::nullopt, 0, 10}}},
        SetTempoCommand{480, 0},
    };
    CHECK(throwsCommandError([&] { failing.executeBatch(badBatch, 0); }));
    CHECK(failing.project() == before);
    CHECK(failing.version() == 0U);
    CHECK(!failing.canUndo());
    CHECK(!failing.canRedo());
}

TEST_CASE(commandsDuplicateIdsCountedOnce) {
    Editor seed(makeProject());
    const CommandResult added = seed.executeBatch(
        std::vector<EditCommand>{
            AddNotesCommand{"c2", {NewNote{60, 100, std::nullopt, 0, 10}}},
            AddControlEventsCommand{"c2", {NewControlEvent{0, ControlEventType::ControlChange, 0, 7, 100,
                                                           std::nullopt}}},
        },
        0);
    CHECK(added.affectedNotes == 1U);
    CHECK(added.affectedControlEvents == 1U);
    const Project project = seed.project();
    const std::string noteId = added.createdIds[0];
    const std::string eventId = added.createdIds[1];
    const Tick startBefore = project.tracks[0].clips[0].notes[0].startTick;

    Editor moveEditor(project);
    const CommandResult moved = moveEditor.executeBatch(
        std::vector<EditCommand>{MoveNotesCommand{"c2", {noteId, noteId}, 10}}, 0);
    CHECK(moved.affectedNotes == 1U);
    CHECK(moveEditor.project().tracks[0].clips[0].notes[0].startTick == startBefore + 10);

    Editor removeEditor(project);
    const CommandResult removed = removeEditor.executeBatch(
        std::vector<EditCommand>{RemoveNotesCommand{"c2", {noteId, noteId}}}, 0);
    CHECK(removed.affectedNotes == 1U);
    CHECK(removeEditor.project().tracks[0].clips[0].notes.empty());

    Editor controlEditor(project);
    const CommandResult controls = controlEditor.executeBatch(
        std::vector<EditCommand>{RemoveControlEventsCommand{"c2", {eventId, eventId}}}, 0);
    CHECK(controls.affectedControlEvents == 1U);
    CHECK(controlEditor.project().tracks[0].clips[0].controlEvents.empty());
}
