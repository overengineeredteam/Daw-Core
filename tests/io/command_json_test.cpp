#include "test_framework.hpp"

#include "daw/core/commands.hpp"
#include "daw/core/document.hpp"
#include "daw/core/editor.hpp"
#include "daw/io/command_json.hpp"
#include "daw/io/project_json.hpp"
#include "daw/core/query.hpp"
#include "daw/io/query_json.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

using namespace daw::core;
using namespace daw::io;
using namespace daw::test;

namespace {

// Valid project: tempo/4-4 at tick 0, key 0/0; track t1 (channel 0) with clip c2
// (start 0, length 480), note n3 and CC event e4; nextId is 5.
Project makeProject() {
    Project project;
    project.tempoMap = {TempoEvent{0, 500000}};
    project.timeSignatures = {TimeSignatureEvent{0, 4, 4}};
    project.keySignatures = {KeySignatureEvent{0, 0, false}};
    Track track;
    track.id = allocateId(project, IdKind::Track);
    track.name = "Piano";
    Clip clip;
    clip.id = allocateId(project, IdKind::Clip);
    clip.startTick = 0;
    clip.lengthTicks = 480;
    clip.notes.push_back(Note{allocateId(project, IdKind::Note), 60, 100, 0, 0, 240});
    clip.controlEvents.push_back(
        ControlEvent{allocateId(project, IdKind::ControlEvent), 0, ControlEventType::ControlChange,
                     0, 7, 100, 0});
    track.clips.push_back(std::move(clip));
    project.tracks.push_back(std::move(track));
    return project;
}

std::string wrap(std::string_view commands, std::uint64_t baseVersion = 0,
                 std::string_view schema = "1") {
    return "{\"schema\":" + std::string(schema) + ",\"baseVersion\":" +
           std::to_string(baseVersion) + ",\"commands\":[" + std::string(commands) + "]}";
}

template <typename Fn>
bool throwsCommandJsonError(Fn&& fn) {
    try {
        fn();
    } catch (const CommandJsonError&) {
        return true;
    }
    return false;
}

// Runs a command file through Editor and returns the resulting project.
Project applyJson(const Project& project, std::string_view json) {
    Editor editor(project);
    const CommandBatch batch = CommandJson::parse(json);
    editor.executeBatch(batch.commands, batch.baseVersion);
    return editor.project();
}

// Same commands executed directly through the C++ API.
Project applyDirect(const Project& project, std::vector<EditCommand> commands) {
    Editor editor(project);
    editor.executeBatch(commands, 0);
    return editor.project();
}

void expectParseError(std::string_view json, const char* label) {
    const bool threw = throwsCommandJsonError([&] { (void)CommandJson::parse(json); });
    if (!threw) throw Failure(std::string("expected CommandJsonError for: ") + label);
}

}  // namespace

TEST_CASE(commandJsonParsesAllThirtyOneOps) {
    const std::string commands = R"(
        {"op":"add_track","args":{"name":"Lead","channel":2,"gain":0.5,"pan":-0.25,"mute":true,"solo":false,"instrument":{"id":"builtin.synth","preset":"lead"}}},
        {"op":"remove_track","args":{"trackId":"t1"}},
        {"op":"set_track_name","args":{"trackId":"t1","name":"Renamed"}},
        {"op":"set_track_channel","args":{"trackId":"t1","channel":3}},
        {"op":"set_track_instrument","args":{"trackId":"t1","instrument":{"id":"x","preset":"y"}}},
        {"op":"set_track_gain","args":{"trackId":"t1","value":0.75}},
        {"op":"set_track_pan","args":{"trackId":"t1","value":0.5}},
        {"op":"set_track_mute","args":{"trackId":"t1","value":true}},
        {"op":"set_track_solo","args":{"trackId":"t1","value":true}},
        {"op":"add_clip","args":{"trackId":"t1","startTick":100,"lengthTicks":200}},
        {"op":"remove_clip","args":{"clipId":"c2"}},
        {"op":"move_clip","args":{"clipId":"c2","startTick":50}},
        {"op":"resize_clip","args":{"clipId":"c2","lengthTicks":300}},
        {"op":"add_notes","args":{"clipId":"c2","notes":[{"pitch":60,"velocity":100,"channel":1,"startTick":0,"durationTicks":10},{"pitch":61,"velocity":90,"startTick":5,"durationTicks":5}]}},
        {"op":"remove_notes","args":{"clipId":"c2","noteIds":["n3"]}},
        {"op":"move_notes","args":{"clipId":"c2","noteIds":["n3"],"deltaTicks":-5}},
        {"op":"set_note_velocity","args":{"clipId":"c2","noteIds":["n3"],"value":80}},
        {"op":"set_note_duration","args":{"clipId":"c2","noteIds":["n3"],"durationTicks":100}},
        {"op":"add_control_events","args":{"clipId":"c2","events":[{"tick":0,"type":"control_change","channel":0,"number":7,"value":100},{"tick":0,"type":"program_change","channel":0,"program":3},{"tick":0,"type":"pitch_bend","channel":0,"value":8192},{"tick":0,"type":"poly_pressure","channel":0,"number":60,"value":10},{"tick":0,"type":"channel_pressure","channel":0,"value":20}]}},
        {"op":"remove_control_events","args":{"clipId":"c2","eventIds":["e4"]}},
        {"op":"set_control_event","args":{"clipId":"c2","eventId":"e4","tick":10,"type":"pitch_bend","channel":1,"value":0}},
        {"op":"set_tempo","args":{"tick":0,"microsecondsPerQuarter":600000}},
        {"op":"remove_tempo","args":{"tick":960}},
        {"op":"set_time_signature","args":{"tick":0,"numerator":3,"denominator":4}},
        {"op":"remove_time_signature","args":{"tick":960}},
        {"op":"set_key_signature","args":{"tick":0,"sharpsFlats":-3,"minor":true}},
        {"op":"remove_key_signature","args":{"tick":0}},
        {"op":"add_automation_points","args":{"trackId":"t1","parameter":"gain","points":[{"tick":0,"value":1.0},{"tick":100,"value":0.5}]}},
        {"op":"set_automation_point","args":{"trackId":"t1","parameter":"pan","tick":0,"value":-0.5}},
        {"op":"remove_automation_points","args":{"trackId":"t1","parameter":"gain","ticks":[0]}},
        {"op":"remove_automation_lane","args":{"trackId":"t1","parameter":"pan"}}
    )";
    const CommandBatch batch = CommandJson::parse(wrap(commands));
    CHECK(batch.baseVersion == 0U);
    CHECK(batch.commands.size() == 31U);
}

TEST_CASE(commandJsonMapsAddTrackFieldsAndDefaults) {
    const Project base = makeProject();
    const std::string full = wrap(R"({"op":"add_track","args":{"name":"Lead","channel":2,
        "gain":0.5,"pan":-0.25,"mute":true,"solo":true,
        "instrument":{"id":"ext.sampler","preset":"lead"}}})");
    const Project withOptions = applyJson(base, full);
    const Track& created = withOptions.tracks.back();
    CHECK(withOptions.tracks.size() == 2U);
    CHECK(created.id == "t5");
    CHECK(created.name == "Lead");
    CHECK(created.channel == 2);
    CHECK(created.gain == 0.5);
    CHECK(created.pan == -0.25);
    CHECK(created.mute == true);
    CHECK(created.solo == true);
    CHECK(created.route == "master");
    CHECK(created.instrument == (Instrument{"ext.sampler", "lead"}));

    const Project minimal = applyJson(base, wrap(R"({"op":"add_track","args":{"name":"Min"}})"));
    const Track& plain = minimal.tracks.back();
    CHECK(plain.channel == 0);
    CHECK(plain.gain == 1.0);
    CHECK(plain.pan == 0.0);
    CHECK(plain.mute == false);
    CHECK(plain.solo == false);
    CHECK(plain.instrument == (Instrument{Instrument::kDefaultId, Instrument::kDefaultPreset}));
}

