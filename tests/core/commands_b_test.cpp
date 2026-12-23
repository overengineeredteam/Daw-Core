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

// t1: clip c2 (start 100, length 1000) with notes n3 (tick 0), n4 (tick 50) and control
// event e5 (tick 10); clip c6 (start 500, length 200) with note n7; automation lane a8
// (gain) with points at ticks 0 and 100; t9 is an empty second track; nextId is 10.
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

// A failed command must not change project, version, undo/redo availability or nextId.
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

// Undo restores the pre-command content; redo restores the result. nextId is normalized
// away here because monotonicity is covered by editor_test.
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

const Clip* findClipIn(const Track& track, const std::string& id) {
    for (const Clip& clip : track.clips) {
        if (clip.id == id) return &clip;
    }
    return nullptr;
}

const AutomationLane* findLane(const Track& track, const std::string& parameter) {
    for (const AutomationLane& lane : track.automation) {
        if (lane.parameter == parameter) return &lane;
    }
    return nullptr;
}

}  // namespace

TEST_CASE(commandsAddClipCreatesOnTrack) {
    Editor editor(makeProject());
    const CommandResult result = exec(editor, AddClipCommand{"t1", 2000, 480});

    CHECK(result.affectedClips == 1U);
    CHECK(result.affectedTracks == 0U);
    CHECK((result.createdIds == std::vector<std::string>{"c3"}));
    CHECK(editor.project().nextId == 4U);
    const Track& track = editor.project().tracks[0];
    const Clip* created = findClipIn(track, "c3");
    CHECK(created != nullptr);
    CHECK(created->startTick == 2000);
    CHECK(created->lengthTicks == 480);
    CHECK(created->notes.empty());
    CHECK(created->controlEvents.empty());
    CHECK(validateProject(editor.project()).empty());

    // Two clips are kept in canonical order: startTick ascending, then id lexicographic.
    exec(editor, AddClipCommand{"t1", 0, 10});
    exec(editor, AddClipCommand{"t1", 100, 5});
    const auto& clips = editor.project().tracks[0].clips;
    CHECK(clips.size() == 4U);
    CHECK(clips[0].id == "c4");
    CHECK(clips[0].startTick == 0);
    // Same startTick 100: "c2" < "c5" lexicographically, not by creation order.
    CHECK(clips[1].id == "c2");
    CHECK(clips[2].id == "c5");
    CHECK(clips[3].id == "c3");
    CHECK(clips[3].startTick == 2000);
    CHECK(validateProject(editor.project()).empty());
}

TEST_CASE(commandsAddClipBoundariesAndRejects) {
    Editor editor(makeProject());
    // Zero length and an end exactly at kMaxTick are allowed.
    const CommandResult edge = exec(editor, AddClipCommand{"t1", kMaxTick, 0});
    CHECK(edge.affectedClips == 1U);
    Editor boundary(makeProject());
    const CommandResult atLimit = exec(boundary, AddClipCommand{"t1", 0, kMaxTick});
    CHECK(atLimit.affectedClips == 1U);
    CHECK(findClipIn(boundary.project().tracks[0], "c3")->lengthTicks == kMaxTick);
    CHECK(validateProject(boundary.project()).empty());

    expectRejected(editor, AddClipCommand{"t99", 0, 10});
    expectRejected(editor, AddClipCommand{"t1", -1, 10});
    expectRejected(editor, AddClipCommand{"t1", 0, -1});
    expectRejected(editor, AddClipCommand{"t1", kMaxTick, 1});
    expectRejected(editor, AddClipCommand{"t1", kMaxTick + 1, 0});
    expectRejected(editor, AddClipCommand{"t1", std::numeric_limits<Tick>::max(), 1});
    CHECK(editor.project().nextId == 4U);
}

TEST_CASE(commandsRemoveClipCascades) {
    Editor editor(makeRichProject());
    const CommandResult result = exec(editor, RemoveClipCommand{"c2"});

    CHECK(result.affectedClips == 1U);
    CHECK(result.affectedNotes == 2U);
    CHECK(result.affectedControlEvents == 1U);
    CHECK(result.affectedTracks == 0U);
    CHECK(result.createdIds.empty());
    const Track& track = editor.project().tracks[0];
    CHECK(track.clips.size() == 1U);
    CHECK(track.clips[0].id == "c6");
    CHECK(track.clips[0].notes.size() == 1U);
    CHECK(track.automation.size() == 1U);  // clip removal leaves track automation alone
    CHECK(validateProject(editor.project()).empty());

    // Commands referencing the deleted clip or its former children now fail.
    expectRejected(editor, RemoveClipCommand{"c2"});
    expectRejected(editor, MoveClipCommand{"c2", 0});
    expectRejected(editor, ResizeClipCommand{"c2", 100});
    expectRejected(editor, AddNotesCommand{"c2", {NewNote{60, 100, std::nullopt, 0, 10}}});
    expectRejected(editor, RemoveNotesCommand{"c2", {"n3"}});
    expectRejected(editor, RemoveControlEventsCommand{"c2", {"e5"}});

    // Clip in another track can be removed too; a clip absent everywhere fails.
    Editor other(makeRichProject());
    expectRejected(other, RemoveClipCommand{"t9"});
    expectRejected(other, RemoveClipCommand{"n3"});
    expectRejected(other, RemoveClipCommand{""});
}

TEST_CASE(commandsMoveClipPreservesEventsAndBounds) {
    Editor editor(makeRichProject());
    const auto clip = [&](const std::string& id) -> const Clip* {
        return findClipIn(editor.project().tracks[0], id);
    };
    const std::vector<Note> notesBefore = clip("c2")->notes;
    const std::vector<ControlEvent> eventsBefore = clip("c2")->controlEvents;

    // Moving past c6 (start 500) reorders clips; events keep their relative ticks.
    const CommandResult result = exec(editor, MoveClipCommand{"c2", 600});
    CHECK(result.affectedClips == 1U);
    CHECK(result.createdIds.empty());
    CHECK(editor.project().tracks[0].clips[0].id == "c6");
    CHECK(editor.project().tracks[0].clips[1].id == "c2");
    CHECK(clip("c2")->startTick == 600);
    CHECK(clip("c2")->lengthTicks == 1000);
    CHECK(clip("c2")->notes == notesBefore);
    CHECK(clip("c2")->controlEvents == eventsBefore);
    CHECK(validateProject(editor.project()).empty());

    // Moving to same startTick as c6 exercises the id tie-break: "c2" < "c6".
    exec(editor, MoveClipCommand{"c2", 500});
    CHECK(editor.project().tracks[0].clips[0].id == "c2");
    CHECK(editor.project().tracks[0].clips[1].id == "c6");

    // Upper bound: startTick + lengthTicks (1000) <= kMaxTick.
    const Tick maxStart = kMaxTick - 1000;
    expectRejected(editor, MoveClipCommand{"c2", maxStart + 1});
    expectRejected(editor, MoveClipCommand{"c2", -1});
    expectRejected(editor, MoveClipCommand{"c2", std::numeric_limits<Tick>::min() + 1000});
    expectRejected(editor, MoveClipCommand{"c99", 0});
    exec(editor, MoveClipCommand{"c2", maxStart});
    CHECK(clip("c2")->startTick == maxStart);
    CHECK(validateProject(editor.project()).empty());
}