TEST_CASE(commandJsonMapsEditorialCommandsCorrectly) {
    const Project base = makeProject();
    const Project result = applyJson(base, wrap(R"(
        {"op":"set_track_name","args":{"trackId":"t1","name":"Keys"}},
        {"op":"set_track_channel","args":{"trackId":"t1","channel":4}},
        {"op":"set_track_gain","args":{"trackId":"t1","value":0.25}},
        {"op":"set_track_pan","args":{"trackId":"t1","value":1.0}},
        {"op":"set_track_mute","args":{"trackId":"t1","value":true}},
        {"op":"set_track_solo","args":{"trackId":"t1","value":false}},
        {"op":"set_track_instrument","args":{"trackId":"t1","instrument":{"id":"a","preset":"b"}}},
        {"op":"add_clip","args":{"trackId":"t1","startTick":960,"lengthTicks":480}},
        {"op":"add_notes","args":{"clipId":"c5","notes":[{"pitch":72,"velocity":64,"startTick":10,"durationTicks":20}]}}
    )"));
    const Track& track = result.tracks[0];
    CHECK(track.name == "Keys");
    CHECK(track.channel == 4);
    CHECK(track.gain == 0.25);
    CHECK(track.pan == 1.0);
    CHECK(track.mute == true);
    CHECK(track.solo == false);
    CHECK(track.instrument == (Instrument{"a", "b"}));
    CHECK(track.clips.size() == 2U);
    const Clip& added = track.clips[1];
    CHECK(added.id == "c5");
    CHECK(added.startTick == 960);
    CHECK(added.lengthTicks == 480);
    CHECK(added.notes.size() == 1U);
    // The omitted note channel falls back to the owning track's channel.
    CHECK(added.notes[0].channel == 4);
    CHECK(added.notes[0].id == "n6");

    const Project moved = applyJson(base, wrap(R"(
        {"op":"move_clip","args":{"clipId":"c2","startTick":100}},
        {"op":"resize_clip","args":{"clipId":"c2","lengthTicks":50}}
    )"));
    CHECK(moved.tracks[0].clips[0].startTick == 100);
    CHECK(moved.tracks[0].clips[0].lengthTicks == 50);

    const Project notes = applyJson(base, wrap(R"(
        {"op":"add_notes","args":{"clipId":"c2","notes":[{"pitch":62,"velocity":90,"startTick":100,"durationTicks":50}]}},
        {"op":"move_notes","args":{"clipId":"c2","noteIds":["n5"],"deltaTicks":10}},
        {"op":"set_note_velocity","args":{"clipId":"c2","noteIds":["n5"],"value":70}},
        {"op":"set_note_duration","args":{"clipId":"c2","noteIds":["n5"],"durationTicks":30}}
    )"));
    const Note& edited = notes.tracks[0].clips[0].notes[1];
    CHECK(edited.id == "n5");
    CHECK(edited.startTick == 110);
    CHECK(edited.velocity == 70);
    CHECK(edited.durationTicks == 30);

    const Project removed = applyJson(base, wrap(R"(
        {"op":"remove_notes","args":{"clipId":"c2","noteIds":["n3"]}},
        {"op":"remove_control_events","args":{"clipId":"c2","eventIds":["e4"]}}
    )"));
    CHECK(removed.tracks[0].clips[0].notes.empty());
    CHECK(removed.tracks[0].clips[0].controlEvents.empty());
}

TEST_CASE(commandJsonMapsControlEventCommands) {
    const Project base = makeProject();
    const Project added = applyJson(base, wrap(R"(
        {"op":"add_control_events","args":{"clipId":"c2","events":[
            {"tick":0,"type":"control_change","channel":0,"number":7,"value":100},
            {"tick":0,"type":"program_change","channel":0,"program":3},
            {"tick":0,"type":"pitch_bend","channel":0,"value":8192},
            {"tick":0,"type":"poly_pressure","channel":0,"number":60,"value":10},
            {"tick":0,"type":"channel_pressure","channel":0,"value":20}
        ]}}
    )"));
    const auto& events = added.tracks[0].clips[0].controlEvents;
    CHECK(events.size() == 6U);
    // Canonical order: the existing CC and the new CC share tick 0, then the other types
    // follow in type order (program_change, pitch_bend, poly_pressure, channel_pressure).
    CHECK(events[0].type == ControlEventType::ControlChange);
    CHECK(events[0].id == "e4");
    CHECK(events[1].type == ControlEventType::ControlChange);
    CHECK(events[1].number == 7);
    CHECK(events[1].value == 100);
    CHECK(events[2].type == ControlEventType::ProgramChange);
    CHECK(events[2].program == 3);
    CHECK(events[3].type == ControlEventType::PitchBend);
    CHECK(events[3].value == 8192);
    CHECK(events[4].type == ControlEventType::PolyPressure);
    CHECK(events[4].number == 60);
    CHECK(events[4].value == 10);
    CHECK(events[5].type == ControlEventType::ChannelPressure);
    CHECK(events[5].value == 20);

    const Project changed = applyJson(base, wrap(R"(
        {"op":"set_control_event","args":{"clipId":"c2","eventId":"e4","tick":10,"type":"pitch_bend","channel":1,"value":0}}
    )"));
    const ControlEvent& event = changed.tracks[0].clips[0].controlEvents[0];
    CHECK(event.id == "e4");
    CHECK(event.tick == 10);
    CHECK(event.type == ControlEventType::PitchBend);
    CHECK(event.channel == 1);
    CHECK(event.value == 0);
    // Fields belonging to the old type are cleared on a type change.
    CHECK(event.number == 0);
    CHECK(event.program == 0);

    const Project partial = applyJson(base, wrap(R"(
        {"op":"set_control_event","args":{"clipId":"c2","eventId":"e4","value":55}}
    )"));
    const ControlEvent& kept = partial.tracks[0].clips[0].controlEvents[0];
    CHECK(kept.type == ControlEventType::ControlChange);
    CHECK(kept.number == 7);
    CHECK(kept.value == 55);
}

TEST_CASE(commandJsonMapsTimelineCommands) {
    const Project base = makeProject();
    const Project result = applyJson(base, wrap(R"(
        {"op":"set_tempo","args":{"tick":960,"microsecondsPerQuarter":600000}},
        {"op":"set_time_signature","args":{"tick":1920,"numerator":3,"denominator":8}},
        {"op":"set_key_signature","args":{"tick":480,"sharpsFlats":-3,"minor":true}},
        {"op":"remove_key_signature","args":{"tick":0}}
    )"));
    CHECK((result.tempoMap == std::vector<TempoEvent>{{0, 500000}, {960, 600000}}));
    CHECK((result.timeSignatures ==
           std::vector<TimeSignatureEvent>{{0, 4, 4}, {1920, 3, 8}}));
    CHECK((result.keySignatures == std::vector<KeySignatureEvent>{{480, -3, true}}));

    const Project upserted = applyJson(base, wrap(R"(
        {"op":"set_tempo","args":{"tick":0,"microsecondsPerQuarter":600000}},
        {"op":"set_time_signature","args":{"tick":0,"numerator":3,"denominator":4}}
    )"));
    CHECK((upserted.tempoMap == std::vector<TempoEvent>{{0, 600000}}));
    CHECK((upserted.timeSignatures == std::vector<TimeSignatureEvent>{{0, 3, 4}}));
}

TEST_CASE(commandJsonMapsAutomationCommands) {
    const Project base = makeProject();
    const Project result = applyJson(base, wrap(R"(
        {"op":"add_automation_points","args":{"trackId":"t1","parameter":"gain","points":[{"tick":100,"value":0.5},{"tick":0,"value":1.0}]}},
        {"op":"set_automation_point","args":{"trackId":"t1","parameter":"pan","tick":0,"value":-1.0}},
        {"op":"remove_automation_points","args":{"trackId":"t1","parameter":"gain","ticks":[100]}}
    )"));
    const Track& track = result.tracks[0];
    CHECK(track.automation.size() == 2U);
    CHECK(track.automation[0].parameter == "gain");
    CHECK((track.automation[0].points == std::vector<AutomationPoint>{{0, 1.0}}));
    CHECK(track.automation[1].parameter == "pan");
    CHECK((track.automation[1].points == std::vector<AutomationPoint>{{0, -1.0}}));

    const Project laneRemoved = applyJson(base, wrap(R"(
        {"op":"add_automation_points","args":{"trackId":"t1","parameter":"gain","points":[{"tick":0,"value":1.0}]}},
        {"op":"remove_automation_lane","args":{"trackId":"t1","parameter":"gain"}}
    )"));
    CHECK(laneRemoved.tracks[0].automation.empty());
}

TEST_CASE(commandJsonRoundTripMatchesDirectExecution) {
    const Project base = makeProject();
    const std::string commands = R"(
        {"op":"add_track","args":{"name":"Lead","channel":2,"gain":0.5,"pan":-0.25,"mute":true,"solo":false,"instrument":{"id":"builtin.synth","preset":"lead"}}},
        {"op":"set_track_channel","args":{"trackId":"t1","channel":1}},
        {"op":"add_clip","args":{"trackId":"t5","startTick":100,"lengthTicks":1000}},
        {"op":"add_notes","args":{"clipId":"c6","notes":[{"pitch":72,"velocity":100,"startTick":0,"durationTicks":100},{"pitch":76,"velocity":80,"channel":3,"startTick":50,"durationTicks":50}]}},
        {"op":"add_control_events","args":{"clipId":"c6","events":[{"tick":0,"type":"program_change","channel":2,"program":5},{"tick":10,"type":"control_change","channel":2,"number":7,"value":90},{"tick":20,"type":"pitch_bend","channel":2,"value":16383}]}},
        {"op":"add_automation_points","args":{"trackId":"t5","parameter":"gain","points":[{"tick":0,"value":1.0},{"tick":500,"value":0.5}]}},
        {"op":"set_automation_point","args":{"trackId":"t1","parameter":"pan","tick":0,"value":0.25}},
        {"op":"set_tempo","args":{"tick":960,"microsecondsPerQuarter":600000}},
        {"op":"set_time_signature","args":{"tick":0,"numerator":6,"denominator":8}},
        {"op":"set_key_signature","args":{"tick":0,"sharpsFlats":2,"minor":false}}
    )";
    const std::vector<EditCommand> direct{
        AddTrackCommand{"Lead", 2, 0.5, -0.25, true, false, Instrument{"builtin.synth", "lead"}},
        SetTrackChannelCommand{"t1", 1},
        AddClipCommand{"t5", 100, 1000},
        AddNotesCommand{"c6",
                        {NewNote{72, 100, std::nullopt, 0, 100},
                         NewNote{76, 80, 3, 50, 50}}},
        AddControlEventsCommand{"c6",
                                {NewControlEvent{0, ControlEventType::ProgramChange, 2, std::nullopt,
                                                 std::nullopt, 5},
                                 NewControlEvent{10, ControlEventType::ControlChange, 2, 7, 90,
                                                 std::nullopt},
                                 NewControlEvent{20, ControlEventType::PitchBend, 2, std::nullopt,
                                                 16383, std::nullopt}}},
        AddAutomationPointsCommand{"t5", "gain", {{0, 1.0}, {500, 0.5}}},
        SetAutomationPointCommand{"t1", "pan", 0, 0.25},
        SetTempoCommand{960, 600000},
        SetTimeSignatureCommand{0, 6, 8},
        SetKeySignatureCommand{0, 2, false},
    };
    const Project viaJson = applyJson(base, wrap(commands));
    const Project viaCpp = applyDirect(base, direct);
    CHECK(viaJson == viaCpp);
    CHECK(ProjectJson::deserialize(ProjectJson::serialize(viaJson)) == viaCpp);
}

TEST_CASE(commandJsonParseRejectsBadEnvelope) {
    expectParseError("{ not json", "invalid JSON");
    expectParseError("[]", "root not object");
    expectParseError(R"({"baseVersion":0,"commands":[]})", "missing schema");
    expectParseError(R"({"schema":2,"baseVersion":0,"commands":[]})", "schema not 1");
    expectParseError(R"({"schema":0,"baseVersion":0,"commands":[]})", "schema zero");
    expectParseError(R"({"schema":"1","baseVersion":0,"commands":[]})", "schema string");
    expectParseError(R"({"schema":1.0,"baseVersion":0,"commands":[]})", "schema float");
    expectParseError(R"({"schema":1,"commands":[]})", "missing baseVersion");
    expectParseError(R"({"schema":1,"baseVersion":-1,"commands":[]})", "negative baseVersion");
    expectParseError(R"({"schema":1,"baseVersion":1.5,"commands":[]})", "float baseVersion");
    expectParseError(R"({"schema":1,"baseVersion":"0","commands":[]})", "string baseVersion");
    expectParseError(R"({"schema":1,"baseVersion":null,"commands":[]})", "null baseVersion");
    expectParseError(R"({"schema":1,"baseVersion":0})", "missing commands");
    expectParseError(R"({"schema":1,"baseVersion":0,"commands":{}})", "commands not array");
    expectParseError(wrap(R"("not an object")"), "command not object");
    expectParseError(wrap(R"({"args":{}})"), "missing op");
    expectParseError(wrap(R"({"op":5,"args":{}})"), "non-string op");
    expectParseError(wrap(R"({"op":"add_track"})"), "missing args");
    expectParseError(wrap(R"({"op":"add_track","args":[]})"), "args not object");
}

TEST_CASE(commandJsonParseRejectsUnknownOp) {
    expectParseError(wrap(R"({"op":"rename_track","args":{"trackId":"t1","name":"x"}})"),
                     "unknown op");
    expectParseError(wrap(R"({"op":"rename_track"})"), "unknown op without args");
    // TestCommand has no JSON op name; it must not leak into the schema.
    expectParseError(wrap(R"({"op":"test_command","args":{"name":"x"}})"), "test command op");
    expectParseError(wrap(R"({"op":"","args":{}})"), "empty op");
}

TEST_CASE(commandJsonParseRejectsMissingAndWrongTypedArgs) {
    // Missing required fields for representative ops.
    expectParseError(wrap(R"({"op":"add_track","args":{}})"), "add_track missing name");
    expectParseError(wrap(R"({"op":"remove_track","args":{}})"), "remove_track missing trackId");
    expectParseError(wrap(R"({"op":"set_track_name","args":{"trackId":"t1"}})"),
                     "set_track_name missing name");
    expectParseError(wrap(R"({"op":"set_track_channel","args":{"trackId":"t1"}})"),
                     "set_track_channel missing channel");
    expectParseError(wrap(R"({"op":"set_track_instrument","args":{"trackId":"t1"}})"),
                     "set_track_instrument missing instrument");
    expectParseError(wrap(R"({"op":"set_track_instrument","args":{"trackId":"t1","instrument":{"id":"x"}}})"),
                     "instrument missing preset");
    expectParseError(wrap(R"({"op":"set_track_gain","args":{"trackId":"t1"}})"),
                     "set_track_gain missing value");
    expectParseError(wrap(R"({"op":"set_track_pan","args":{"trackId":"t1"}})"),
                     "set_track_pan missing value");
    expectParseError(wrap(R"({"op":"set_track_mute","args":{"trackId":"t1"}})"),
                     "set_track_mute missing value");
    expectParseError(wrap(R"({"op":"set_track_solo","args":{"trackId":"t1"}})"),
                     "set_track_solo missing value");
    expectParseError(wrap(R"({"op":"add_clip","args":{"trackId":"t1","startTick":0}})"),
                     "add_clip missing lengthTicks");
    expectParseError(wrap(R"({"op":"remove_clip","args":{}})"), "remove_clip missing clipId");
    expectParseError(wrap(R"({"op":"move_clip","args":{"clipId":"c2"}})"),
                     "move_clip missing startTick");
    expectParseError(wrap(R"({"op":"resize_clip","args":{"clipId":"c2"}})"),
                     "resize_clip missing lengthTicks");
    expectParseError(wrap(R"({"op":"add_notes","args":{"clipId":"c2"}})"),
                     "add_notes missing notes");
    expectParseError(wrap(R"({"op":"add_notes","args":{"clipId":"c2","notes":[{"pitch":60,"velocity":100,"startTick":0}]}})"),
                     "note missing durationTicks");
    expectParseError(wrap(R"({"op":"remove_notes","args":{"noteIds":[]}})"),
                     "remove_notes missing clipId");
    expectParseError(wrap(R"({"op":"remove_notes","args":{"clipId":"c2"}})"),
                     "remove_notes missing noteIds");
    expectParseError(wrap(R"({"op":"move_notes","args":{"clipId":"c2","noteIds":[]}})"),
                     "move_notes missing deltaTicks");
    expectParseError(wrap(R"({"op":"set_note_velocity","args":{"clipId":"c2","noteIds":[]}})"),
                     "set_note_velocity missing value");
    expectParseError(wrap(R"({"op":"set_note_duration","args":{"clipId":"c2","noteIds":[]}})"),
                     "set_note_duration missing durationTicks");
    expectParseError(wrap(R"({"op":"add_control_events","args":{"clipId":"c2"}})"),
                     "add_control_events missing events");
    expectParseError(wrap(R"({"op":"add_control_events","args":{"clipId":"c2","events":[{"tick":0,"type":"control_change","channel":0,"number":7}]}})"),
                     "control_change missing value");
    expectParseError(wrap(R"({"op":"add_control_events","args":{"clipId":"c2","events":[{"tick":0,"type":"control_change","channel":0,"value":7}]}})"),
                     "control_change missing number");
    expectParseError(wrap(R"({"op":"add_control_events","args":{"clipId":"c2","events":[{"tick":0,"type":"program_change","channel":0}]}})"),
                     "program_change missing program");
    expectParseError(wrap(R"({"op":"add_control_events","args":{"clipId":"c2","events":[{"tick":0,"type":"pitch_bend","channel":0}]}})"),
                     "pitch_bend missing value");
    expectParseError(wrap(R"({"op":"add_control_events","args":{"clipId":"c2","events":[{"tick":0,"type":"channel_pressure","channel":0}]}})"),
                     "channel_pressure missing value");
    expectParseError(wrap(R"({"op":"add_control_events","args":{"clipId":"c2","events":[{"tick":0,"type":"poly_pressure","channel":0,"number":60}]}})"),
                     "poly_pressure missing value");
    expectParseError(wrap(R"({"op":"add_control_events","args":{"clipId":"c2","events":[{"tick":0,"type":"control_change","number":7,"value":1}]}})"),
                     "control event missing channel");
    expectParseError(wrap(R"({"op":"remove_control_events","args":{"clipId":"c2"}})"),
                     "remove_control_events missing eventIds");
    expectParseError(wrap(R"({"op":"set_control_event","args":{"clipId":"c2"}})"),
                     "set_control_event missing eventId");
    expectParseError(wrap(R"({"op":"set_tempo","args":{"tick":0}})"),
                     "set_tempo missing microsecondsPerQuarter");
    expectParseError(wrap(R"({"op":"remove_tempo","args":{}})"), "remove_tempo missing tick");
    expectParseError(wrap(R"({"op":"set_time_signature","args":{"tick":0,"numerator":4}})"),
                     "set_time_signature missing denominator");
    expectParseError(wrap(R"({"op":"remove_time_signature","args":{}})"),
                     "remove_time_signature missing tick");
    expectParseError(wrap(R"({"op":"set_key_signature","args":{"tick":0,"sharpsFlats":0}})"),
                     "set_key_signature missing minor");
    expectParseError(wrap(R"({"op":"remove_key_signature","args":{}})"),
                     "remove_key_signature missing tick");
    expectParseError(wrap(R"({"op":"add_automation_points","args":{"trackId":"t1","parameter":"gain"}})"),
                     "add_automation_points missing points");
    expectParseError(wrap(R"({"op":"add_automation_points","args":{"trackId":"t1","parameter":"gain","points":[{"tick":0}]}})"),
                     "automation point missing value");
    expectParseError(wrap(R"({"op":"set_automation_point","args":{"trackId":"t1","parameter":"gain","tick":0}})"),
                     "set_automation_point missing value");
    expectParseError(wrap(R"({"op":"remove_automation_points","args":{"trackId":"t1","parameter":"gain"}})"),
                     "remove_automation_points missing ticks");
    expectParseError(wrap(R"({"op":"remove_automation_lane","args":{"trackId":"t1"}})"),
                     "remove_automation_lane missing parameter");

    // Wrong JSON types.
    expectParseError(wrap(R"({"op":"add_track","args":{"name":5}})"), "name not string");
    expectParseError(wrap(R"({"op":"add_track","args":{"name":"x","channel":"0"}})"),
                     "channel not integer");
    expectParseError(wrap(R"({"op":"add_track","args":{"name":"x","channel":1.5}})"),
                     "channel float");
    expectParseError(wrap(R"({"op":"add_track","args":{"name":"x","gain":"1"}})"),
                     "gain not number");
    expectParseError(wrap(R"({"op":"add_track","args":{"name":"x","mute":1}})"),
                     "mute not boolean");
    expectParseError(wrap(R"({"op":"add_track","args":{"name":"x","instrument":"default"}})"),
                     "instrument not object");
    expectParseError(wrap(R"({"op":"set_track_mute","args":{"trackId":"t1","value":"true"}})"),
                     "mute value not boolean");
    expectParseError(wrap(R"({"op":"set_track_solo","args":{"trackId":"t1","value":0}})"),
                     "solo value not boolean");
    expectParseError(wrap(R"({"op":"remove_notes","args":{"clipId":"c2","noteIds":"n3"}})"),
                     "noteIds not array");
    expectParseError(wrap(R"({"op":"remove_notes","args":{"clipId":"c2","noteIds":[3]}})"),
                     "noteIds element not string");
    expectParseError(wrap(R"({"op":"remove_automation_points","args":{"trackId":"t1","parameter":"gain","ticks":["0"]}})"),
                     "ticks element not integer");
    expectParseError(wrap(R"({"op":"remove_automation_points","args":{"trackId":"t1","parameter":"gain","ticks":[0.5]}})"),
                     "ticks element float");
    expectParseError(wrap(R"({"op":"add_notes","args":{"clipId":"c2","notes":[5]}})"),
                     "note entry not object");

    // Invalid enum strings.
    expectParseError(wrap(R"({"op":"add_control_events","args":{"clipId":"c2","events":[{"tick":0,"type":"note_on","channel":0,"value":1}]}})"),
                     "unknown control event type string");
    expectParseError(wrap(R"({"op":"set_control_event","args":{"clipId":"c2","eventId":"e4","type":"bogus"}})"),
                     "unknown type in set_control_event");
}

TEST_CASE(commandJsonAcceptsUnknownParameterAndDefersToCore) {
    // "volume" is a known field type (string) but not an allowed lane parameter; the
    // parser maps it and core::apply rejects the batch.
    const Project base = makeProject();
    const std::string text = wrap(
        R"({"op":"add_automation_points","args":{"trackId":"t1","parameter":"volume","points":[{"tick":0,"value":1}]}})");
    const CommandBatch batch = CommandJson::parse(text);
    CHECK(batch.commands.size() == 1U);
    Editor editor(base);
    try {
        editor.executeBatch(batch.commands, 0);
        CHECK(false);
    } catch (const CommandError&) {
    }
    CHECK(editor.project() == base);
    CHECK(editor.version() == 0U);
}

TEST_CASE(commandJsonErrorsDoNotExecuteAnything) {
    // A file with a valid first command and an invalid second command must not parse,
    // so there is nothing to execute and the editor is never touched.
    const std::string mixed = wrap(R"(
        {"op":"add_track","args":{"name":"ShouldNotExist"}},
        {"op":"add_track","args":{}}
    )");
    Editor editor(makeProject());
    const Project before = editor.project();
    CHECK(throwsCommandJsonError([&] {
        const CommandBatch batch = CommandJson::parse(mixed);
        editor.executeBatch(batch.commands, batch.baseVersion);
    }));
    CHECK(editor.project() == before);
    CHECK(editor.version() == 0U);
}

TEST_CASE(commandJsonBaseVersionIsTransactionLevel) {
    const Project base = makeProject();
    const std::string text = wrap(R"({"op":"add_track","args":{"name":"One"}})", 0);
    Editor editor(base);
    const CommandBatch batch = CommandJson::parse(text);
    CHECK(batch.baseVersion == 0U);

    // Base version mismatch rejects the whole batch with no side effects.
    const Project before = editor.project();
    try {
        editor.executeBatch(batch.commands, 7);
        CHECK(false);
    } catch (const CommandError&) {
    }
    CHECK(editor.project() == before);
    CHECK(editor.version() == 0U);

    editor.executeBatch(batch.commands, batch.baseVersion);
    CHECK(editor.version() == 1U);
    CHECK(editor.project().tracks.size() == 2U);
}

TEST_CASE(queryJsonFormatsNotesAndControlsInExactOrder) {
    const auto notes = std::vector<Note>{
        Note{"n3", 60, 100, 0, 0, 240},
        Note{"n4", 64, 90, 1, 480, 120},
    };
    CHECK(QueryJson::notes(notes) ==
          R"([{"id":"n3","pitch":60,"velocity":100,"channel":0,"startTick":0,"durationTicks":240},)"
          R"({"id":"n4","pitch":64,"velocity":90,"channel":1,"startTick":480,"durationTicks":120}])");
    CHECK(QueryJson::notes({}) == "[]");

    const auto controls = std::vector<ControlEvent>{
        ControlEvent{"e4", 0, ControlEventType::ControlChange, 0, 7, 100, 0},
        ControlEvent{"e5", 0, ControlEventType::ProgramChange, 1, 0, 0, 3},
        ControlEvent{"e6", 10, ControlEventType::PitchBend, 2, 0, 8192, 0},
        ControlEvent{"e7", 10, ControlEventType::PolyPressure, 3, 60, 10, 0},
        ControlEvent{"e8", 20, ControlEventType::ChannelPressure, 4, 0, 20, 0},
    };
    CHECK(QueryJson::controlEvents(controls) ==
          R"([{"id":"e4","tick":0,"type":"control_change","channel":0,"number":7,"value":100},)"
          R"({"id":"e5","tick":0,"type":"program_change","channel":1,"program":3},)"
          R"({"id":"e6","tick":10,"type":"pitch_bend","channel":2,"value":8192},)"
          R"({"id":"e7","tick":10,"type":"poly_pressure","channel":3,"number":60,"value":10},)"
          R"({"id":"e8","tick":20,"type":"channel_pressure","channel":4,"value":20}])");
    CHECK(QueryJson::controlEvents({}) == "[]");
}

TEST_CASE(queryJsonShowLineAndStructuredResults) {
    const Project project = makeProject();
    const ProjectSummary summary = summarizeProject(project);
    CHECK(QueryJson::showLine(summary) == "ppq=960 tracks=1 clips=1 notes=1 controlEvents=1");
    CHECK(QueryJson::showLine(ProjectSummary{960, 0, 0, 0, 0}) ==
          "ppq=960 tracks=0 clips=0 notes=0 controlEvents=0");

    const auto track = findTrack(project, "t1");
    CHECK(track.has_value());
    CHECK(QueryJson::track(*track) ==
          R"({"id":"t1","name":"Piano","channel":0,"gain":1.0,"pan":0.0,"mute":false,"solo":false,"route":"master",)"
          R"("instrument":{"id":"builtin.synth","preset":"default"},"effects":[],)"
          R"("clips":[{"id":"c2","startTick":0,"lengthTicks":480,)"
          R"("notes":[{"id":"n3","pitch":60,"velocity":100,"channel":0,"startTick":0,"durationTicks":240}],)"
          R"("controlEvents":[{"id":"e4","tick":0,"type":"control_change","channel":0,"number":7,"value":100}],)"
          R"("kind":"midi","sourceId":"","sourceOffsetTicks":0,"gain":1.0,"fadeInTicks":0,"fadeOutTicks":0,"loopEnabled":false,"loopTicks":0}],)"
          R"("automation":[]})");

    const auto clip = findClip(project, "c2");
    CHECK(clip.has_value());
    CHECK(QueryJson::clip(*clip) ==
          R"({"id":"c2","startTick":0,"lengthTicks":480,)"
          R"("notes":[{"id":"n3","pitch":60,"velocity":100,"channel":0,"startTick":0,"durationTicks":240}],)"
          R"("controlEvents":[{"id":"e4","tick":0,"type":"control_change","channel":0,"number":7,"value":100}],)"
          R"("kind":"midi","sourceId":"","sourceOffsetTicks":0,"gain":1.0,"fadeInTicks":0,"fadeOutTicks":0,"loopEnabled":false,"loopTicks":0})");

    const TimelineView timeline = timelineOf(project);
    CHECK(QueryJson::timeline(timeline) ==
          R"({"tempoMap":[{"tick":0,"microsecondsPerQuarter":500000}],)"
          R"("timeSignatures":[{"tick":0,"numerator":4,"denominator":4}],)"
          R"("keySignatures":[{"tick":0,"sharpsFlats":0,"minor":false}]})");
}

TEST_CASE(commandJsonIgnoresUnknownArgsFields) {
    const std::string json =
        R"({"schema":1,"baseVersion":0,"commands":[{"op":"set_track_name",)"
        R"("args":{"trackId":"t1","name":"Renamed","futureField":42}}]})";
    const CommandBatch batch = CommandJson::parse(json);
    CHECK(batch.commands.size() == 1U);
    Editor editor(makeProject());
    editor.executeBatch(batch.commands, batch.baseVersion);
    CHECK(editor.project().tracks[0].name == "Renamed");
}

namespace {

// Same project as makeProject() plus markers m5@0 "Intro" and m6@960 "Verse"; nextId 7.
Project makeMarkerJsonProject() {
    Project project = makeProject();
    project.markers = {Marker{"m5", 0, "Intro"}, Marker{"m6", 960, "Verse"}};
    project.nextId = 7;
    return project;
}

std::string commandJsonErrorMessage(std::string_view json) {
    try {
        (void)CommandJson::parse(json);
    } catch (const CommandJsonError& error) {
        return error.what();
    }
    return {};
}

// A command that parses fine but fails core validation rejects the batch with
// the core message and leaves the editor untouched.
void expectCoreRejects(const Project& base, std::string_view json, const std::string& expected) {
    const CommandBatch batch = CommandJson::parse(json);
    Editor editor(base);
    std::string message;
    try {
        editor.executeBatch(batch.commands, batch.baseVersion);
    } catch (const CommandError& error) {
        message = error.what();
    }
    CHECK(message == expected);
    CHECK(editor.project() == base);
    CHECK(editor.version() == 0U);
    CHECK(!editor.canUndo());
}

}  // namespace

TEST_CASE(commandJsonMapsMarkerCommands) {
    const Project base = makeMarkerJsonProject();
    const CommandBatch addBatch =
        CommandJson::parse(wrap(R"({"op":"add_marker","args":{"tick":240,"name":"A"}})"));
    Editor addEditor(base);
    const CommandResult added = addEditor.executeBatch(addBatch.commands, addBatch.baseVersion);
    CHECK(added.createdIds == std::vector<std::string>{"m7"});
    CHECK(added.affectedMarkers == 1U);
    CHECK(addEditor.project() == applyDirect(base, {AddMarkerCommand{240, "A"}}));
    CHECK(addEditor.project().markers ==
          (std::vector<Marker>{Marker{"m5", 0, "Intro"}, Marker{"m7", 240, "A"},
                               Marker{"m6", 960, "Verse"}}));
    CHECK(addEditor.project().nextId == 8U);

    CHECK(applyJson(base, wrap(R"({"op":"remove_marker","args":{"markerId":"m5"}})")) ==
          applyDirect(base, {RemoveMarkerCommand{"m5"}}));

    // set_marker updates only the fields that are present.
    CHECK(applyJson(base, wrap(R"({"op":"set_marker","args":{"markerId":"m6","tick":100}})")) ==
          applyDirect(base, {SetMarkerCommand{"m6", 100, std::nullopt}}));
    CHECK(applyJson(base, wrap(R"({"op":"set_marker","args":{"markerId":"m6","name":"Hook"}})")) ==
          applyDirect(base, {SetMarkerCommand{"m6", std::nullopt, std::string("Hook")}}));
    CHECK(applyJson(base, wrap(
              R"({"op":"set_marker","args":{"markerId":"m6","tick":1920,"name":"End"}})")) ==
          applyDirect(base, {SetMarkerCommand{"m6", 1920, std::string("End")}}));
    CHECK(applyJson(base, wrap(R"({"op":"set_marker","args":{"markerId":"m6"}})")) == base);

    // Both fields omitted succeeds, leaves content unchanged and still counts once.
    Editor noFieldEditor(base);
    const CommandBatch noField =
        CommandJson::parse(wrap(R"({"op":"set_marker","args":{"markerId":"m6"}})"));
    const CommandResult noFieldResult =
        noFieldEditor.executeBatch(noField.commands, noField.baseVersion);
    CHECK(noFieldResult.affectedMarkers == 1U);
    CHECK(noFieldResult.createdIds.empty());
    CHECK(noFieldEditor.project() == base);
    CHECK(noFieldEditor.version() == 1U);
}

TEST_CASE(commandJsonMarkerIgnoresUnknownArgsFields) {
    const Project base = makeMarkerJsonProject();
    const Project result = applyJson(base, wrap(R"(
        {"op":"add_marker","args":{"tick":10,"name":"X","futureArg":42}},
        {"op":"set_marker","args":{"markerId":"m7","tick":20,"futureArg":true}}
    )"));
    CHECK(result ==
          applyDirect(base, {AddMarkerCommand{10, "X"}, SetMarkerCommand{"m7", 20, std::nullopt}}));
}

TEST_CASE(commandJsonMarkerParseErrors) {
    expectParseError(wrap(R"({"op":"add_marker","args":{"name":"A"}})"),
                     "add_marker missing tick");
    expectParseError(wrap(R"({"op":"add_marker","args":{"tick":0}})"),
                     "add_marker missing name");
    expectParseError(wrap(R"({"op":"add_marker","args":{"tick":"0","name":"A"}})"),
                     "add_marker tick not integer");
    expectParseError(wrap(R"({"op":"add_marker","args":{"tick":1.5,"name":"A"}})"),
                     "add_marker tick float");
    expectParseError(wrap(R"({"op":"add_marker","args":{"tick":0,"name":5}})"),
                     "add_marker name not string");
    expectParseError(wrap(R"({"op":"remove_marker","args":{}})"),
                     "remove_marker missing markerId");
    expectParseError(wrap(R"({"op":"remove_marker","args":{"markerId":5}})"),
                     "remove_marker markerId not string");
    expectParseError(wrap(R"({"op":"set_marker","args":{}})"), "set_marker missing markerId");
    expectParseError(wrap(R"({"op":"set_marker","args":{"markerId":5}})"),
                     "set_marker markerId not string");
    expectParseError(wrap(R"({"op":"set_marker","args":{"markerId":"m6","tick":"0"}})"),
                     "set_marker tick not integer");
    expectParseError(wrap(R"({"op":"set_marker","args":{"markerId":"m6","tick":1.5}})"),
                     "set_marker tick float");
    expectParseError(wrap(R"({"op":"set_marker","args":{"markerId":"m6","tick":null}})"),
                     "set_marker tick null");
    expectParseError(wrap(R"({"op":"set_marker","args":{"markerId":"m6","name":5}})"),
                     "set_marker name not string");
    expectParseError(wrap(R"({"op":"set_marker","args":{"markerId":"m6","name":null}})"),
                     "set_marker name null");
    expectParseError(wrap(R"({"op":"add_marker","args":[]})"), "add_marker args not object");

    CHECK(commandJsonErrorMessage(wrap(R"({"op":"add_marker","args":{"tick":0}})")) ==
          "Command JSON: commands[0].args.name is required");
    CHECK(commandJsonErrorMessage(wrap(R"({"op":"set_marker","args":{"markerId":"m6","tick":"0"}})")) ==
          "Command JSON: commands[0].args.tick must be an integer");
    CHECK(commandJsonErrorMessage(wrap(R"({"op":"remove_marker","args":{"markerId":5}})")) ==
          "Command JSON: commands[0].args.markerId must be a string");
}

TEST_CASE(commandJsonMarkerValuesAreValidatedByCore) {
    const Project base = makeMarkerJsonProject();
    expectCoreRejects(base, wrap(R"({"op":"add_marker","args":{"tick":-1,"name":"A"}})"),
                      "tick out of range 0..0x0FFFFFFF");
    expectCoreRejects(base, wrap(R"({"op":"add_marker","args":{"tick":0,"name":""}})"),
                      "name must not be empty");
    expectCoreRejects(base, wrap(R"({"op":"remove_marker","args":{"markerId":"m999"}})"),
                      "marker 'm999' does not exist");
    expectCoreRejects(base, wrap(R"({"op":"set_marker","args":{"markerId":"m999","name":"A"}})"),
                      "marker 'm999' does not exist");
    expectCoreRejects(base, wrap(R"({"op":"set_marker","args":{"markerId":"m6","tick":268435456}})"),
                      "tick out of range 0..0x0FFFFFFF");
    expectCoreRejects(base, wrap(R"({"op":"set_marker","args":{"markerId":"m6","name":""}})"),
                      "name must not be empty");
}

namespace {

// Clip c2 on t1 with unquantized notes n3@119 and n4@360; nextId 7.
Project makeQuantizeJsonProject() {
    Project project = makeProject();
    Clip& clip = project.tracks[0].clips[0];
    clip.notes = {Note{"n3", 60, 100, 0, 119, 60}, Note{"n4", 64, 90, 0, 360, 60}};
    return project;
}

}  // namespace

TEST_CASE(commandJsonMapsQuantizeNotesCommand) {
    const Project base = makeQuantizeJsonProject();

    // Without noteIds the whole clip is quantized, matching direct C++ execution.
    const Project all = applyJson(base, wrap(R"({"op":"quantize_notes","args":{
        "clipId":"c2","gridTicks":240}})", 0));
    CHECK(all == applyDirect(base, {QuantizeNotesCommand{"c2", 240, std::nullopt}}));
    CHECK(all.tracks[0].clips[0].notes ==
          (std::vector<Note>{
              Note{"n3", 60, 100, 0, 0, 60},
              Note{"n4", 64, 90, 0, 480, 60},
          }));

    // With noteIds only the listed note is quantized.
    const Project subset = applyJson(base, wrap(R"({"op":"quantize_notes","args":{
        "clipId":"c2","gridTicks":240,"noteIds":["n4"]}})", 0));
    CHECK(subset == applyDirect(
                         base, {QuantizeNotesCommand{
                                   "c2", 240, std::vector<std::string>{"n4"}}}));
    CHECK(subset.tracks[0].clips[0].notes ==
          (std::vector<Note>{
              Note{"n3", 60, 100, 0, 119, 60},
              Note{"n4", 64, 90, 0, 480, 60},
          }));

    // An empty noteIds array succeeds and counts nothing.
    Editor editor(base);
    const CommandBatch batch = CommandJson::parse(wrap(R"({"op":"quantize_notes","args":{
        "clipId":"c2","gridTicks":240,"noteIds":[]}})", 0));
    const CommandResult result = editor.executeBatch(batch.commands, batch.baseVersion);
    CHECK(result.affectedNotes == 0U);
    CHECK(result.createdIds.empty());
    CHECK(editor.project() == base);
    CHECK(editor.version() == 1U);

    // The affected count matches the direct C++ result.
    Editor jsonEditor(base);
    const CommandBatch countBatch = CommandJson::parse(wrap(R"({"op":"quantize_notes","args":{
        "clipId":"c2","gridTicks":240}})", 0));
    const CommandResult jsonResult =
        jsonEditor.executeBatch(countBatch.commands, countBatch.baseVersion);
    Editor directEditor(base);
    const CommandResult directResult =
        directEditor.executeBatch(std::vector<EditCommand>{QuantizeNotesCommand{"c2", 240, std::nullopt}}, 0);
    CHECK(jsonResult.affectedNotes == 2U);
    CHECK(jsonResult.affectedNotes == directResult.affectedNotes);
    CHECK(jsonResult.createdIds == directResult.createdIds);
    CHECK(jsonEditor.project() == directEditor.project());
}

TEST_CASE(commandJsonQuantizeNotesIgnoresUnknownArgsFields) {
    const Project base = makeQuantizeJsonProject();
    const Project result = applyJson(base, wrap(R"({"op":"quantize_notes","args":{
        "clipId":"c2","gridTicks":240,"futureArg":42,"another":{"nested":true}}})", 0));
    CHECK(result == applyDirect(base, {QuantizeNotesCommand{"c2", 240, std::nullopt}}));
}

TEST_CASE(commandJsonQuantizeNotesParseErrors) {
    expectParseError(wrap(R"({"op":"quantize_notes","args":{"gridTicks":240}})"),
                     "quantize_notes missing clipId");
    expectParseError(wrap(R"({"op":"quantize_notes","args":{"gridTicks":240,"clipId":5}})"),
                     "quantize_notes clipId not string");
    expectParseError(wrap(R"({"op":"quantize_notes","args":{"clipId":"c2"}})"),
                     "quantize_notes missing gridTicks");
    expectParseError(wrap(R"({"op":"quantize_notes","args":{"clipId":"c2","gridTicks":"240"}})"),
                     "quantize_notes gridTicks string");
    expectParseError(wrap(R"({"op":"quantize_notes","args":{"clipId":"c2","gridTicks":240.5}})"),
                     "quantize_notes gridTicks float");
    expectParseError(wrap(R"({"op":"quantize_notes","args":{"clipId":"c2","gridTicks":null}})"),
                     "quantize_notes gridTicks null");
    expectParseError(wrap(R"({"op":"quantize_notes","args":{"clipId":"c2","gridTicks":240,"noteIds":"n3"}})"),
                     "quantize_notes noteIds not array");
    expectParseError(wrap(R"({"op":"quantize_notes","args":{"clipId":"c2","gridTicks":240,"noteIds":["n3",5]}})"),
                     "quantize_notes noteIds item not string");
    expectParseError(wrap(R"({"op":"quantize_notes","args":{"clipId":"c2","gridTicks":240,"noteIds":null}})"),
                     "quantize_notes noteIds null");

    CHECK(commandJsonErrorMessage(wrap(R"({"op":"quantize_notes","args":{"clipId":"c2"}})")) ==
          "Command JSON: commands[0].args.gridTicks is required");
    CHECK(commandJsonErrorMessage(wrap(R"({"op":"quantize_notes","args":{"gridTicks":240}})")) ==
          "Command JSON: commands[0].args.clipId is required");
    CHECK(commandJsonErrorMessage(wrap(
              R"({"op":"quantize_notes","args":{"clipId":"c2","gridTicks":240,"noteIds":["n3",5]}})")) ==
          "Command JSON: commands[0].args.noteIds[1] must be a string");
    CHECK(commandJsonErrorMessage(wrap(
              R"({"op":"quantize_notes","args":{"clipId":"c2","gridTicks":"240"}})")) ==
          "Command JSON: commands[0].args.gridTicks must be an integer");
}

TEST_CASE(commandJsonQuantizeNotesValuesAreValidatedByCore) {
    const Project base = makeQuantizeJsonProject();
    expectCoreRejects(base, wrap(R"({"op":"quantize_notes","args":{"clipId":"c2","gridTicks":0}})"),
                      "gridTicks out of range 1..0x0FFFFFFF");
    expectCoreRejects(base, wrap(R"({"op":"quantize_notes","args":{"clipId":"c2","gridTicks":-1}})"),
                      "gridTicks out of range 1..0x0FFFFFFF");
    expectCoreRejects(base, wrap(R"({"op":"quantize_notes","args":{"clipId":"c2","gridTicks":268435456}})"),
                      "gridTicks out of range 1..0x0FFFFFFF");
    expectCoreRejects(base, wrap(R"({"op":"quantize_notes","args":{"clipId":"c999","gridTicks":240}})"),
                      "clip 'c999' does not exist");
    expectCoreRejects(base, wrap(R"({"op":"quantize_notes","args":{"clipId":"c2","gridTicks":240,"noteIds":["n999"]}})"),
                      "note 'n999' does not belong to clip 'c2'");

    // A clip starting at tick 100 with a note at relative 0 (absolute 100 -> 0 -> relative
    // -100) cannot be quantized.
    Project offset = base;
    offset.tracks[0].clips[0].startTick = 100;
    offset.tracks[0].clips[0].notes = {Note{"n3", 60, 100, 0, 0, 60}, Note{"n4", 64, 90, 0, 360, 60}};
    expectCoreRejects(offset, wrap(R"({"op":"quantize_notes","args":{"clipId":"c2","gridTicks":240}})"),
                      "note 'n3' would fall outside clip tick range after quantize");
}

namespace {

// Split/merge fixture: c2 (0..1920) with n3 (0..240), n4 (480..960), n5 (900..1380) and
// CC events e6@120, e7@960; nextId 8 so split allocates c8 and n9.
Project makeSplitMergeJsonProject() {
    Project project = makeProject();
    Clip& clip = project.tracks[0].clips[0];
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
    project.nextId = 8;
    return project;
}

}  // namespace

TEST_CASE(commandJsonMapsSplitClipCommand) {
    const Project base = makeSplitMergeJsonProject();
    const std::string json =
        wrap(R"({"op":"split_clip","args":{"clipId":"c2","tick":960}})");

    Editor jsonEditor(base);
    const CommandBatch batch = CommandJson::parse(json);
    const CommandResult jsonResult = jsonEditor.executeBatch(batch.commands, batch.baseVersion);
    Editor directEditor(base);
    const CommandResult directResult =
        directEditor.executeBatch(std::vector<EditCommand>{SplitClipCommand{"c2", 960}}, 0);
    CHECK(jsonResult.createdIds == (std::vector<std::string>{"c8", "n9"}));
    CHECK(jsonResult.createdIds == directResult.createdIds);
    CHECK(jsonResult.affectedClips == directResult.affectedClips);
    CHECK(jsonResult.affectedNotes == directResult.affectedNotes);
    CHECK(jsonResult.affectedControlEvents == directResult.affectedControlEvents);
    CHECK(jsonEditor.project() == directEditor.project());
    CHECK(jsonEditor.project().tracks[0].clips.size() == 2U);
    CHECK(jsonEditor.project().tracks[0].clips[1] ==
          (Clip{"c8", 960, 960,
                {Note{"n9", 64, 80, 2, 0, 420}},
                {ControlEvent{"e7", 0, ControlEventType::ControlChange, 0, 7, 64, 0}}}));
}

TEST_CASE(commandJsonMapsMergeClipsCommand) {
    const Project base = makeSplitMergeJsonProject();
    // Split first so c8 exists, then merge through JSON; the direct run uses the same two
    // commands.
    const std::string json = wrap(R"(
        {"op":"split_clip","args":{"clipId":"c2","tick":960}},
        {"op":"merge_clips","args":{"firstClipId":"c2","secondClipId":"c8"}}
    )");
    Editor jsonEditor(base);
    const CommandBatch batch = CommandJson::parse(json);
    const CommandResult jsonResult = jsonEditor.executeBatch(batch.commands, batch.baseVersion);
    Editor directEditor(base);
    const CommandResult directResult =
        directEditor.executeBatch(std::vector<EditCommand>{SplitClipCommand{"c2", 960},
                                                           MergeClipsCommand{"c2", "c8"}},
                                  0);
    CHECK(jsonResult.createdIds == directResult.createdIds);
    CHECK(jsonResult.affectedClips == 4U);
    CHECK(jsonResult.affectedNotes == 3U);
    CHECK(jsonResult.affectedControlEvents == 2U);
    CHECK(jsonResult.affectedClips == directResult.affectedClips);
    CHECK(jsonResult.affectedNotes == directResult.affectedNotes);
    CHECK(jsonResult.affectedControlEvents == directResult.affectedControlEvents);
    CHECK(jsonEditor.project() == directEditor.project());
    CHECK(jsonEditor.project().tracks[0].clips.size() == 1U);
    CHECK(jsonEditor.project().tracks[0].clips[0].lengthTicks == 1920);
}

TEST_CASE(commandJsonSplitMergeIgnoresUnknownArgsFields) {
    const Project base = makeSplitMergeJsonProject();
    const Project result = applyJson(base, wrap(R"(
        {"op":"split_clip","args":{"clipId":"c2","tick":960,"futureArg":42}},
        {"op":"merge_clips","args":{"firstClipId":"c2","secondClipId":"c8","futureArg":{"x":1}}}
    )"));
    CHECK(result ==
          applyDirect(base, {SplitClipCommand{"c2", 960}, MergeClipsCommand{"c2", "c8"}}));
}

TEST_CASE(commandJsonSplitMergeParseErrors) {
    expectParseError(wrap(R"({"op":"split_clip","args":{"tick":960}})"),
                     "split_clip missing clipId");
    expectParseError(wrap(R"({"op":"split_clip","args":{"clipId":5,"tick":960}})"),
                     "split_clip clipId not string");
    expectParseError(wrap(R"({"op":"split_clip","args":{"clipId":"c2"}})"),
                     "split_clip missing tick");
    expectParseError(wrap(R"({"op":"split_clip","args":{"clipId":"c2","tick":"960"}})"),
                     "split_clip tick string");
    expectParseError(wrap(R"({"op":"split_clip","args":{"clipId":"c2","tick":1.5}})"),
                     "split_clip tick float");
    expectParseError(wrap(R"({"op":"split_clip","args":{"clipId":"c2","tick":null}})"),
                     "split_clip tick null");
    expectParseError(wrap(R"({"op":"merge_clips","args":{"secondClipId":"c8"}})"),
                     "merge_clips missing firstClipId");
    expectParseError(wrap(R"({"op":"merge_clips","args":{"firstClipId":"c2"}})"),
                     "merge_clips missing secondClipId");
    expectParseError(wrap(R"({"op":"merge_clips","args":{"firstClipId":5,"secondClipId":"c8"}})"),
                     "merge_clips firstClipId not string");
    expectParseError(wrap(R"({"op":"merge_clips","args":{"firstClipId":"c2","secondClipId":5}})"),
                     "merge_clips secondClipId not string");

    CHECK(commandJsonErrorMessage(wrap(R"({"op":"split_clip","args":{"clipId":"c2"}})")) ==
          "Command JSON: commands[0].args.tick is required");
    CHECK(commandJsonErrorMessage(wrap(R"({"op":"split_clip","args":{"tick":960}})")) ==
          "Command JSON: commands[0].args.clipId is required");
    CHECK(commandJsonErrorMessage(wrap(R"({"op":"merge_clips","args":{"firstClipId":"c2"}})")) ==
          "Command JSON: commands[0].args.secondClipId is required");
    CHECK(commandJsonErrorMessage(wrap(R"({"op":"merge_clips","args":{"firstClipId":5,"secondClipId":"c8"}})")) ==
          "Command JSON: commands[0].args.firstClipId must be a string");
}

TEST_CASE(commandJsonSplitMergeValuesAreValidatedByCore) {
    const Project base = makeSplitMergeJsonProject();
    expectCoreRejects(base, wrap(R"({"op":"split_clip","args":{"clipId":"c999","tick":960}})"),
                      "clip 'c999' does not exist");
    expectCoreRejects(base, wrap(R"({"op":"split_clip","args":{"clipId":"c2","tick":-1}})"),
                      "tick out of range 0..0x0FFFFFFF");
    expectCoreRejects(base, wrap(R"({"op":"split_clip","args":{"clipId":"c2","tick":268435456}})"),
                      "tick out of range 0..0x0FFFFFFF");
    expectCoreRejects(base, wrap(R"({"op":"split_clip","args":{"clipId":"c2","tick":0}})"),
                      "split tick must be strictly inside clip 'c2'");
    expectCoreRejects(base, wrap(R"({"op":"split_clip","args":{"clipId":"c2","tick":1920}})"),
                      "split tick must be strictly inside clip 'c2'");
    expectCoreRejects(base, wrap(R"({"op":"merge_clips","args":{"firstClipId":"c2","secondClipId":"c999"}})"),
                      "clip 'c999' does not exist");
    expectCoreRejects(base, wrap(R"({"op":"merge_clips","args":{"firstClipId":"c2","secondClipId":"c2"}})"),
                      "clip 'c2' cannot be merged with itself");

    // c2 ends at 1920, so merging with a clip starting elsewhere fails the adjacency check.
    const std::string json = wrap(R"(
        {"op":"split_clip","args":{"clipId":"c2","tick":960}},
        {"op":"merge_clips","args":{"firstClipId":"c8","secondClipId":"c2"}}
    )");
    const CommandBatch batch = CommandJson::parse(json);
    Editor editor(base);
    std::string message;
    try {
        editor.executeBatch(batch.commands, batch.baseVersion);
    } catch (const CommandError& error) {
        message = error.what();
    }
    CHECK(message == "clip 'c2' must start at the end of clip 'c8'");
    CHECK(editor.project() == base);
    CHECK(editor.version() == 0U);
}

namespace {

// Marker/quantize/split/merge fixture: c2 (0..1000) on t1 with a note crossing the split
// at 500 and unquantized notes, plus markers m1@0 "A" and m2@960 "B"; nextId 7.
Project makeThirtySevenOpProject() {
    Project project = makeProject();
    project.markers = {Marker{"m1", 0, "A"}, Marker{"m2", 960, "B"}};
    project.nextId = 7;
    Clip& clip = project.tracks[0].clips[0];
    clip.lengthTicks = 1000;
    clip.notes = {
        Note{"n3", 60, 100, 0, 119, 60},
        Note{"n4", 64, 90, 0, 480, 60},
        Note{"n5", 67, 70, 0, 900, 200},
    };
    return project;
}

}  // namespace

TEST_CASE(commandJsonParsesAllThirtySevenOps) {
    const std::string commands = R"(
        {"op":"add_track","args":{"name":"Lead","channel":2,"gain":0.5,"pan":-0.25,"mute":true,"solo":false,"instrument":{"id":"builtin.synth","preset":"lead"}}},
        {"op":"remove_track","args":{"trackId":"t1"}},
        {"op":"set_track_name","args":{"trackId":"t1","name":"Renamed"}},
        {"op":"set_track_channel","args":{"trackId":"t1","channel":3}},
        {"op":"set_track_instrument","args":{"trackId":"t1","instrument":{"id":"x","preset":"y"}}},
        {"op":"set_track_gain","args":{"trackId":"t1","value":0.75}},
        {"op":"set_track_pan","args":{"trackId":"t1","value":0.5}},
        {"op":"set_track_mute","args":{"trackId":"t1","value":true}},
        {"op":"set_track_solo","args":{"trackId":"t1","value":true}},
        {"op":"add_clip","args":{"trackId":"t1","startTick":100,"lengthTicks":200}},
        {"op":"remove_clip","args":{"clipId":"c2"}},
        {"op":"move_clip","args":{"clipId":"c2","startTick":50}},
        {"op":"resize_clip","args":{"clipId":"c2","lengthTicks":300}},
        {"op":"add_notes","args":{"clipId":"c2","notes":[{"pitch":60,"velocity":100,"channel":1,"startTick":0,"durationTicks":10},{"pitch":61,"velocity":90,"startTick":5,"durationTicks":5}]}},
        {"op":"remove_notes","args":{"clipId":"c2","noteIds":["n3"]}},
        {"op":"move_notes","args":{"clipId":"c2","noteIds":["n3"],"deltaTicks":-5}},
        {"op":"set_note_velocity","args":{"clipId":"c2","noteIds":["n3"],"value":80}},
        {"op":"set_note_duration","args":{"clipId":"c2","noteIds":["n3"],"durationTicks":100}},
        {"op":"add_control_events","args":{"clipId":"c2","events":[{"tick":0,"type":"control_change","channel":0,"number":7,"value":100},{"tick":0,"type":"program_change","channel":0,"program":3},{"tick":0,"type":"pitch_bend","channel":0,"value":8192},{"tick":0,"type":"poly_pressure","channel":0,"number":60,"value":10},{"tick":0,"type":"channel_pressure","channel":0,"value":20}]}},
        {"op":"remove_control_events","args":{"clipId":"c2","eventIds":["e4"]}},
        {"op":"set_control_event","args":{"clipId":"c2","eventId":"e4","tick":10,"type":"pitch_bend","channel":1,"value":0}},
        {"op":"set_tempo","args":{"tick":0,"microsecondsPerQuarter":600000}},
        {"op":"remove_tempo","args":{"tick":960}},
        {"op":"set_time_signature","args":{"tick":0,"numerator":3,"denominator":4}},
        {"op":"remove_time_signature","args":{"tick":960}},
        {"op":"set_key_signature","args":{"tick":0,"sharpsFlats":-3,"minor":true}},
        {"op":"remove_key_signature","args":{"tick":0}},
        {"op":"add_automation_points","args":{"trackId":"t1","parameter":"gain","points":[{"tick":0,"value":1.0},{"tick":100,"value":0.5}]}},
        {"op":"set_automation_point","args":{"trackId":"t1","parameter":"pan","tick":0,"value":-0.5}},
        {"op":"remove_automation_points","args":{"trackId":"t1","parameter":"gain","ticks":[0]}},
        {"op":"remove_automation_lane","args":{"trackId":"t1","parameter":"pan"}},
        {"op":"add_marker","args":{"tick":0,"name":"A"}},
        {"op":"remove_marker","args":{"markerId":"m1"}},
        {"op":"set_marker","args":{"markerId":"m1","tick":10,"name":"B"}},
        {"op":"quantize_notes","args":{"clipId":"c2","gridTicks":240}},
        {"op":"split_clip","args":{"clipId":"c2","tick":100}},
        {"op":"merge_clips","args":{"firstClipId":"c2","secondClipId":"c7"}}
    )";
    const CommandBatch batch = CommandJson::parse(wrap(commands));
    CHECK(batch.baseVersion == 0U);
    CHECK(batch.commands.size() == 37U);
}

TEST_CASE(commandJsonNewOpsMixedExecutionMatchesDirect) {
    const Project base = makeThirtySevenOpProject();
    const std::string commands = R"(
        {"op":"add_marker","args":{"tick":240,"name":"C"}},
        {"op":"set_marker","args":{"markerId":"m1","tick":120,"name":"A2"}},
        {"op":"quantize_notes","args":{"clipId":"c2","gridTicks":240}},
        {"op":"split_clip","args":{"clipId":"c2","tick":500}},
        {"op":"merge_clips","args":{"firstClipId":"c2","secondClipId":"c8"}},
        {"op":"remove_marker","args":{"markerId":"m2"}}
    )";
    Editor jsonEditor(base);
    const CommandBatch batch = CommandJson::parse(wrap(commands));
    const CommandResult jsonResult = jsonEditor.executeBatch(batch.commands, batch.baseVersion);

    Editor directEditor(base);
    const CommandResult directResult = directEditor.executeBatch(
        std::vector<EditCommand>{
            AddMarkerCommand{240, "C"},
            SetMarkerCommand{"m1", 120, std::string("A2")},
            QuantizeNotesCommand{"c2", 240, std::nullopt},
            SplitClipCommand{"c2", 500},
            MergeClipsCommand{"c2", "c8"},
            RemoveMarkerCommand{"m2"},
        },
        0);

    // add_marker allocates m7; quantize touches 3 notes; split cuts n4 into a new right
    // half and allocates c8 then n9 (3 notes counted: truncated + both right notes); merge
    // moves the 2 right notes back; remove hits m2.
    CHECK(jsonResult.createdIds == (std::vector<std::string>{"m7", "c8", "n9"}));
    CHECK(jsonResult.createdIds == directResult.createdIds);
    CHECK(jsonResult.affectedMarkers == 3U);
    CHECK(jsonResult.affectedMarkers == directResult.affectedMarkers);
    CHECK(jsonResult.affectedNotes == 8U);
    CHECK(jsonResult.affectedNotes == directResult.affectedNotes);
    CHECK(jsonResult.affectedClips == 4U);
    CHECK(jsonResult.affectedClips == directResult.affectedClips);
    CHECK(jsonResult.affectedControlEvents == directResult.affectedControlEvents);
    CHECK(jsonEditor.project() == directEditor.project());
    CHECK(jsonEditor.project().markers ==
          (std::vector<Marker>{Marker{"m1", 120, "A2"}, Marker{"m7", 240, "C"}}));
    CHECK(jsonEditor.project().tracks[0].clips.size() == 1U);
    CHECK(jsonEditor.project().tracks[0].clips[0].lengthTicks == 1000U);
    CHECK(jsonEditor.project().nextId == 10U);
}

TEST_CASE(commandJsonNewOpsMissingFieldsAndWrongTypes) {
    // add_marker: name missing, tick not an integer.
    expectParseError(wrap(R"({"op":"add_marker","args":{"tick":0}})"),
                     "add_marker missing name");
    expectParseError(wrap(R"({"op":"add_marker","args":{"tick":"0","name":"A"}})"),
                     "add_marker tick not integer");
    // remove_marker: markerId missing, markerId not a string.
    expectParseError(wrap(R"({"op":"remove_marker","args":{}})"),
                     "remove_marker missing markerId");
    expectParseError(wrap(R"({"op":"remove_marker","args":{"markerId":5}})"),
                     "remove_marker markerId not string");
    // set_marker: markerId missing, tick not an integer.
    expectParseError(wrap(R"({"op":"set_marker","args":{}})"), "set_marker missing markerId");
    expectParseError(wrap(R"({"op":"set_marker","args":{"markerId":"m1","tick":"10"}})"),
                     "set_marker tick not integer");
    // quantize_notes: gridTicks missing, noteIds not an array.
    expectParseError(wrap(R"({"op":"quantize_notes","args":{"clipId":"c2"}})"),
                     "quantize_notes missing gridTicks");
    expectParseError(wrap(R"({"op":"quantize_notes","args":{"clipId":"c2","gridTicks":240,"noteIds":"n3"}})"),
                     "quantize_notes noteIds not array");
    // split_clip: tick missing, tick not an integer.
    expectParseError(wrap(R"({"op":"split_clip","args":{"clipId":"c2"}})"),
                     "split_clip missing tick");
    expectParseError(wrap(R"({"op":"split_clip","args":{"clipId":"c2","tick":"100"}})"),
                     "split_clip tick not integer");
    // merge_clips: secondClipId missing, secondClipId not a string.
    expectParseError(wrap(R"({"op":"merge_clips","args":{"firstClipId":"c2"}})"),
                     "merge_clips missing secondClipId");
    expectParseError(wrap(R"({"op":"merge_clips","args":{"firstClipId":"c2","secondClipId":5}})"),
                     "merge_clips secondClipId not string");
}

namespace {

// Audio JSON fixture: makeProject() (t1..c2..n3..e4, nextId 5) plus source s5
// ("kick.wav", 48000, 2, 4800) and nextId 7 (sequences 1..5 used, 6 free).
Project makeAudioJsonProject() {
    Project project = makeProject();
    project.audioSources = {AudioSource{"s5", "kick.wav", 48000, 2, 4800}};
    project.nextId = 7;
    return project;
}

// Audio clip c6 (480..960) on t1 referencing s5; c2 stays the midi clip.
Clip audioClipForJson() {
    Clip clip;
    clip.id = "c6";
    clip.startTick = 480;
    clip.lengthTicks = 480;
    clip.kind = ClipKind::Audio;
    clip.sourceId = "s5";
    clip.sourceOffsetTicks = 60;
    clip.gain = 0.75;
    return clip;
}

}  // namespace

TEST_CASE(commandJsonParsesAllFortyTwoOps) {
    const std::string commands = R"(
        {"op":"add_track","args":{"name":"Lead","channel":2,"gain":0.5,"pan":-0.25,"mute":true,"solo":false,"instrument":{"id":"builtin.synth","preset":"lead"}}},
        {"op":"remove_track","args":{"trackId":"t1"}},
        {"op":"set_track_name","args":{"trackId":"t1","name":"Renamed"}},
        {"op":"set_track_channel","args":{"trackId":"t1","channel":3}},
        {"op":"set_track_instrument","args":{"trackId":"t1","instrument":{"id":"x","preset":"y"}}},
        {"op":"set_track_gain","args":{"trackId":"t1","value":0.75}},
        {"op":"set_track_pan","args":{"trackId":"t1","value":0.5}},
        {"op":"set_track_mute","args":{"trackId":"t1","value":true}},
        {"op":"set_track_solo","args":{"trackId":"t1","value":true}},
        {"op":"add_clip","args":{"trackId":"t1","startTick":100,"lengthTicks":200}},
        {"op":"remove_clip","args":{"clipId":"c2"}},
        {"op":"move_clip","args":{"clipId":"c2","startTick":50}},
        {"op":"resize_clip","args":{"clipId":"c2","lengthTicks":300}},
        {"op":"add_notes","args":{"clipId":"c2","notes":[{"pitch":60,"velocity":100,"channel":1,"startTick":0,"durationTicks":10},{"pitch":61,"velocity":90,"startTick":5,"durationTicks":5}]}},
        {"op":"remove_notes","args":{"clipId":"c2","noteIds":["n3"]}},
        {"op":"move_notes","args":{"clipId":"c2","noteIds":["n3"],"deltaTicks":-5}},
        {"op":"set_note_velocity","args":{"clipId":"c2","noteIds":["n3"],"value":80}},
        {"op":"set_note_duration","args":{"clipId":"c2","noteIds":["n3"],"durationTicks":100}},
        {"op":"add_control_events","args":{"clipId":"c2","events":[{"tick":0,"type":"control_change","channel":0,"number":7,"value":100},{"tick":0,"type":"program_change","channel":0,"program":3},{"tick":0,"type":"pitch_bend","channel":0,"value":8192},{"tick":0,"type":"poly_pressure","channel":0,"number":60,"value":10},{"tick":0,"type":"channel_pressure","channel":0,"value":20}]}},
        {"op":"remove_control_events","args":{"clipId":"c2","eventIds":["e4"]}},
        {"op":"set_control_event","args":{"clipId":"c2","eventId":"e4","tick":10,"type":"pitch_bend","channel":1,"value":0}},
        {"op":"set_tempo","args":{"tick":0,"microsecondsPerQuarter":600000}},
        {"op":"remove_tempo","args":{"tick":960}},
        {"op":"set_time_signature","args":{"tick":0,"numerator":3,"denominator":4}},
        {"op":"remove_time_signature","args":{"tick":960}},
        {"op":"set_key_signature","args":{"tick":0,"sharpsFlats":-3,"minor":true}},
        {"op":"remove_key_signature","args":{"tick":0}},
        {"op":"add_automation_points","args":{"trackId":"t1","parameter":"gain","points":[{"tick":0,"value":1.0},{"tick":100,"value":0.5}]}},
        {"op":"set_automation_point","args":{"trackId":"t1","parameter":"pan","tick":0,"value":-0.5}},
        {"op":"remove_automation_points","args":{"trackId":"t1","parameter":"gain","ticks":[0]}},
        {"op":"remove_automation_lane","args":{"trackId":"t1","parameter":"pan"}},
        {"op":"add_marker","args":{"tick":0,"name":"A"}},
        {"op":"remove_marker","args":{"markerId":"m1"}},
        {"op":"set_marker","args":{"markerId":"m1","tick":10,"name":"B"}},
        {"op":"quantize_notes","args":{"clipId":"c2","gridTicks":240}},
        {"op":"split_clip","args":{"clipId":"c2","tick":100}},
        {"op":"merge_clips","args":{"firstClipId":"c2","secondClipId":"c7"}},
        {"op":"add_audio_source","args":{"path":"kick.wav","sampleRate":48000,"channels":2,"frameCount":4800}},
        {"op":"remove_audio_source","args":{"sourceId":"s5"}},
        {"op":"add_audio_clip","args":{"trackId":"t1","startTick":0,"lengthTicks":480,"sourceId":"s5","sourceOffsetTicks":0,"gain":1.0,"fadeInTicks":0,"fadeOutTicks":0,"loopEnabled":false,"loopTicks":0}},
        {"op":"set_audio_clip","args":{"clipId":"c2","sourceId":"s5","sourceOffsetTicks":0,"gain":1.0,"fadeInTicks":0,"fadeOutTicks":0}},
        {"op":"set_clip_loop","args":{"clipId":"c2","loopEnabled":true,"loopTicks":480}}
    )";
    const CommandBatch batch = CommandJson::parse(wrap(commands));
    CHECK(batch.baseVersion == 0U);
    CHECK(batch.commands.size() == 42U);
}

TEST_CASE(commandJsonMapsAudioCommandsLikeDirectExecution) {
    const Project base = makeAudioJsonProject();

    // add_audio_source: full args and defaults.
    const std::string addSource = wrap(
        R"({"op":"add_audio_source","args":{"path":"lead.wav","sampleRate":44100,"channels":2,"frameCount":1234}})");
    Editor addSourceEditor(base);
    const CommandBatch addSourceBatch = CommandJson::parse(addSource);
    const CommandResult addSourceResult =
        addSourceEditor.executeBatch(addSourceBatch.commands, addSourceBatch.baseVersion);
    Editor directAddSource(base);
    const CommandResult directAddSourceResult = directAddSource.executeBatch(
        std::vector<EditCommand>{AddAudioSourceCommand{"lead.wav", 44100, 2, 1234}}, 0);
    CHECK(addSourceResult.createdIds == (std::vector<std::string>{"s7"}));
    CHECK(addSourceResult.affectedAudioSources == 1U);
    CHECK(addSourceResult.createdIds == directAddSourceResult.createdIds);
    CHECK(addSourceResult.affectedAudioSources == directAddSourceResult.affectedAudioSources);
    CHECK(addSourceEditor.project() == directAddSource.project());
    CHECK((addSourceEditor.project().audioSources.back() ==
           AudioSource{"s7", "lead.wav", 44100, 2, 1234}));
    CHECK(addSourceEditor.project().nextId == 8U);
    // Optional defaults from the C++ struct match the JSON layer (fields are required in JSON).
    const AddAudioSourceCommand defaults;
    CHECK(defaults.sampleRate == 48000);
    CHECK(defaults.channels == 2);
    CHECK(defaults.frameCount == 0U);

    // remove_audio_source: unreferenced removal and reference failure.
    CHECK(applyJson(base, wrap(R"({"op":"remove_audio_source","args":{"sourceId":"s5"}})")) ==
          applyDirect(base, {RemoveAudioSourceCommand{"s5"}}));
    expectCoreRejects(base, wrap(R"({"op":"remove_audio_source","args":{"sourceId":"s9"}})"),
                      "audio source 's9' does not exist");

    // add_audio_clip: minimal (defaults) and full.
    const Project addedMinimal = applyJson(base, wrap(
        R"({"op":"add_audio_clip","args":{"trackId":"t1","startTick":0,"lengthTicks":480,"sourceId":"s5"}})"));
    const Project addedMinimalDirect =
        applyDirect(base, {AddAudioClipCommand{"t1", 0, 480, "s5"}});
    CHECK(addedMinimal == addedMinimalDirect);
    const Clip& minimalClip = addedMinimal.tracks[0].clips[1];
    CHECK(minimalClip.id == "c7");
    CHECK(minimalClip.kind == ClipKind::Audio);
    CHECK(minimalClip.sourceId == "s5");
    CHECK(minimalClip.sourceOffsetTicks == 0);
    CHECK(minimalClip.gain == 1.0);
    CHECK(minimalClip.fadeInTicks == 0);
    CHECK(minimalClip.fadeOutTicks == 0);
    CHECK(!minimalClip.loopEnabled);
    CHECK(minimalClip.loopTicks == 0);
    CHECK(minimalClip.notes.empty());
    CHECK(minimalClip.controlEvents.empty());

    const Project addedFull = applyJson(base, wrap(
        R"({"op":"add_audio_clip","args":{"trackId":"t1","startTick":960,"lengthTicks":480,"sourceId":"s5","sourceOffsetTicks":60,"gain":0.25,"fadeInTicks":30,"fadeOutTicks":40,"loopEnabled":true,"loopTicks":240,"futureArg":42}})"));
    const Project addedFullDirect = applyDirect(
        base, {AddAudioClipCommand{"t1", 960, 480, "s5", 60, 0.25, 30, 40, true, 240}});
    CHECK(addedFull == addedFullDirect);
    const Clip& fullClip = addedFull.tracks[0].clips[1];
    CHECK(fullClip.id == "c7");
    CHECK(fullClip.startTick == 960);
    CHECK(fullClip.sourceOffsetTicks == 60);
    CHECK(fullClip.gain == 0.25);
    CHECK(fullClip.fadeInTicks == 30);
    CHECK(fullClip.fadeOutTicks == 40);
    CHECK(fullClip.loopEnabled);
    CHECK(fullClip.loopTicks == 240);

    // set_audio_clip: only provided fields change, omitted fields are kept.
    Project audioBase = base;
    audioBase.tracks[0].clips.push_back(audioClipForJson());
    audioBase.nextId = 7;
    CHECK(validateProject(audioBase).empty());
    const Project setProject = applyJson(audioBase, wrap(
        R"({"op":"set_audio_clip","args":{"clipId":"c6","sourceOffsetTicks":120,"gain":0.5,"fadeInTicks":10,"fadeOutTicks":20}})"));
    const Project setProjectDirect = applyDirect(audioBase, {SetAudioClipCommand{
        "c6", std::nullopt, 120, 0.5, 10, 20}});
    CHECK(setProject == setProjectDirect);
    const Clip& setClip = setProject.tracks[0].clips[1];
    CHECK(setClip.id == "c6");
    CHECK(setClip.sourceId == "s5");
    CHECK(setClip.sourceOffsetTicks == 120);
    CHECK(setClip.gain == 0.5);
    CHECK(setClip.fadeInTicks == 10);
    CHECK(setClip.fadeOutTicks == 20);
    // Only sourceId.
    const Project setSource = applyJson(audioBase, wrap(
        R"({"op":"set_audio_clip","args":{"clipId":"c6","sourceId":"s5"}})"));
    CHECK(setSource == applyDirect(audioBase, {SetAudioClipCommand{"c6", std::string("s5"),
                                                                   std::nullopt, std::nullopt,
                                                                   std::nullopt, std::nullopt}}));
    const Clip& afterSource = setSource.tracks[0].clips[1];
    CHECK(afterSource.sourceId == "s5");
    CHECK(afterSource.sourceOffsetTicks == 60);
    CHECK(afterSource.gain == 0.75);
    // No fields: succeeds unchanged and counts once.
    Editor noFieldEditor(audioBase);
    const CommandBatch noFieldBatch =
        CommandJson::parse(wrap(R"({"op":"set_audio_clip","args":{"clipId":"c6"}})"));
    const CommandResult noFieldResult =
        noFieldEditor.executeBatch(noFieldBatch.commands, noFieldBatch.baseVersion);
    CHECK(noFieldResult.affectedClips == 1U);
    CHECK(noFieldEditor.project() == audioBase);
    CHECK(noFieldEditor.version() == 1U);
    expectCoreRejects(audioBase, wrap(R"({"op":"set_audio_clip","args":{"clipId":"c2","gain":0.5}})"),
                      "clip 'c2' is not an audio clip");
    expectCoreRejects(audioBase, wrap(R"({"op":"set_audio_clip","args":{"clipId":"c99","gain":0.5}})"),
                      "clip 'c99' does not exist");
    expectCoreRejects(audioBase,
                      wrap(R"({"op":"set_audio_clip","args":{"clipId":"c6","sourceId":"s9"}})"),
                      "audio clip source 's9' does not exist");
    expectCoreRejects(audioBase,
                      wrap(R"({"op":"set_audio_clip","args":{"clipId":"c6","gain":-1.0}})"),
                      "audio clip gain must not be negative");

    // set_clip_loop: works on midi and audio clips.
    CHECK(applyJson(base, wrap(R"({"op":"set_clip_loop","args":{"clipId":"c2","loopEnabled":true,"loopTicks":240}})")) ==
          applyDirect(base, {SetClipLoopCommand{"c2", true, 240}}));
    CHECK(applyJson(audioBase, wrap(R"({"op":"set_clip_loop","args":{"clipId":"c6","loopEnabled":true,"loopTicks":240}})")) ==
          applyDirect(audioBase, {SetClipLoopCommand{"c6", true, 240}}));
    CHECK(applyJson(audioBase, wrap(R"({"op":"set_clip_loop","args":{"clipId":"c6","loopEnabled":false,"loopTicks":0}})")) ==
          applyDirect(audioBase, {SetClipLoopCommand{"c6", false, 0}}));
    expectCoreRejects(base, wrap(R"({"op":"set_clip_loop","args":{"clipId":"c2","loopEnabled":true,"loopTicks":0}})"),
                      "clip loopTicks must be positive when loop is enabled");
    expectCoreRejects(base, wrap(R"({"op":"set_clip_loop","args":{"clipId":"c2","loopEnabled":false,"loopTicks":10}})"),
                      "clip loopTicks must be 0 when loop is disabled");
    expectCoreRejects(base, wrap(R"({"op":"set_clip_loop","args":{"clipId":"c2","loopEnabled":false,"loopTicks":268435456}})"),
                      "clip loopTicks out of range 0..0x0FFFFFFF");
    expectCoreRejects(base, wrap(R"({"op":"set_clip_loop","args":{"clipId":"c99","loopEnabled":false,"loopTicks":0}})"),
                      "clip 'c99' does not exist");

    // add_audio_clip validation is delegated to core with the same messages.
    expectCoreRejects(base, wrap(R"({"op":"add_audio_clip","args":{"trackId":"t1","startTick":0,"lengthTicks":480,"sourceId":"s9"}})"),
                      "audio clip source 's9' does not exist");
    expectCoreRejects(base, wrap(R"({"op":"add_audio_clip","args":{"trackId":"t1","startTick":-1,"lengthTicks":480,"sourceId":"s5"}})"),
                      "clip startTick must not be negative");
    expectCoreRejects(base, wrap(R"({"op":"add_audio_clip","args":{"trackId":"t1","startTick":10,"lengthTicks":268435456,"sourceId":"s5"}})"),
                      "clip startTick + lengthTicks exceeds 0x0FFFFFFF");
    expectCoreRejects(base, wrap(R"({"op":"add_audio_clip","args":{"trackId":"t9","startTick":0,"lengthTicks":480,"sourceId":"s5"}})"),
                      "track 't9' does not exist");
    expectCoreRejects(base, wrap(R"({"op":"add_audio_clip","args":{"trackId":"t1","startTick":0,"lengthTicks":480,"sourceId":"s5","gain":-0.1}})"),
                      "audio clip gain must not be negative");
    expectCoreRejects(base, wrap(R"({"op":"add_audio_clip","args":{"trackId":"t1","startTick":0,"lengthTicks":480,"sourceId":"s5","loopEnabled":true}})"),
                      "clip loopTicks must be positive when loop is enabled");
    expectCoreRejects(base, wrap(R"({"op":"add_audio_source","args":{"path":"","sampleRate":48000,"channels":2,"frameCount":0}})"),
                      "path must not be empty");
    expectCoreRejects(base, wrap(R"({"op":"add_audio_source","args":{"path":"a.wav","sampleRate":0,"channels":2,"frameCount":0}})"),
                      "sampleRate out of range 1..0x7FFFFFFF");
    expectCoreRejects(base, wrap(R"({"op":"add_audio_source","args":{"path":"a.wav","sampleRate":48000,"channels":1,"frameCount":0}})"),
                      "channels must be 2");
}

TEST_CASE(commandJsonAudioOpsMissingFieldsAndWrongTypes) {
    // add_audio_source: missing path / frameCount, negative frameCount, wrong types.
    expectParseError(wrap(R"({"op":"add_audio_source","args":{"sampleRate":48000,"channels":2,"frameCount":0}})"),
                     "add_audio_source missing path");
    expectParseError(wrap(R"({"op":"add_audio_source","args":{"path":"a.wav","sampleRate":48000,"channels":2}})"),
                     "add_audio_source missing frameCount");
    expectParseError(wrap(R"({"op":"add_audio_source","args":{"path":"a.wav","sampleRate":48000,"channels":2,"frameCount":-1}})"),
                     "add_audio_source negative frameCount");
    expectParseError(wrap(R"({"op":"add_audio_source","args":{"path":5,"sampleRate":48000,"channels":2,"frameCount":0}})"),
                     "add_audio_source path not string");
    expectParseError(wrap(R"({"op":"add_audio_source","args":{"path":"a.wav","sampleRate":"48000","channels":2,"frameCount":0}})"),
                     "add_audio_source sampleRate not integer");
    expectParseError(wrap(R"({"op":"add_audio_source","args":{"path":"a.wav","sampleRate":48000,"channels":2.5,"frameCount":0}})"),
                     "add_audio_source channels float");
    expectParseError(wrap(R"({"op":"add_audio_source","args":{"path":"a.wav","sampleRate":48000,"channels":2,"frameCount":1.5}})"),
                     "add_audio_source frameCount float");
    expectParseError(wrap(R"({"op":"add_audio_source","args":{"path":"a.wav","sampleRate":48000,"channels":2,"frameCount":"0"}})"),
                     "add_audio_source frameCount string");

    // remove_audio_source: missing sourceId, wrong type.
    expectParseError(wrap(R"({"op":"remove_audio_source","args":{}})"),
                     "remove_audio_source missing sourceId");
    expectParseError(wrap(R"({"op":"remove_audio_source","args":{"sourceId":5}})"),
                     "remove_audio_source sourceId not string");

    // add_audio_clip: missing required fields, wrong types on required and optional fields.
    expectParseError(wrap(R"({"op":"add_audio_clip","args":{"startTick":0,"lengthTicks":480,"sourceId":"s5"}})"),
                     "add_audio_clip missing trackId");
    expectParseError(wrap(R"({"op":"add_audio_clip","args":{"trackId":"t1","lengthTicks":480,"sourceId":"s5"}})"),
                     "add_audio_clip missing startTick");
    expectParseError(wrap(R"({"op":"add_audio_clip","args":{"trackId":"t1","startTick":0,"sourceId":"s5"}})"),
                     "add_audio_clip missing lengthTicks");
    expectParseError(wrap(R"({"op":"add_audio_clip","args":{"trackId":"t1","startTick":0,"lengthTicks":480}})"),
                     "add_audio_clip missing sourceId");
    expectParseError(wrap(R"({"op":"add_audio_clip","args":{"trackId":"t1","startTick":"0","lengthTicks":480,"sourceId":"s5"}})"),
                     "add_audio_clip startTick not integer");
    expectParseError(wrap(R"({"op":"add_audio_clip","args":{"trackId":"t1","startTick":0,"lengthTicks":"480","sourceId":"s5"}})"),
                     "add_audio_clip lengthTicks not integer");
    expectParseError(wrap(R"({"op":"add_audio_clip","args":{"trackId":"t1","startTick":0,"lengthTicks":480,"sourceId":5}})"),
                     "add_audio_clip sourceId not string");
    expectParseError(wrap(R"({"op":"add_audio_clip","args":{"trackId":"t1","startTick":0,"lengthTicks":480,"sourceId":"s5","gain":"1.0"}})"),
                     "add_audio_clip gain string");
    expectParseError(wrap(R"({"op":"add_audio_clip","args":{"trackId":"t1","startTick":0,"lengthTicks":480,"sourceId":"s5","loopEnabled":"true"}})"),
                     "add_audio_clip loopEnabled not bool");
    expectParseError(wrap(R"({"op":"add_audio_clip","args":{"trackId":"t1","startTick":0,"lengthTicks":480,"sourceId":"s5","loopTicks":"240"}})"),
                     "add_audio_clip loopTicks not integer");
    expectParseError(wrap(R"({"op":"add_audio_clip","args":{"trackId":"t1","startTick":0,"lengthTicks":480,"sourceId":"s5","sourceOffsetTicks":1.5}})"),
                     "add_audio_clip sourceOffsetTicks float");
    expectParseError(wrap(R"({"op":"add_audio_clip","args":{"trackId":"t1","startTick":0,"lengthTicks":480,"sourceId":"s5","fadeInTicks":"0"}})"),
                     "add_audio_clip fadeInTicks not integer");
    expectParseError(wrap(R"({"op":"add_audio_clip","args":{"trackId":"t1","startTick":0,"lengthTicks":480,"sourceId":"s5","fadeOutTicks":null}})"),
                     "add_audio_clip fadeOutTicks null");

    // set_audio_clip: missing clipId, wrong types on clipId and optional fields.
    expectParseError(wrap(R"({"op":"set_audio_clip","args":{"gain":0.5}})"),
                     "set_audio_clip missing clipId");
    expectParseError(wrap(R"({"op":"set_audio_clip","args":{"clipId":5,"gain":0.5}})"),
                     "set_audio_clip clipId not string");
    expectParseError(wrap(R"({"op":"set_audio_clip","args":{"clipId":"c6","sourceId":5}})"),
                     "set_audio_clip sourceId not string");
    expectParseError(wrap(R"({"op":"set_audio_clip","args":{"clipId":"c6","sourceId":null}})"),
                     "set_audio_clip sourceId null");
    expectParseError(wrap(R"({"op":"set_audio_clip","args":{"clipId":"c6","gain":"0.5"}})"),
                     "set_audio_clip gain not number");
    expectParseError(wrap(R"({"op":"set_audio_clip","args":{"clipId":"c6","sourceOffsetTicks":"0"}})"),
                     "set_audio_clip sourceOffsetTicks not integer");
    expectParseError(wrap(R"({"op":"set_audio_clip","args":{"clipId":"c6","fadeInTicks":1.5}})"),
                     "set_audio_clip fadeInTicks float");
    expectParseError(wrap(R"({"op":"set_audio_clip","args":{"clipId":"c6","fadeOutTicks":null}})"),
                     "set_audio_clip fadeOutTicks null");

    // set_clip_loop: missing clipId / loopTicks / loopEnabled, wrong types.
    expectParseError(wrap(R"({"op":"set_clip_loop","args":{"loopEnabled":true,"loopTicks":240}})"),
                     "set_clip_loop missing clipId");
    expectParseError(wrap(R"({"op":"set_clip_loop","args":{"clipId":"c2","loopEnabled":true}})"),
                     "set_clip_loop missing loopTicks");
    expectParseError(wrap(R"({"op":"set_clip_loop","args":{"clipId":"c2","loopTicks":240}})"),
                     "set_clip_loop missing loopEnabled");
    expectParseError(wrap(R"({"op":"set_clip_loop","args":{"clipId":5,"loopEnabled":true,"loopTicks":240}})"),
                     "set_clip_loop clipId not string");
    expectParseError(wrap(R"({"op":"set_clip_loop","args":{"clipId":"c2","loopEnabled":"true","loopTicks":240}})"),
                     "set_clip_loop loopEnabled not bool");
    expectParseError(wrap(R"({"op":"set_clip_loop","args":{"clipId":"c2","loopEnabled":1,"loopTicks":240}})"),
                     "set_clip_loop loopEnabled number");
    expectParseError(wrap(R"({"op":"set_clip_loop","args":{"clipId":"c2","loopEnabled":true,"loopTicks":"240"}})"),
                     "set_clip_loop loopTicks not integer");
    expectParseError(wrap(R"({"op":"set_clip_loop","args":{"clipId":"c2","loopEnabled":true,"loopTicks":240.5}})"),
                     "set_clip_loop loopTicks float");

    // Exact message shapes.
    CHECK(commandJsonErrorMessage(
              wrap(R"({"op":"add_audio_source","args":{"path":"a.wav","sampleRate":48000,"channels":2}})") ) ==
          "Command JSON: commands[0].args.frameCount must be an integer");
    CHECK(commandJsonErrorMessage(
              wrap(R"({"op":"add_audio_source","args":{"path":"a.wav","sampleRate":48000,"channels":2,"frameCount":-1}})") ) ==
          "Command JSON: commands[0].args.frameCount must not be negative");
    CHECK(commandJsonErrorMessage(
              wrap(R"({"op":"add_audio_clip","args":{"trackId":"t1","startTick":0,"lengthTicks":480}})") ) ==
          "Command JSON: commands[0].args.sourceId is required");
    CHECK(commandJsonErrorMessage(
              wrap(R"({"op":"add_audio_clip","args":{"trackId":"t1","startTick":0,"lengthTicks":480,"sourceId":"s5","gain":"1"}})") ) ==
          "Command JSON: commands[0].args.gain must be a number");
    CHECK(commandJsonErrorMessage(
              wrap(R"({"op":"set_clip_loop","args":{"clipId":"c2","loopEnabled":true}})") ) ==
          "Command JSON: commands[0].args.loopTicks is required");
    CHECK(commandJsonErrorMessage(
              wrap(R"({"op":"set_clip_loop","args":{"clipId":"c2","loopEnabled":true,"loopTicks":"240"}})") ) ==
          "Command JSON: commands[0].args.loopTicks must be an integer");
    CHECK(commandJsonErrorMessage(
              wrap(R"({"op":"set_audio_clip","args":{"clipId":"c6","gain":"0.5"}})") ) ==
          "Command JSON: commands[0].args.gain must be a number");
    CHECK(commandJsonErrorMessage(
              wrap(R"({"op":"remove_audio_source","args":{"sourceId":5}})") ) ==
          "Command JSON: commands[0].args.sourceId must be a string");
}

namespace {

// makeProject() (t1..e4, nextId 5) plus effects f5 (eq) and f6 (delay) on t1; nextId 7.
Project makeEffectJsonProject() {
    Project project = makeProject();
    Effect eq;
    eq.id = "f5";
    eq.kind = EffectKind::Eq;
    for (const EffectParameterSpec& spec : effectParameterSpecs(EffectKind::Eq)) {
        eq.parameters.push_back(EffectParameter{std::string(spec.name), spec.defaultValue});
    }
    Effect delay;
    delay.id = "f6";
    delay.kind = EffectKind::Delay;
    for (const EffectParameterSpec& spec : effectParameterSpecs(EffectKind::Delay)) {
        delay.parameters.push_back(EffectParameter{std::string(spec.name), spec.defaultValue});
    }
    project.tracks[0].effects = {eq, delay};
    project.nextId = 7;
    return project;
}

void checkEffectResultMatches(const CommandResult& json, const CommandResult& direct) {
    CHECK(json.createdIds == direct.createdIds);
    CHECK(json.affectedEffects == direct.affectedEffects);
    CHECK(json.affectedTracks == direct.affectedTracks);
    CHECK(json.affectedClips == direct.affectedClips);
    CHECK(json.affectedNotes == direct.affectedNotes);
    CHECK(json.affectedControlEvents == direct.affectedControlEvents);
    CHECK(json.affectedAutomationLanes == direct.affectedAutomationLanes);
    CHECK(json.affectedAutomationPoints == direct.affectedAutomationPoints);
    CHECK(json.affectedMarkers == direct.affectedMarkers);
    CHECK(json.affectedAudioSources == direct.affectedAudioSources);
}

}  // namespace

TEST_CASE(commandJsonParsesAllFortySevenOps) {
    const std::string commands = R"(
        {"op":"add_track","args":{"name":"Lead","channel":2,"gain":0.5,"pan":-0.25,"mute":true,"solo":false,"instrument":{"id":"builtin.synth","preset":"lead"}}},
        {"op":"remove_track","args":{"trackId":"t1"}},
        {"op":"set_track_name","args":{"trackId":"t1","name":"Renamed"}},
        {"op":"set_track_channel","args":{"trackId":"t1","channel":3}},
        {"op":"set_track_instrument","args":{"trackId":"t1","instrument":{"id":"x","preset":"y"}}},
        {"op":"set_track_gain","args":{"trackId":"t1","value":0.75}},
        {"op":"set_track_pan","args":{"trackId":"t1","value":0.5}},
        {"op":"set_track_mute","args":{"trackId":"t1","value":true}},
        {"op":"set_track_solo","args":{"trackId":"t1","value":true}},
        {"op":"add_clip","args":{"trackId":"t1","startTick":100,"lengthTicks":200}},
        {"op":"remove_clip","args":{"clipId":"c2"}},
        {"op":"move_clip","args":{"clipId":"c2","startTick":50}},
        {"op":"resize_clip","args":{"clipId":"c2","lengthTicks":300}},
        {"op":"add_notes","args":{"clipId":"c2","notes":[{"pitch":60,"velocity":100,"channel":1,"startTick":0,"durationTicks":10},{"pitch":61,"velocity":90,"startTick":5,"durationTicks":5}]}},
        {"op":"remove_notes","args":{"clipId":"c2","noteIds":["n3"]}},
        {"op":"move_notes","args":{"clipId":"c2","noteIds":["n3"],"deltaTicks":-5}},
        {"op":"set_note_velocity","args":{"clipId":"c2","noteIds":["n3"],"value":80}},
        {"op":"set_note_duration","args":{"clipId":"c2","noteIds":["n3"],"durationTicks":100}},
        {"op":"add_control_events","args":{"clipId":"c2","events":[{"tick":0,"type":"control_change","channel":0,"number":7,"value":100},{"tick":0,"type":"program_change","channel":0,"program":3},{"tick":0,"type":"pitch_bend","channel":0,"value":8192},{"tick":0,"type":"poly_pressure","channel":0,"number":60,"value":10},{"tick":0,"type":"channel_pressure","channel":0,"value":20}]}},
        {"op":"remove_control_events","args":{"clipId":"c2","eventIds":["e4"]}},
        {"op":"set_control_event","args":{"clipId":"c2","eventId":"e4","tick":10,"type":"pitch_bend","channel":1,"value":0}},
        {"op":"set_tempo","args":{"tick":0,"microsecondsPerQuarter":600000}},
        {"op":"remove_tempo","args":{"tick":960}},
        {"op":"set_time_signature","args":{"tick":0,"numerator":3,"denominator":4}},
        {"op":"remove_time_signature","args":{"tick":960}},
        {"op":"set_key_signature","args":{"tick":0,"sharpsFlats":-3,"minor":true}},
        {"op":"remove_key_signature","args":{"tick":0}},
        {"op":"add_automation_points","args":{"trackId":"t1","parameter":"gain","points":[{"tick":0,"value":1.0},{"tick":100,"value":0.5}]}},
        {"op":"set_automation_point","args":{"trackId":"t1","parameter":"pan","tick":0,"value":-0.5}},
        {"op":"remove_automation_points","args":{"trackId":"t1","parameter":"gain","ticks":[0]}},
        {"op":"remove_automation_lane","args":{"trackId":"t1","parameter":"pan"}},
        {"op":"add_marker","args":{"tick":0,"name":"A"}},
        {"op":"remove_marker","args":{"markerId":"m1"}},
        {"op":"set_marker","args":{"markerId":"m1","tick":10,"name":"B"}},
        {"op":"quantize_notes","args":{"clipId":"c2","gridTicks":240}},
        {"op":"split_clip","args":{"clipId":"c2","tick":100}},
        {"op":"merge_clips","args":{"firstClipId":"c2","secondClipId":"c7"}},
        {"op":"add_audio_source","args":{"path":"kick.wav","sampleRate":48000,"channels":2,"frameCount":4800}},
        {"op":"remove_audio_source","args":{"sourceId":"s5"}},
        {"op":"add_audio_clip","args":{"trackId":"t1","startTick":0,"lengthTicks":480,"sourceId":"s5","sourceOffsetTicks":0,"gain":1.0,"fadeInTicks":0,"fadeOutTicks":0,"loopEnabled":false,"loopTicks":0}},
        {"op":"set_audio_clip","args":{"clipId":"c2","sourceId":"s5","sourceOffsetTicks":0,"gain":1.0,"fadeInTicks":0,"fadeOutTicks":0}},
        {"op":"set_clip_loop","args":{"clipId":"c2","loopEnabled":true,"loopTicks":480}},
        {"op":"add_effect","args":{"trackId":"t1","kind":"eq","parameters":[{"name":"highFreqHz","value":6000},{"name":"highGainDb","value":3}]}},
        {"op":"remove_effect","args":{"effectId":"f5"}},
        {"op":"set_effect_enabled","args":{"effectId":"f5","enabled":false}},
        {"op":"set_effect_param","args":{"effectId":"f5","name":"highGainDb","value":6}},
        {"op":"move_effect","args":{"effectId":"f5","index":0}}
    )";
    const CommandBatch batch = CommandJson::parse(wrap(commands));
    CHECK(batch.baseVersion == 0U);
    CHECK(batch.commands.size() == 47U);
    // Every variant alternative stays reachable through the JSON layer.
    CHECK(std::holds_alternative<AddEffectCommand>(batch.commands[42]));
    CHECK(std::holds_alternative<RemoveEffectCommand>(batch.commands[43]));
    CHECK(std::holds_alternative<SetEffectEnabledCommand>(batch.commands[44]));
    CHECK(std::holds_alternative<SetEffectParamCommand>(batch.commands[45]));
    CHECK(std::holds_alternative<MoveEffectCommand>(batch.commands[46]));
}

TEST_CASE(commandJsonMapsEffectCommandsLikeDirectExecution) {
    // add_effect without parameters: defaults for the whole table.
    {
        const Project base = makeProject();
        Editor jsonEditor(base);
        const CommandBatch batch =
            CommandJson::parse(wrap(R"({"op":"add_effect","args":{"trackId":"t1","kind":"eq"}})"));
        const CommandResult jsonResult = jsonEditor.executeBatch(batch.commands, 0);
        Editor directEditor(base);
        const CommandResult directResult =
            directEditor.executeBatch(std::vector<EditCommand>{AddEffectCommand{"t1", "eq"}}, 0);
        checkEffectResultMatches(jsonResult, directResult);
        CHECK(jsonResult.createdIds == (std::vector<std::string>{"f5"}));
        CHECK(jsonResult.affectedEffects == 1U);
        CHECK(jsonEditor.project() == directEditor.project());
        CHECK(jsonEditor.project().tracks[0].effects.size() == 1U);
        const Effect& added = jsonEditor.project().tracks[0].effects[0];
        CHECK(added.id == "f5");
        CHECK(added.kind == EffectKind::Eq);
        CHECK(added.enabled);
        CHECK(added.parameters.size() == effectParameterSpecs(EffectKind::Eq).size());
        for (std::size_t i = 0; i < added.parameters.size(); ++i) {
            const EffectParameterSpec& spec = effectParameterSpecs(EffectKind::Eq)[i];
            CHECK(added.parameters[i].name == spec.name);
            CHECK(added.parameters[i].value == spec.defaultValue);
        }
        // The parsed C++ command defaults match the JSON omission.
        const AddEffectCommand defaults;
        CHECK(defaults.kind == "eq");
        CHECK(!defaults.parameters.has_value());
    }
    // add_effect with partial parameters and repeated name: later entry wins.
    {
        const Project base = makeProject();
        const std::string json = wrap(
            R"({"op":"add_effect","args":{"trackId":"t1","kind":"eq","parameters":[{"name":"midQ","value":0.9},{"name":"lowGainDb","value":1.0},{"name":"lowGainDb","value":3.0}]}})");
        Editor jsonEditor(base);
        const CommandBatch batch = CommandJson::parse(json);
        const CommandResult jsonResult = jsonEditor.executeBatch(batch.commands, 0);
        Editor directEditor(base);
        const CommandResult directResult = directEditor.executeBatch(
            std::vector<EditCommand>{AddEffectCommand{
                "t1", "eq",
                std::vector<EffectParameter>{{"midQ", 0.9}, {"lowGainDb", 1.0}, {"lowGainDb", 3.0}}}},
            0);
        checkEffectResultMatches(jsonResult, directResult);
        CHECK(jsonResult.affectedEffects == 1U);
        CHECK(jsonResult.createdIds == (std::vector<std::string>{"f5"}));
        CHECK(jsonEditor.project() == directEditor.project());
        const Effect& added = jsonEditor.project().tracks[0].effects[0];
        CHECK((added.parameters == std::vector<EffectParameter>{
                                     {"highFreqHz", 6000.0}, {"highGainDb", 0.0},
                                     {"lowFreqHz", 120.0}, {"lowGainDb", 3.0},
                                     {"midFreqHz", 1000.0}, {"midGainDb", 0.0}, {"midQ", 0.9}}));
    }
    // Unknown kind stays a string through parsing and fails in core::apply.
    expectCoreRejects(makeProject(),
                      wrap(R"({"op":"add_effect","args":{"trackId":"t1","kind":"flanger"}})"),
                      "unknown effect kind 'flanger'");
    // Core validation messages pass through unchanged.
    expectCoreRejects(makeProject(),
                      wrap(R"({"op":"add_effect","args":{"trackId":"t9","kind":"eq"}})"),
                      "track 't9' does not exist");
    expectCoreRejects(makeProject(),
                      wrap(R"({"op":"add_effect","args":{"trackId":"t1","kind":"eq","parameters":[{"name":"bogus","value":1}]}})"),
                      "effect parameter 'bogus' is not valid for eq");
    expectCoreRejects(makeProject(),
                      wrap(R"({"op":"add_effect","args":{"trackId":"t1","kind":"eq","parameters":[{"name":"lowGainDb","value":99}]}})"),
                      "effect parameter 'lowGainDb' out of range -18..18");

    // remove_effect / set_effect_enabled / set_effect_param / move_effect.
    const Project base = makeEffectJsonProject();
    {
        Editor jsonEditor(base);
        const CommandBatch batch =
            CommandJson::parse(wrap(R"({"op":"remove_effect","args":{"effectId":"f5"}})"));
        const CommandResult jsonResult = jsonEditor.executeBatch(batch.commands, 0);
        Editor directEditor(base);
        const CommandResult directResult = directEditor.executeBatch(
            std::vector<EditCommand>{RemoveEffectCommand{"f5"}}, 0);
        checkEffectResultMatches(jsonResult, directResult);
        CHECK(jsonResult.affectedEffects == 1U);
        CHECK(jsonEditor.project() == directEditor.project());
        CHECK((jsonEditor.project().tracks[0].effects.size() == 1U));
        CHECK(jsonEditor.project().tracks[0].effects[0].id == "f6");
    }
    {
        Editor jsonEditor(base);
        const CommandBatch batch = CommandJson::parse(
            wrap(R"({"op":"set_effect_enabled","args":{"effectId":"f5","enabled":false}})"));
        const CommandResult jsonResult = jsonEditor.executeBatch(batch.commands, 0);
        Editor directEditor(base);
        const CommandResult directResult = directEditor.executeBatch(
            std::vector<EditCommand>{SetEffectEnabledCommand{"f5", false}}, 0);
        checkEffectResultMatches(jsonResult, directResult);
        CHECK(jsonResult.affectedEffects == 1U);
        CHECK(jsonEditor.project() == directEditor.project());
        CHECK(!jsonEditor.project().tracks[0].effects[0].enabled);
        CHECK(jsonEditor.project().tracks[0].effects[1].enabled);
    }
    {
        Editor jsonEditor(base);
        const CommandBatch batch = CommandJson::parse(
            wrap(R"({"op":"set_effect_param","args":{"effectId":"f5","name":"highGainDb","value":6.0}})"));
        const CommandResult jsonResult = jsonEditor.executeBatch(batch.commands, 0);
        Editor directEditor(base);
        const CommandResult directResult = directEditor.executeBatch(
            std::vector<EditCommand>{SetEffectParamCommand{"f5", "highGainDb", 6.0}}, 0);
        checkEffectResultMatches(jsonResult, directResult);
        CHECK(jsonResult.affectedEffects == 1U);
        CHECK(jsonEditor.project() == directEditor.project());
        CHECK(jsonEditor.project().tracks[0].effects[0].parameters[1].value == 6.0);
    }
    {
        Editor jsonEditor(base);
        const CommandBatch batch =
            CommandJson::parse(wrap(R"({"op":"move_effect","args":{"effectId":"f5","index":1}})"));
        const CommandResult jsonResult = jsonEditor.executeBatch(batch.commands, 0);
        Editor directEditor(base);
        const CommandResult directResult = directEditor.executeBatch(
            std::vector<EditCommand>{MoveEffectCommand{"f5", 1}}, 0);
        checkEffectResultMatches(jsonResult, directResult);
        CHECK(jsonResult.affectedEffects == 1U);
        CHECK(jsonEditor.project() == directEditor.project());
        CHECK(jsonEditor.project().tracks[0].effects[0].id == "f6");
        CHECK(jsonEditor.project().tracks[0].effects[1].id == "f5");
    }
    // Effect core errors through the JSON layer.
    expectCoreRejects(base,
                      wrap(R"({"op":"remove_effect","args":{"effectId":"f99"}})"),
                      "effect 'f99' does not exist");
    expectCoreRejects(base,
                      wrap(R"({"op":"set_effect_enabled","args":{"effectId":"f99","enabled":true}})"),
                      "effect 'f99' does not exist");
    expectCoreRejects(base,
                      wrap(R"({"op":"set_effect_param","args":{"effectId":"f5","name":"bogus","value":1.0}})"),
                      "effect parameter 'bogus' is not valid for eq");
    expectCoreRejects(base,
                      wrap(R"({"op":"set_effect_param","args":{"effectId":"f5","name":"highGainDb","value":19.0}})"),
                      "effect parameter 'highGainDb' out of range -18..18");
    expectCoreRejects(base,
                      wrap(R"({"op":"move_effect","args":{"effectId":"f5","index":2}})"),
                      "effect index out of range 0..1");
    expectCoreRejects(base,
                      wrap(R"({"op":"move_effect","args":{"effectId":"f5","index":-1}})"),
                      "effect index out of range 0..1");
}

TEST_CASE(commandJsonEffectOpsMissingFieldsAndWrongTypes) {
    // add_effect: required trackId/kind, optional parameters array/item fields.
    expectParseError(wrap(R"({"op":"add_effect","args":{"kind":"eq"}})"),
                     "add_effect missing trackId");
    expectParseError(wrap(R"({"op":"add_effect","args":{"trackId":5,"kind":"eq"}})"),
                     "add_effect trackId not string");
    expectParseError(wrap(R"({"op":"add_effect","args":{"trackId":"t1"}})"),
                     "add_effect missing kind");
    expectParseError(wrap(R"({"op":"add_effect","args":{"trackId":"t1","kind":5}})"),
                     "add_effect kind not string");
    expectParseError(wrap(R"({"op":"add_effect","args":{"trackId":"t1","kind":"eq","parameters":"x"}})"),
                     "add_effect parameters not array");
    expectParseError(wrap(R"({"op":"add_effect","args":{"trackId":"t1","kind":"eq","parameters":{}}})"),
                     "add_effect parameters object");
    expectParseError(wrap(R"({"op":"add_effect","args":{"trackId":"t1","kind":"eq","parameters":[5]}})"),
                     "add_effect parameter item not object");
    expectParseError(wrap(R"({"op":"add_effect","args":{"trackId":"t1","kind":"eq","parameters":[{"value":1}]}})"),
                     "add_effect parameter missing name");
    expectParseError(wrap(R"({"op":"add_effect","args":{"trackId":"t1","kind":"eq","parameters":[{"name":5,"value":1}]}})"),
                     "add_effect parameter name not string");
    expectParseError(wrap(R"({"op":"add_effect","args":{"trackId":"t1","kind":"eq","parameters":[{"name":"highFreqHz"}]}})"),
                     "add_effect parameter missing value");
    expectParseError(wrap(R"({"op":"add_effect","args":{"trackId":"t1","kind":"eq","parameters":[{"name":"highFreqHz","value":"6000"}]}})"),
                     "add_effect parameter value string");
    expectParseError(wrap(R"({"op":"add_effect","args":{"trackId":"t1","kind":"eq","parameters":[{"name":"highFreqHz","value":null}]}})"),
                     "add_effect parameter value null");
    // remove_effect.
    expectParseError(wrap(R"({"op":"remove_effect","args":{}})"),
                     "remove_effect missing effectId");
    expectParseError(wrap(R"({"op":"remove_effect","args":{"effectId":5}})"),
                     "remove_effect effectId not string");
    // set_effect_enabled.
    expectParseError(wrap(R"({"op":"set_effect_enabled","args":{"enabled":false}})"),
                     "set_effect_enabled missing effectId");
    expectParseError(wrap(R"({"op":"set_effect_enabled","args":{"effectId":5,"enabled":false}})"),
                     "set_effect_enabled effectId not string");
    expectParseError(wrap(R"({"op":"set_effect_enabled","args":{"effectId":"f5"}})"),
                     "set_effect_enabled missing enabled");
    expectParseError(wrap(R"({"op":"set_effect_enabled","args":{"effectId":"f5","enabled":"false"}})"),
                     "set_effect_enabled enabled not bool");
    expectParseError(wrap(R"({"op":"set_effect_enabled","args":{"effectId":"f5","enabled":1}})"),
                     "set_effect_enabled enabled number");
    // set_effect_param.
    expectParseError(wrap(R"({"op":"set_effect_param","args":{"name":"highGainDb","value":1}})"),
                     "set_effect_param missing effectId");
    expectParseError(wrap(R"({"op":"set_effect_param","args":{"effectId":5,"name":"highGainDb","value":1}})"),
                     "set_effect_param effectId not string");
    expectParseError(wrap(R"({"op":"set_effect_param","args":{"effectId":"f5","value":1}})"),
                     "set_effect_param missing name");
    expectParseError(wrap(R"({"op":"set_effect_param","args":{"effectId":"f5","name":5,"value":1}})"),
                     "set_effect_param name not string");
    expectParseError(wrap(R"({"op":"set_effect_param","args":{"effectId":"f5","name":"highGainDb"}})"),
                     "set_effect_param missing value");
    expectParseError(wrap(R"({"op":"set_effect_param","args":{"effectId":"f5","name":"highGainDb","value":"1"}})"),
                     "set_effect_param value not number");
    // move_effect.
    expectParseError(wrap(R"({"op":"move_effect","args":{"index":0}})"),
                     "move_effect missing effectId");
    expectParseError(wrap(R"({"op":"move_effect","args":{"effectId":5,"index":0}})"),
                     "move_effect effectId not string");
    expectParseError(wrap(R"({"op":"move_effect","args":{"effectId":"f5"}})"),
                     "move_effect missing index");
    expectParseError(wrap(R"({"op":"move_effect","args":{"effectId":"f5","index":"0"}})"),
                     "move_effect index not integer");
    expectParseError(wrap(R"({"op":"move_effect","args":{"effectId":"f5","index":1.5}})"),
                     "move_effect index float");
    expectParseError(wrap(R"({"op":"move_effect","args":{"effectId":"f5","index":true}})"),
                     "move_effect index bool");

    // Exact message shapes.
    CHECK(commandJsonErrorMessage(wrap(R"({"op":"add_effect","args":{"trackId":"t1"}})")) ==
          "Command JSON: commands[0].args.kind is required");
    CHECK(commandJsonErrorMessage(wrap(R"({"op":"add_effect","args":{"trackId":"t1","kind":5}})")) ==
          "Command JSON: commands[0].args.kind must be a string");
    CHECK(commandJsonErrorMessage(wrap(R"({"op":"add_effect","args":{"trackId":"t1","kind":"eq","parameters":[{"name":"highFreqHz","value":6000},{}]}})")) ==
          "Command JSON: commands[0].args.parameters[1].name is required");
    CHECK(commandJsonErrorMessage(wrap(R"({"op":"add_effect","args":{"trackId":"t1","kind":"eq","parameters":[{"name":"highFreqHz"}]}})")) ==
          "Command JSON: commands[0].args.parameters[0].value is required");
    CHECK(commandJsonErrorMessage(wrap(R"({"op":"add_effect","args":{"trackId":"t1","kind":"eq","parameters":[{"name":"highFreqHz","value":"6000"}]}})")) ==
          "Command JSON: commands[0].args.parameters[0].value must be a number");
    CHECK(commandJsonErrorMessage(wrap(R"({"op":"set_effect_enabled","args":{"effectId":"f5"}})")) ==
          "Command JSON: commands[0].args.enabled is required");
    CHECK(commandJsonErrorMessage(wrap(R"({"op":"set_effect_enabled","args":{"effectId":"f5","enabled":"false"}})")) ==
          "Command JSON: commands[0].args.enabled must be a boolean");
    CHECK(commandJsonErrorMessage(wrap(R"({"op":"move_effect","args":{"effectId":"f5","index":1.5}})")) ==
          "Command JSON: commands[0].args.index must be an integer");
    CHECK(commandJsonErrorMessage(wrap(R"({"op":"set_effect_param","args":{"effectId":"f5","name":"highGainDb","value":"1"}})")) ==
          "Command JSON: commands[0].args.value must be a number");
    // A non-finite literal is either rejected while parsing or by requireNumber.
    const std::string overflow = commandJsonErrorMessage(
        wrap(R"({"op":"add_effect","args":{"trackId":"t1","kind":"eq","parameters":[{"name":"highFreqHz","value":1e999}]}})"));
    CHECK(overflow ==
              "Command JSON: commands[0].args.parameters[0].value must be a finite number" ||
          (overflow.rfind("Command JSON: invalid JSON", 0) == 0));
    const std::string paramOverflow = commandJsonErrorMessage(
        wrap(R"({"op":"set_effect_param","args":{"effectId":"f5","name":"highGainDb","value":1e999}})"));
    CHECK(paramOverflow ==
              "Command JSON: commands[0].args.value must be a finite number" ||
          (paramOverflow.rfind("Command JSON: invalid JSON", 0) == 0));
}

TEST_CASE(commandJsonEffectOpsIgnoreUnknownArgsFields) {
    const Project base = makeEffectJsonProject();
    const std::string json = R"({"schema":1,"baseVersion":0,"commands":[
        {"op":"add_effect","args":{"trackId":"t1","kind":"reverb","futureArg":1,"parameters":[{"name":"mix","value":0.5,"futureField":true}]}},
        {"op":"set_effect_enabled","args":{"effectId":"f5","enabled":false,"futureArg":[1,2]}},
        {"op":"set_effect_param","args":{"effectId":"f5","name":"lowGainDb","value":2.0,"futureArg":null}},
        {"op":"move_effect","args":{"effectId":"f5","index":2,"futureArg":"x"}},
        {"op":"remove_effect","args":{"effectId":"f7","futureArg":{}}}
    ]})";
    const CommandBatch batch = CommandJson::parse(json);
    CHECK(batch.commands.size() == 5U);
    Editor editor(base);
    const CommandResult result = editor.executeBatch(batch.commands, batch.baseVersion);
    // f5/f6 exist, add_effect allocates f7 then remove_effect removes it.
    CHECK(result.createdIds == (std::vector<std::string>{"f7"}));
    CHECK(result.affectedEffects == 5U);
    CHECK(editor.project().tracks[0].effects.size() == 2U);
    CHECK(editor.project().tracks[0].effects[0].id == "f6");
    CHECK(editor.project().tracks[0].effects[1].id == "f5");
    CHECK(!editor.project().tracks[0].effects[1].enabled);
    CHECK(editor.project().tracks[0].effects[1].parameters[3].value == 2.0);
    CHECK(validateProject(editor.project()).empty());
}

TEST_CASE(commandJsonLoadFileRejectsDirectory) {
    const auto dir = std::filesystem::temp_directory_path() / "daw_command_json_load_dir";
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
    std::filesystem::create_directories(dir);
    std::string message = "<no error>";
    try {
        (void)CommandJson::loadFile(dir);
    } catch (const CommandJsonError& error) {
        message = error.what();
    }
    CHECK(message == "Command JSON: cannot open file: " + dir.string());
    CHECK(std::filesystem::is_directory(dir));
}

TEST_CASE(commandJsonRejectsRawNulByte) {
    const std::string valid =
        wrap(R"({"op":"set_track_name","args":{"trackId":"t1","name":"B"}})");
    const auto parseError = [](const std::string& text) -> std::string {
        try {
            (void)CommandJson::parse(text);
        } catch (const CommandJsonError& error) {
            return error.what();
        }
        return "<no error>";
    };
    CHECK(parseError(valid) == "<no error>");
    CHECK(parseError(valid + "\n") == "<no error>");
    CHECK(parseError(valid + " \t\n") == "<no error>");

    std::string nulSuffix = valid;
    nulSuffix.push_back('\0');
    CHECK(parseError(nulSuffix) == "Command JSON: invalid JSON: raw NUL byte in input");
    std::string nulGarbage = valid;
    nulGarbage.push_back('\0');
    nulGarbage += "garbage";
    CHECK(parseError(nulGarbage) == "Command JSON: invalid JSON: raw NUL byte in input");
    // A raw NUL in the middle of an otherwise valid document is rejected too.
    CHECK(parseError(std::string("{\"schema\":1,") + '\0' + "\"baseVersion\":0,\"commands\":[]}") ==
          "Command JSON: invalid JSON: raw NUL byte in input");

    // Plain trailing garbage keeps nlohmann's existing invalid JSON message.
    const std::string garbage = parseError(valid + "garbage");
    CHECK(garbage.rfind("Command JSON: invalid JSON: ", 0) == 0);
    CHECK(garbage != "Command JSON: invalid JSON: raw NUL byte in input");

    // A \u0000 escape in a name is valid JSON text and parses to a real NUL character.
    const CommandBatch batch = CommandJson::parse(
        wrap(R"({"op":"set_track_name","args":{"trackId":"t1","name":"a\u0000b"}})"));
    CHECK(batch.commands.size() == 1U);
    const auto* setName = std::get_if<SetTrackNameCommand>(&batch.commands[0]);
    CHECK(setName != nullptr);
    CHECK(setName->name == std::string("a\0b", 3));
}