TEST_CASE(commandsResizeClipPreservesEvents) {
    Editor editor(makeRichProject());
    const auto clip = [&](const std::string& id) -> const Clip* {
        return findClipIn(editor.project().tracks[0], id);
    };
    const std::vector<Note> notesBefore = clip("c2")->notes;
    const std::vector<ControlEvent> eventsBefore = clip("c2")->controlEvents;

    // Shorten below the events' positions: events stay in the model, untouched.
    const CommandResult shortened = exec(editor, ResizeClipCommand{"c2", 25});
    CHECK(shortened.affectedClips == 1U);
    CHECK(shortened.createdIds.empty());
    CHECK(clip("c2")->lengthTicks == 25);
    CHECK(clip("c2")->startTick == 100);
    CHECK(clip("c2")->notes == notesBefore);
    CHECK(clip("c2")->controlEvents == eventsBefore);
    CHECK(validateProject(editor.project()).empty());

    // Expand beyond previous length and to zero length; events still intact.
    exec(editor, ResizeClipCommand{"c2", 5000});
    CHECK(clip("c2")->lengthTicks == 5000);
    CHECK(clip("c2")->notes == notesBefore);
    exec(editor, ResizeClipCommand{"c2", 0});
    CHECK(clip("c2")->lengthTicks == 0);
    CHECK(clip("c2")->notes == notesBefore);
    CHECK(clip("c2")->controlEvents == eventsBefore);
    CHECK(validateProject(editor.project()).empty());

    // Upper bound: c2.startTick (100) + lengthTicks <= kMaxTick.
    const Tick maxLength = kMaxTick - 100;
    expectRejected(editor, ResizeClipCommand{"c2", maxLength + 1});
    expectRejected(editor, ResizeClipCommand{"c2", -1});
    expectRejected(editor, ResizeClipCommand{"c2", std::numeric_limits<Tick>::min()});
    expectRejected(editor, ResizeClipCommand{"c99", 10});
    exec(editor, ResizeClipCommand{"c2", maxLength});
    CHECK(clip("c2")->lengthTicks == maxLength);
    CHECK(validateProject(editor.project()).empty());
}

TEST_CASE(commandsSetTrackMixerFields) {
    Editor editor(makeProject());
    const CommandResult gain = exec(editor, SetTrackGainCommand{"t1", 0.25});
    CHECK(editor.project().tracks[0].gain == 0.25);
    CHECK(gain.affectedTracks == 1U);
    CHECK(gain.createdIds.empty());

    const CommandResult pan = exec(editor, SetTrackPanCommand{"t1", -1.0});
    CHECK(editor.project().tracks[0].pan == -1.0);
    CHECK(pan.affectedTracks == 1U);
    exec(editor, SetTrackPanCommand{"t1", 1.0});
    CHECK(editor.project().tracks[0].pan == 1.0);

    const CommandResult mute = exec(editor, SetTrackMuteCommand{"t1", true});
    CHECK(editor.project().tracks[0].mute);
    CHECK(mute.affectedTracks == 1U);
    CHECK(mute.affectedNotes == 0U);
    exec(editor, SetTrackMuteCommand{"t1", false});
    CHECK(!editor.project().tracks[0].mute);

    const CommandResult solo = exec(editor, SetTrackSoloCommand{"t1", true});
    CHECK(editor.project().tracks[0].solo);
    CHECK(solo.affectedTracks == 1U);
    // Mixer commands must not touch notes, clips or automation.
    CHECK(validateProject(editor.project()).empty());

    // Validation failures.
    expectRejected(editor, SetTrackGainCommand{"t1", std::numeric_limits<double>::quiet_NaN()});
    expectRejected(editor, SetTrackGainCommand{"t1", std::numeric_limits<double>::infinity()});
    expectRejected(editor, SetTrackGainCommand{"t1", -std::numeric_limits<double>::infinity()});
    expectRejected(editor, SetTrackPanCommand{"t1", -1.0001});
    expectRejected(editor, SetTrackPanCommand{"t1", 1.0001});
    expectRejected(editor, SetTrackPanCommand{"t1", std::numeric_limits<double>::quiet_NaN()});
    expectRejected(editor, SetTrackGainCommand{"t99", 0.5});
    expectRejected(editor, SetTrackPanCommand{"t99", 0.0});
    expectRejected(editor, SetTrackMuteCommand{"t99", true});
    expectRejected(editor, SetTrackSoloCommand{"t99", true});
}

TEST_CASE(commandsSetTrackInstrument) {
    Editor editor(makeProject());
    const CommandResult result =
        exec(editor, SetTrackInstrumentCommand{"t1", Instrument{"custom.pack", "pad"}});
    CHECK(editor.project().tracks[0].instrument == (Instrument{"custom.pack", "pad"}));
    CHECK(result.affectedTracks == 1U);
    CHECK(result.createdIds.empty());

    expectRejected(editor, SetTrackInstrumentCommand{"t1", Instrument{"", "default"}});
    expectRejected(editor, SetTrackInstrumentCommand{"t1", Instrument{"builtin.synth", ""}});
    expectRejected(editor, SetTrackInstrumentCommand{"t1", Instrument{"", ""}});
    expectRejected(editor, SetTrackInstrumentCommand{"t99", Instrument{"custom.pack", "pad"}});
}

TEST_CASE(commandsAddAutomationPointsCreatesLane) {
    Editor editor(makeRichProject());
    // t1 currently has only the gain lane (a8); pan is created and gets the next 'a' ID.
    AddAutomationPointsCommand command{"t1", "pan", {{300, 0.25}, {0, -0.5}, {100, 1.0}}};
    const CommandResult result = exec(editor, command);

    CHECK(result.affectedAutomationLanes == 1U);
    CHECK(result.affectedAutomationPoints == 3U);
    CHECK((result.createdIds == std::vector<std::string>{"a10"}));
    CHECK(result.affectedTracks == 0U);
    CHECK(editor.project().nextId == 11U);
    const Track& track = editor.project().tracks[0];
    // Lanes sorted by parameter: gain ("g") before pan ("p").
    CHECK(track.automation.size() == 2U);
    CHECK(track.automation[0].parameter == "gain");
    CHECK(track.automation[1].parameter == "pan");
    CHECK(track.automation[1].id == "a10");
    CHECK((track.automation[1].points ==
           std::vector<AutomationPoint>{{0, -0.5}, {100, 1.0}, {300, 0.25}}));
    CHECK(validateProject(editor.project()).empty());

    // Empty point list still creates the lane, with zero points written.
    AddAutomationPointsCommand empty{"t9", "gain", {}};
    const CommandResult emptyResult = exec(editor, empty);
    CHECK(emptyResult.affectedAutomationLanes == 1U);
    CHECK(emptyResult.affectedAutomationPoints == 0U);
    CHECK((emptyResult.createdIds == std::vector<std::string>{"a11"}));
    const AutomationLane* lane = findLane(editor.project().tracks[1], "gain");
    CHECK(lane != nullptr);
    CHECK(lane->points.empty());
    CHECK(validateProject(editor.project()).empty());
}

TEST_CASE(commandsAddAutomationPointsUpsertAndCanonicalOrder) {
    Editor editor(makeRichProject());
    // Existing gain lane a8 has points {0:1.0, 100:0.5}. Later writes at the same tick win,
    // and the lane is not recreated (no lane count, no createdIds).
    AddAutomationPointsCommand command{"t1", "gain", {{100, 0.75}, {50, 0.25}, {50, 0.3}}};
    const CommandResult result = exec(editor, command);

    CHECK(result.affectedAutomationLanes == 0U);
    CHECK(result.affectedAutomationPoints == 2U);  // ticks 50 and 100: unique ticks written
    CHECK(result.createdIds.empty());
    const AutomationLane* lane = findLane(editor.project().tracks[0], "gain");
    CHECK(lane->id == "a8");
    CHECK((lane->points == std::vector<AutomationPoint>{{0, 1.0}, {50, 0.3}, {100, 0.75}}));
    CHECK(validateProject(editor.project()).empty());

    // Set point on missing pan lane creates the lane, then overwrites in place.
    const CommandResult set = exec(editor, SetAutomationPointCommand{"t1", "pan", 480, 0.5});
    CHECK(set.affectedAutomationLanes == 1U);
    CHECK(set.affectedAutomationPoints == 1U);
    CHECK((set.createdIds == std::vector<std::string>{"a10"}));
    CHECK((findLane(editor.project().tracks[0], "pan")->points ==
           std::vector<AutomationPoint>{{480, 0.5}}));

    const CommandResult overwrite = exec(editor, SetAutomationPointCommand{"t1", "pan", 480, -0.25});
    CHECK(overwrite.affectedAutomationLanes == 0U);
    CHECK(overwrite.affectedAutomationPoints == 1U);
    CHECK(overwrite.createdIds.empty());
    CHECK((findLane(editor.project().tracks[0], "pan")->points ==
           std::vector<AutomationPoint>{{480, -0.25}}));
    CHECK(validateProject(editor.project()).empty());
}

TEST_CASE(commandsAutomationRejectsInvalid) {
    Editor editor(makeRichProject());
    // Parameter must be gain or pan.
    expectRejected(editor, AddAutomationPointsCommand{"t1", "volume", {{0, 1.0}}});
    expectRejected(editor, AddAutomationPointsCommand{"t1", "", {{0, 1.0}}});
    expectRejected(editor, SetAutomationPointCommand{"t1", "volume", 0, 1.0});
    expectRejected(editor, RemoveAutomationPointsCommand{"t1", "volume", {0}});
    expectRejected(editor, RemoveAutomationLaneCommand{"t1", "volume"});

    // Unknown track fails even when arguments would otherwise be valid.
    expectRejected(editor, AddAutomationPointsCommand{"t99", "gain", {{0, 1.0}}});
    expectRejected(editor, SetAutomationPointCommand{"t99", "gain", 0, 1.0});
    expectRejected(editor, RemoveAutomationPointsCommand{"t99", "gain", {0}});
    expectRejected(editor, RemoveAutomationLaneCommand{"t99", "gain"});

    // Tick bounds and non-finite values fail, and a single bad point rejects the batch of
    // points atomically (no lane created, no point written, nextId unchanged).
    expectRejected(editor, AddAutomationPointsCommand{"t1", "pan", {{-1, 1.0}}});
    expectRejected(editor, AddAutomationPointsCommand{"t1", "pan", {{kMaxTick + 1, 1.0}}});
    expectRejected(editor, AddAutomationPointsCommand{
                             "t1", "pan", {{0, 1.0}, {-1, 1.0}}});
    expectRejected(editor, SetAutomationPointCommand{"t1", "pan", -1, 1.0});
    expectRejected(editor, SetAutomationPointCommand{"t1", "pan", kMaxTick + 1, 1.0});

    expectRejected(editor, AddAutomationPointsCommand{
                             "t1", "pan", {{0, std::numeric_limits<double>::quiet_NaN()}}});
    expectRejected(editor, AddAutomationPointsCommand{
                             "t1", "pan", {{0, std::numeric_limits<double>::infinity()}}});
    expectRejected(editor, AddAutomationPointsCommand{
                             "t1", "pan", {{0, -std::numeric_limits<double>::infinity()}}});
    expectRejected(editor, SetAutomationPointCommand{"t1", "pan", 0,
                                                     std::numeric_limits<double>::quiet_NaN()});
    expectRejected(editor, SetAutomationPointCommand{"t1", "gain", 200,
                                                     std::numeric_limits<double>::infinity()});

    // Value bounds: any finite value is accepted, including at tick 0 and tick kMaxTick.
    CHECK(editor.project().tracks[0].automation.size() == 1U);
    CHECK(editor.project().nextId == 10U);
    const CommandResult edge =
        exec(editor, SetAutomationPointCommand{"t1", "pan", kMaxTick, 1e9});
    CHECK(edge.createdIds == (std::vector<std::string>{"a10"}));
    CHECK(validateProject(editor.project()).empty());
}

TEST_CASE(commandsRemoveAutomationPoints) {
    Editor editor(makeRichProject());
    // Lane must exist.
    expectRejected(editor, RemoveAutomationPointsCommand{"t1", "pan", {0}});
    // Every tick must exist; one missing tick rejects the whole command.
    expectRejected(editor, RemoveAutomationPointsCommand{"t1", "gain", {0, 999}});
    expectRejected(editor, RemoveAutomationPointsCommand{"t1", "gain", {999}});
    expectRejected(editor, RemoveAutomationPointsCommand{"t1", "gain", {-1}});
    CHECK(findLane(editor.project().tracks[0], "gain")->points.size() == 2U);

    // Duplicate ticks count once and remove once (like duplicate IDs in set A).
    const CommandResult result = exec(editor, RemoveAutomationPointsCommand{"t1", "gain", {0, 0}});
    CHECK(result.affectedAutomationPoints == 1U);
    CHECK(result.affectedAutomationLanes == 0U);
    CHECK(result.createdIds.empty());
    const AutomationLane* lane = findLane(editor.project().tracks[0], "gain");
    CHECK(lane != nullptr);  // removing all points keeps the lane itself
    CHECK((lane->points == std::vector<AutomationPoint>{{100, 0.5}}));
    CHECK(validateProject(editor.project()).empty());

    // The lane remains; the already removed tick fails on a second attempt.
    expectRejected(editor, RemoveAutomationPointsCommand{"t1", "gain", {0}});
    const CommandResult last = exec(editor, RemoveAutomationPointsCommand{"t1", "gain", {100}});
    CHECK(last.affectedAutomationPoints == 1U);
    CHECK(findLane(editor.project().tracks[0], "gain")->points.empty());
    CHECK(validateProject(editor.project()).empty());
}

TEST_CASE(commandsRemoveAutomationLaneCascades) {
    Editor editor(makeRichProject());
    // Lane absent for pan; unknown parameter is rejected before looking up a lane.
    expectRejected(editor, RemoveAutomationLaneCommand{"t1", "pan"});
    expectRejected(editor, RemoveAutomationLaneCommand{"t9", "gain"});
    expectRejected(editor, RemoveAutomationLaneCommand{"t1", "volume"});

    const CommandResult result = exec(editor, RemoveAutomationLaneCommand{"t1", "gain"});
    CHECK(result.affectedAutomationLanes == 1U);
    CHECK(result.affectedAutomationPoints == 2U);  // cascade counts the lane's points
    CHECK(result.createdIds.empty());
    CHECK(result.affectedTracks == 0U);
    CHECK(editor.project().tracks[0].automation.empty());
    CHECK(validateProject(editor.project()).empty());

    // The lane is gone: later commands that need it fail.
    expectRejected(editor, RemoveAutomationLaneCommand{"t1", "gain"});
    expectRejected(editor, RemoveAutomationPointsCommand{"t1", "gain", {0}});

    // A fresh add recreates the lane with a new ID (deleted IDs are never reused).
    const CommandResult recreated = exec(editor, SetAutomationPointCommand{"t1", "gain", 10, 0.5});
    CHECK(recreated.createdIds == (std::vector<std::string>{"a10"}));
    CHECK(findLane(editor.project().tracks[0], "gain")->id == "a10");
}

TEST_CASE(commandsBatchBAccumulatesAndRollsBack) {
    Editor editor(makeRichProject());
    const Project before = editor.project();
    const std::vector<EditCommand> commands{
        AddClipCommand{"t1", 2000, 100},
        SetTrackGainCommand{"t1", 0.5},
        SetTrackSoloCommand{"t1", true},
        SetTrackInstrumentCommand{"t1", Instrument{"custom.pack", "lead"}},
        AddAutomationPointsCommand{"t1", "pan", {{0, 0.1}, {50, 0.2}}},
        RemoveClipCommand{"c6"},
        RemoveAutomationPointsCommand{"t1", "gain", {0}},
    };
    const CommandResult result = editor.executeBatch(commands, editor.version());
    CHECK(result.affectedTracks == 3U);
    CHECK(result.affectedClips == 2U);  // one added, one removed
    CHECK(result.affectedNotes == 1U);  // n7 went with c6
    CHECK(result.affectedAutomationLanes == 1U);
    CHECK(result.affectedAutomationPoints == 3U);
    CHECK(result.createdIds == (std::vector<std::string>{"c10", "a11"}));
    CHECK(editor.version() == 1U);
    CHECK(validateProject(editor.project()).empty());

    // A failure in the middle of a batch discards earlier mutations and allocations
    // (including newly created automation lanes).
    Editor failing(makeRichProject());
    const std::vector<EditCommand> badBatch{
        SetTrackGainCommand{"t1", 0.3},
        AddAutomationPointsCommand{"t1", "pan", {{0, 0.5}}},
        ResizeClipCommand{"c2", -1},
    };
    CHECK(throwsCommandError([&] { failing.executeBatch(badBatch, failing.version()); }));
    CHECK(failing.project() == before);
    CHECK(failing.version() == 0U);
    CHECK(!failing.canUndo());
    CHECK(!failing.canRedo());
}

TEST_CASE(commandsUndoRedoEachBCommand) {
    {
        Editor editor(makeProject());
        expectUndoRedo(editor, AddClipCommand{"t1", 2000, 480});
    }
    {
        Editor editor(makeRichProject());
        expectUndoRedo(editor, RemoveClipCommand{"c2"});
    }
    {
        Editor editor(makeRichProject());
        expectUndoRedo(editor, MoveClipCommand{"c2", 600});
    }
    {
        Editor editor(makeRichProject());
        expectUndoRedo(editor, ResizeClipCommand{"c2", 200});
    }
    {
        Editor editor(makeProject());
        expectUndoRedo(editor, SetTrackGainCommand{"t1", 0.5});
    }
    {
        Editor editor(makeProject());
        expectUndoRedo(editor, SetTrackPanCommand{"t1", 0.5});
    }
    {
        Editor editor(makeProject());
        expectUndoRedo(editor, SetTrackMuteCommand{"t1", true});
    }
    {
        Editor editor(makeProject());
        expectUndoRedo(editor, SetTrackSoloCommand{"t1", true});
    }
    {
        Editor editor(makeProject());
        expectUndoRedo(editor, SetTrackInstrumentCommand{"t1", Instrument{"custom.pack", "pad"}});
    }
    {
        // Creates a lane: undo keeps nextId at its high-water mark; redo restores the lane.
        Editor editor(makeRichProject());
        expectUndoRedo(editor, AddAutomationPointsCommand{"t1", "pan", {{50, 0.5}}});
    }
    {
        Editor editor(makeRichProject());
        expectUndoRedo(editor, SetAutomationPointCommand{"t1", "gain", 100, 0.25});
    }
    {
        Editor editor(makeRichProject());
        expectUndoRedo(editor, RemoveAutomationPointsCommand{"t1", "gain", {100}});
    }
    {
        Editor editor(makeRichProject());
        expectUndoRedo(editor, RemoveAutomationLaneCommand{"t1", "gain"});
    }
}

TEST_CASE(commandsMoveClipRejectsPushingEventsOutOfRange) {
    Editor editor(makeProject());
    const CommandResult added = editor.executeBatch(
        std::vector<EditCommand>{AddNotesCommand{"c2", {NewNote{60, 100, std::nullopt, 50, 50}}}}, 0);
    CHECK(added.affectedNotes == 1U);
    const Project before = editor.project();
    const std::uint64_t version = editor.version();
    const bool canUndo = editor.canUndo();
    // Clip c2 is 25 ticks long with a note ending at relative tick 100; moving it so the
    // note's absolute end passes kMaxTick must fail (docs/data-models.md 8.4).
    CHECK(throwsCommandError([&] {
        editor.executeBatch(
            std::vector<EditCommand>{MoveClipCommand{"c2", kMaxTick - 25}}, version);
    }));
    CHECK(editor.project() == before);
    CHECK(editor.version() == version);
    CHECK(editor.canUndo() == canUndo);
    CHECK(validateProject(editor.project()).empty());
}
