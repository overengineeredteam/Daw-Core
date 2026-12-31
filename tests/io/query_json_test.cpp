#include "test_framework.hpp"

#include "daw/core/document.hpp"
#include "daw/core/query.hpp"
#include "daw/io/query_json.hpp"

#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

using namespace daw::core;
using namespace daw::io;
using namespace daw::test;

namespace {

Project makeProject() {
    Project project;
    project.tempoMap = {TempoEvent{0, 500000}, TempoEvent{960, 400000}};
    project.timeSignatures = {TimeSignatureEvent{0, 4, 4}, TimeSignatureEvent{1920, 3, 4}};
    project.keySignatures = {KeySignatureEvent{0, -2, false}, KeySignatureEvent{7680, 3, true}};

    Track piano;
    piano.id = "t1";
    piano.name = "Piano";
    piano.channel = 1;
    piano.gain = 0.5;
    piano.pan = -0.25;
    piano.mute = true;
    piano.instrument = Instrument{"builtin.synth", "lead"};
    Clip clip;
    clip.id = "c2";
    clip.startTick = 100;
    clip.lengthTicks = 1000;
    clip.notes = {
        Note{"n3", 60, 100, 1, 0, 240},
        Note{"n4", 64, 90, 1, 240, 120},
    };
    clip.controlEvents = {
        ControlEvent{"e5", 0, ControlEventType::ControlChange, 1, 7, 100, 0},
        ControlEvent{"e6", 10, ControlEventType::ProgramChange, 1, 0, 0, 3},
        ControlEvent{"e7", 20, ControlEventType::PitchBend, 1, 0, 8192, 0},
        ControlEvent{"e8", 30, ControlEventType::PolyPressure, 1, 60, 10, 0},
        ControlEvent{"e9", 40, ControlEventType::ChannelPressure, 1, 0, 20, 0},
    };
    piano.clips = {clip};
    piano.automation = {
        AutomationLane{"a10", "gain", {{0, 1.0}, {480, 0.5}}},
        AutomationLane{"a11", "pan", {{0, -0.5}}},
    };
    project.tracks = {piano};
    project.nextId = 12;
    return project;
}

// Second track with IDs that sort before the first track's IDs and content stored out of
// canonical order, so list_tracks output shows the canonical sorting done by core::query
// (notes/controlEvents/automation; clip order stays the stored order).
Project makeMultiProject() {
    Project project = makeProject();

    Track drums;
    drums.id = "t0";
    drums.name = "Drums";
    drums.channel = 9;
    drums.gain = 0.75;
    drums.pan = 0.5;
    drums.solo = true;
    drums.instrument = Instrument{"builtin.drum", "kit"};
    Clip first;
    first.id = "c0";
    first.startTick = 0;
    first.lengthTicks = 480;
    first.notes = {
        Note{"n2", 64, 80, 9, 240, 120},
        Note{"n1", 36, 100, 9, 0, 120},
    };
    first.controlEvents = {
        ControlEvent{"e14", 100, ControlEventType::ControlChange, 9, 64, 127, 0},
        ControlEvent{"e13", 0, ControlEventType::ProgramChange, 9, 0, 0, 0},
    };
    Clip second;
    second.id = "c1";
    second.startTick = 960;
    second.lengthTicks = 240;
    drums.clips = {second, first};
    drums.automation = {
        AutomationLane{"a20", "pan", {{960, 0.25}, {0, -0.25}}},
        AutomationLane{"a21", "gain", {{480, 0.5}, {0, 0.75}}},
    };
    project.tracks.push_back(drums);
    return project;
}

std::string wrapQueries(std::string_view queries) {
    return "{\"schema\":1,\"queries\":[" + std::string(queries) + "]}";
}

std::string queryError(std::string_view json, const Project& project = makeProject()) {
    try {
        (void)QueryJson::run(project, json);
    } catch (const QueryJsonError& error) {
        return error.what();
    }
    return {};
}

bool hasPrefix(const std::string& text, std::string_view prefix) {
    return text.compare(0, prefix.size(), prefix) == 0;
}

}  // namespace

TEST_CASE(queryJsonRoundTripsThroughTracker) {
    const Project project = makeProject();
    const std::string text = QueryJson::track(*findTrack(project, "t1"));
    CHECK(text ==
          R"({"id":"t1","name":"Piano","channel":1,"gain":0.5,"pan":-0.25,"mute":true,"solo":false,"route":"master",)"
          R"("instrument":{"id":"builtin.synth","preset":"lead"},"effects":[],)"
          R"("clips":[{"id":"c2","startTick":100,"lengthTicks":1000,)"
          R"("notes":[{"id":"n3","pitch":60,"velocity":100,"channel":1,"startTick":0,"durationTicks":240},)"
          R"({"id":"n4","pitch":64,"velocity":90,"channel":1,"startTick":240,"durationTicks":120}],)"
          R"("controlEvents":[)"
          R"({"id":"e5","tick":0,"type":"control_change","channel":1,"number":7,"value":100},)"
          R"({"id":"e6","tick":10,"type":"program_change","channel":1,"program":3},)"
          R"({"id":"e7","tick":20,"type":"pitch_bend","channel":1,"value":8192},)"
          R"({"id":"e8","tick":30,"type":"poly_pressure","channel":1,"number":60,"value":10},)"
          R"({"id":"e9","tick":40,"type":"channel_pressure","channel":1,"value":20}])"
          R"(,"kind":"midi","sourceId":"","sourceOffsetTicks":0,"gain":1.0,"fadeInTicks":0,"fadeOutTicks":0,"loopEnabled":false,"loopTicks":0}],)"
          R"("automation":[{)"
          R"("id":"a10","parameter":"gain","points":[{"tick":0,"value":1.0},{"tick":480,"value":0.5}]},)"
          R"({"id":"a11","parameter":"pan","points":[{"tick":0,"value":-0.5}]}]})");

    const std::string clipText = QueryJson::clip(*findClip(project, "c2"));
    CHECK(clipText.find(R"({"id":"c2","startTick":100,"lengthTicks":1000,)") == 0U);

    const std::string timelineText = QueryJson::timeline(timelineOf(project));
    CHECK(timelineText ==
          R"({"tempoMap":[{"tick":0,"microsecondsPerQuarter":500000},{"tick":960,"microsecondsPerQuarter":400000}],)"
          R"("timeSignatures":[{"tick":0,"numerator":4,"denominator":4},{"tick":1920,"numerator":3,"denominator":4}],)"
          R"("keySignatures":[{"tick":0,"sharpsFlats":-2,"minor":false},{"tick":7680,"sharpsFlats":3,"minor":true}]})");

    const ProjectSummary summary = summarizeProject(project);
    CHECK(QueryJson::showLine(summary) == "ppq=960 tracks=1 clips=1 notes=2 controlEvents=5");
    CHECK(QueryJson::notes(*notesOfClip(project, "c2")) ==
          R"([{"id":"n3","pitch":60,"velocity":100,"channel":1,"startTick":0,"durationTicks":240},)"
          R"({"id":"n4","pitch":64,"velocity":90,"channel":1,"startTick":240,"durationTicks":120}])");
    CHECK(QueryJson::controlEvents(*controlEventsOfClip(project, "c2")) ==
          R"([{"id":"e5","tick":0,"type":"control_change","channel":1,"number":7,"value":100},)"
          R"({"id":"e6","tick":10,"type":"program_change","channel":1,"program":3},)"
          R"({"id":"e7","tick":20,"type":"pitch_bend","channel":1,"value":8192},)"
          R"({"id":"e8","tick":30,"type":"poly_pressure","channel":1,"number":60,"value":10},)"
          R"({"id":"e9","tick":40,"type":"channel_pressure","channel":1,"value":20}])");
}

TEST_CASE(queryJsonEmptyContainers) {
    CHECK(QueryJson::notes({}) == "[]");
    CHECK(QueryJson::controlEvents({}) == "[]");
    const TimelineView empty;
    CHECK(QueryJson::timeline(empty) ==
          R"({"tempoMap":[],"timeSignatures":[],"keySignatures":[]})");
    const Track track;
    CHECK(QueryJson::track(track) ==
          R"({"id":"","name":"","channel":0,"gain":1.0,"pan":0.0,"mute":false,"solo":false,"route":"master",)"
          R"("instrument":{"id":"builtin.synth","preset":"default"},"effects":[],"clips":[],"automation":[]})");
}

TEST_CASE(queryJsonSummaryFormatsCountsInFixedKeyOrder) {
    CHECK(QueryJson::summary(summarizeProject(makeProject())) ==
          R"({"ppq":960,"tracks":1,"clips":1,"notes":2,"controlEvents":5})");
    CHECK(QueryJson::summary(summarizeProject(makeMultiProject())) ==
          R"({"ppq":960,"tracks":2,"clips":3,"notes":4,"controlEvents":7})");
    CHECK(QueryJson::summary(ProjectSummary{}) ==
          R"({"ppq":0,"tracks":0,"clips":0,"notes":0,"controlEvents":0})");
    // ppq comes from summary.ppq, not from a hard-coded constant.
    CHECK(QueryJson::summary(ProjectSummary{480, 2, 3, 4, 5}) ==
          R"({"ppq":480,"tracks":2,"clips":3,"notes":4,"controlEvents":5})");
}

TEST_CASE(queryJsonTracksFormatsTrackArrayInProjectOrder) {
    CHECK(QueryJson::tracks({}) == "[]");
    const std::vector<Track> tracks = listTracks(makeMultiProject());
    CHECK(tracks.size() == 2U);
    CHECK(QueryJson::tracks(tracks) ==
          "[" +
          QueryJson::track(tracks[0]) + "," + QueryJson::track(tracks[1]) + "]");
    CHECK(QueryJson::tracks(tracks) ==
          R"([{"id":"t1","name":"Piano","channel":1,"gain":0.5,"pan":-0.25,"mute":true,"solo":false,"route":"master",)"
          R"("instrument":{"id":"builtin.synth","preset":"lead"},"effects":[],"clips":[{"id":"c2","startTick":100,"lengthTicks":1000,)"
          R"("notes":[{"id":"n3","pitch":60,"velocity":100,"channel":1,"startTick":0,"durationTicks":240},)"
          R"({"id":"n4","pitch":64,"velocity":90,"channel":1,"startTick":240,"durationTicks":120}],)"
          R"("controlEvents":[)"
          R"({"id":"e5","tick":0,"type":"control_change","channel":1,"number":7,"value":100},)"
          R"({"id":"e6","tick":10,"type":"program_change","channel":1,"program":3},)"
          R"({"id":"e7","tick":20,"type":"pitch_bend","channel":1,"value":8192},)"
          R"({"id":"e8","tick":30,"type":"poly_pressure","channel":1,"number":60,"value":10},)"
          R"({"id":"e9","tick":40,"type":"channel_pressure","channel":1,"value":20}])"
          R"(,"kind":"midi","sourceId":"","sourceOffsetTicks":0,"gain":1.0,"fadeInTicks":0,"fadeOutTicks":0,"loopEnabled":false,"loopTicks":0}],)"
          R"("automation":[{"id":"a10","parameter":"gain","points":[{"tick":0,"value":1.0},{"tick":480,"value":0.5}]},)"
          R"({"id":"a11","parameter":"pan","points":[{"tick":0,"value":-0.5}]}]},)"
          R"({"id":"t0","name":"Drums","channel":9,"gain":0.75,"pan":0.5,"mute":false,"solo":true,"route":"master",)"
          R"("instrument":{"id":"builtin.drum","preset":"kit"},"effects":[],"clips":[)"
          R"({"id":"c1","startTick":960,"lengthTicks":240,"notes":[],"controlEvents":[])"
          R"(,"kind":"midi","sourceId":"","sourceOffsetTicks":0,"gain":1.0,"fadeInTicks":0,"fadeOutTicks":0,"loopEnabled":false,"loopTicks":0},)"
          R"({"id":"c0","startTick":0,"lengthTicks":480,)"
          R"("notes":[{"id":"n1","pitch":36,"velocity":100,"channel":9,"startTick":0,"durationTicks":120},)"
          R"({"id":"n2","pitch":64,"velocity":80,"channel":9,"startTick":240,"durationTicks":120}],)"
          R"("controlEvents":[{"id":"e13","tick":0,"type":"program_change","channel":9,"program":0},)"
          R"({"id":"e14","tick":100,"type":"control_change","channel":9,"number":64,"value":127}])"
          R"(,"kind":"midi","sourceId":"","sourceOffsetTicks":0,"gain":1.0,"fadeInTicks":0,"fadeOutTicks":0,"loopEnabled":false,"loopTicks":0}],)"
          R"("automation":[{"id":"a21","parameter":"gain","points":[{"tick":0,"value":0.75},{"tick":480,"value":0.5}]},)"
          R"({"id":"a20","parameter":"pan","points":[{"tick":0,"value":-0.25},{"tick":960,"value":0.25}]}]}])");
}

TEST_CASE(queryJsonAutomationFormatsLaneArrayInParameterOrder) {
    CHECK(QueryJson::automation({}) == "[]");
    const Project project = makeMultiProject();
    const auto lanes = *automationOfTrack(project, "t0");
    CHECK(lanes.size() == 2U);
    CHECK(lanes[0].parameter == "gain");
    CHECK(lanes[1].parameter == "pan");
    CHECK(QueryJson::automation(lanes) ==
          R"([{"id":"a21","parameter":"gain","points":[{"tick":0,"value":0.75},{"tick":480,"value":0.5}]},)"
          R"({"id":"a20","parameter":"pan","points":[{"tick":0,"value":-0.25},{"tick":960,"value":0.25}]}])");
    CHECK(QueryJson::automation(*automationOfTrack(project, "t1")) ==
          R"([{"id":"a10","parameter":"gain","points":[{"tick":0,"value":1.0},{"tick":480,"value":0.5}]},)"
          R"({"id":"a11","parameter":"pan","points":[{"tick":0,"value":-0.5}]}])");
    CHECK(QueryJson::automation({}) == "[]");
}

TEST_CASE(queryJsonRunAllEightOpsMatchDirectQueryOutput) {
    static_assert(std::is_base_of_v<std::runtime_error, QueryJsonError>);
    const Project project = makeMultiProject();

    const std::string allQueries = R"(
        {"op":"get_project_summary"},
        {"op":"list_tracks"},
        {"op":"get_track","args":{"trackId":"t0"}},
        {"op":"get_clip","args":{"clipId":"c0"}},
        {"op":"get_clip_notes","args":{"clipId":"c0"}},
        {"op":"get_clip_control_events","args":{"clipId":"c0"}},
        {"op":"get_track_automation","args":{"trackId":"t0"}},
        {"op":"get_timeline"}
    )";
    const std::string expected =
        "[" + QueryJson::summary(summarizeProject(project)) + "," +
        QueryJson::tracks(listTracks(project)) + "," +
        QueryJson::track(*findTrack(project, "t0")) + "," +
        QueryJson::clip(*findClip(project, "c0")) + "," +
        QueryJson::notes(*notesOfClip(project, "c0")) + "," +
        QueryJson::controlEvents(*controlEventsOfClip(project, "c0")) + "," +
        QueryJson::automation(*automationOfTrack(project, "t0")) + "," +
        QueryJson::timeline(timelineOf(project)) + "]";

    const std::string actual = QueryJson::run(project, wrapQueries(allQueries));
    CHECK(actual == expected);
    // The direct shapes agree in content.
    CHECK(actual.find(QueryJson::track(*findTrack(project, "t0"))) != std::string::npos);
    CHECK(actual.find(R"("clips":3,"notes":4,"controlEvents":7)") != std::string::npos);

    // Empty queries -> [], and omitted/empty args are equivalent.
    CHECK(QueryJson::run(project, R"({"schema":1,"queries":[]})") == "[]");
    CHECK(QueryJson::run(project,
                         R"({"schema":1,"queries":[{"op":"get_project_summary","args":{}}]})") ==
          "[" + QueryJson::summary(summarizeProject(project)) + "]");

    // A second run on the same project is byte-identical.
    const std::string queryFile = wrapQueries(allQueries);
    CHECK(QueryJson::run(project, queryFile) == actual);
}

TEST_CASE(queryJsonRunReturnsResultsInQueryOrder) {
    const Project project = makeProject();
    const std::string queries = R"(
        {"op":"get_timeline"},
        {"op":"get_clip_notes","args":{"clipId":"c2"}},
        {"op":"get_project_summary"}
    )";
    const std::string expected =
        "[" + QueryJson::timeline(timelineOf(project)) + "," +
        QueryJson::notes(*notesOfClip(project, "c2")) + "," +
        QueryJson::summary(summarizeProject(project)) + "]";
    CHECK(QueryJson::run(project, wrapQueries(queries)) == expected);
}

TEST_CASE(queryJsonRunDoesNotModifyProject) {
    const Project project = makeMultiProject();
    const Project snapshot = project;
    (void)QueryJson::run(project, wrapQueries(R"(
        {"op":"get_project_summary"},
        {"op":"list_tracks"},
        {"op":"get_track","args":{"trackId":"t1"}},
        {"op":"get_clip","args":{"clipId":"c2"}},
        {"op":"get_clip_notes","args":{"clipId":"c2"}},
        {"op":"get_clip_control_events","args":{"clipId":"c2"}},
        {"op":"get_track_automation","args":{"trackId":"t1"}},
        {"op":"get_timeline"}
    )"));
    CHECK(project == snapshot);
}

TEST_CASE(queryJsonRunIgnoresUnknownTopLevelAndQueryFields) {
    const Project project = makeProject();
    const std::string json =
        R"({"schema":1,"baseVersion":7,"queries":[{"op":"get_project_summary","futureField":true},)"
        R"({"op":"get_track","args":{"trackId":"t1","futureArg":42}}]})";
    CHECK(QueryJson::run(project, json) ==
          "[" + QueryJson::summary(summarizeProject(project)) + "," +
          QueryJson::track(*findTrack(project, "t1")) + "]");
}

namespace {

void expectQueryParseError(std::string_view json, const char* keyword, const char* label) {
    const std::string message = queryError(json);
    if (message.empty()) {
        throw Failure(std::string("expected QueryJsonError for: ") + label);
    }
    if (!hasPrefix(message, "Query JSON: ")) {
        throw Failure(std::string("missing 'Query JSON: ' prefix for: ") + label + " -> " + message);
    }
    if (message.find(keyword) == std::string::npos) {
        throw Failure(std::string("missing '") + keyword + "' for: " + label + " -> " + message);
    }
}

}  // namespace

TEST_CASE(queryJsonRunRejectsBadEnvelope) {
    expectQueryParseError("{ not json", "invalid JSON", "invalid JSON");
    expectQueryParseError("", "invalid JSON", "empty input");
    expectQueryParseError("[]", "root must be an object", "root array");
    expectQueryParseError("null", "root must be an object", "root null");
    expectQueryParseError(R"({"queries":[]})", "schema is required", "missing schema");
    expectQueryParseError(R"({"schema":0,"queries":[]})", "unsupported schema 0", "schema zero");
    expectQueryParseError(R"({"schema":2,"queries":[]})", "unsupported schema 2", "schema two");
    expectQueryParseError(R"({"schema":-1,"queries":[]})", "unsupported schema -1", "schema negative");
    expectQueryParseError(R"({"schema":1.0,"queries":[]})", "schema must be the integer 1",
                          "schema float");
    expectQueryParseError(R"({"schema":"1","queries":[]})", "schema must be the integer 1",
                          "schema string");
    expectQueryParseError(R"({"schema":null,"queries":[]})", "schema must be the integer 1",
                          "schema null");
    expectQueryParseError(R"({"schema":true,"queries":[]})", "schema must be the integer 1",
                          "schema bool");
    expectQueryParseError(R"({"schema":1})", "queries is required", "missing queries");
    expectQueryParseError(R"({"schema":1,"queries":{}})", "queries must be an array",
                          "queries object");
    expectQueryParseError(R"({"schema":1,"queries":"x"})", "queries must be an array",
                          "queries string");
    expectQueryParseError(R"({"schema":1,"queries":null})", "queries must be an array",
                          "queries null");
    // Envelope errors are reported before any query item is examined.
    expectQueryParseError(R"({"schema":2,"queries":[{"op":"bogus"}]})", "unsupported schema 2",
                          "schema checked before queries");
}

TEST_CASE(queryJsonRunRejectsBadQueryItems) {
    expectQueryParseError(wrapQueries("[]"), "queries[0] must be an object", "item array");
    expectQueryParseError(wrapQueries(R"("get_project_summary")"), "queries[0] must be an object",
                          "item string");
    expectQueryParseError(wrapQueries("1"), "queries[0] must be an object", "item number");
    expectQueryParseError(wrapQueries("null"), "queries[0] must be an object", "item null");
    expectQueryParseError(wrapQueries(R"({"op":"get_project_summary"}, 5)"),
                          "queries[1] must be an object", "second item not object");
    expectQueryParseError(wrapQueries(R"({"args":{}})"), "queries[0].op is required",
                          "missing op");
    expectQueryParseError(wrapQueries(R"({"op":5})"), "queries[0].op must be a string",
                          "non-string op");
    expectQueryParseError(wrapQueries(R"({"op":null,"args":{"trackId":"t1"}})"),
                          "queries[0].op must be a string", "null op");
    expectQueryParseError(wrapQueries(R"({"op":"rename_track","args":{"trackId":"t1"}})"),
                          "unknown query op: rename_track", "unknown op");
    expectQueryParseError(wrapQueries(R"({"op":"rename_track","args":{"trackId":"t1"}})"),
                          "queries[0].op", "unknown op context");
    // Unknown op is reported before args are inspected.
    expectQueryParseError(wrapQueries(R"({"op":"rename_track","args":[]})"),
                          "unknown query op: rename_track", "unknown op before bad args");
    expectQueryParseError(wrapQueries(R"({"op":"","args":{}})"), "unknown query op:",
                          "empty op");
    expectQueryParseError(wrapQueries(R"({"op":"Get_Project_Summary"})"),
                          "unknown query op: Get_Project_Summary", "op is case-sensitive");
    expectQueryParseError(wrapQueries(R"({"op":"get_project_summary","args":[]})"),
                          "queries[0].args must be an object", "args array");
    expectQueryParseError(wrapQueries(R"({"op":"get_project_summary","args":null})"),
                          "queries[0].args must be an object", "args null");
    expectQueryParseError(wrapQueries(R"({"op":"get_project_summary","args":"x"})"),
                          "queries[0].args must be an object", "args string");
    expectQueryParseError(wrapQueries(R"({"op":"get_project_summary","args":1})"),
                          "queries[0].args must be an object", "args number");
    expectQueryParseError(wrapQueries(R"({"op":"list_tracks"},{"op":"get_track","args":[]})"),
                          "queries[1].args must be an object", "second item bad args");
}

TEST_CASE(queryJsonRunRejectsMissingOrWrongTypedIdArgs) {
    expectQueryParseError(wrapQueries(R"({"op":"get_track"})"),
                          "queries[0].args.trackId is required", "get_track missing trackId");
    expectQueryParseError(wrapQueries(R"({"op":"get_track","args":{}})"),
                          "queries[0].args.trackId is required", "get_track empty args");
    expectQueryParseError(wrapQueries(R"({"op":"get_track","args":{"trackId":1}})"),
                          "queries[0].args.trackId must be a string", "get_track non-string trackId");
    expectQueryParseError(wrapQueries(R"({"op":"get_track_automation"})"),
                          "queries[0].args.trackId is required",
                          "get_track_automation missing trackId");
    expectQueryParseError(wrapQueries(R"({"op":"get_track_automation","args":{"trackId":null}})"),
                          "queries[0].args.trackId must be a string",
                          "get_track_automation null trackId");
    expectQueryParseError(wrapQueries(R"({"op":"get_clip"})"),
                          "queries[0].args.clipId is required", "get_clip missing clipId");
    expectQueryParseError(wrapQueries(R"({"op":"get_clip_notes","args":{}})"),
                          "queries[0].args.clipId is required", "get_clip_notes missing clipId");
    expectQueryParseError(wrapQueries(R"({"op":"get_clip_notes","args":{"clipId":7}})"),
                          "queries[0].args.clipId must be a string",
                          "get_clip_notes non-string clipId");
    expectQueryParseError(wrapQueries(R"({"op":"get_clip_control_events","args":{"clipId":true}})"),
                          "queries[0].args.clipId must be a string",
                          "get_clip_control_events non-string clipId");
    expectQueryParseError(wrapQueries(R"({"op":"get_clip","args":{"clipId":[]}})"),
                          "queries[0].args.clipId must be a string", "get_clip array clipId");
    // Wrong-typed args are reported before ID lookup.
    expectQueryParseError(
        wrapQueries(R"({"op":"get_track","args":{"trackId":"t1"}},)"
                    R"({"op":"get_clip","args":{"clipId":false}})"),
        "queries[1].args.clipId must be a string", "args checked before missing ID");
    expectQueryParseError(
        wrapQueries(R"({"op":"get_track","args":{"trackId":"missing"}},)"
                    R"({"op":"get_clip","args":{"clipId":"missing"}})"),
        "Query JSON: track 'missing' does not exist", "unknown ID before later item");
}

TEST_CASE(queryJsonRunRejectsUnknownIds) {
    expectQueryParseError(wrapQueries(R"({"op":"get_track","args":{"trackId":"nope"}})"),
                          "Query JSON: track 'nope' does not exist", "get_track unknown id");
    expectQueryParseError(wrapQueries(R"({"op":"get_track_automation","args":{"trackId":"c2"}})"),
                          "Query JSON: track 'c2' does not exist",
                          "get_track_automation unknown track id");
    expectQueryParseError(wrapQueries(R"({"op":"get_clip","args":{"clipId":"nope"}})"),
                          "Query JSON: clip 'nope' does not exist", "get_clip unknown id");
    expectQueryParseError(wrapQueries(R"({"op":"get_clip_notes","args":{"clipId":"t1"}})"),
                          "Query JSON: clip 't1' does not exist", "get_clip_notes unknown id");
    expectQueryParseError(
        wrapQueries(R"({"op":"get_clip_control_events","args":{"clipId":"missing"}})"),
        "Query JSON: clip 'missing' does not exist", "get_clip_control_events unknown id");
    // Unknown IDs use the exact message shape (no category confusion).
    CHECK(queryError(wrapQueries(R"({"op":"get_clip","args":{"clipId":"x"}})")) ==
          "Query JSON: clip 'x' does not exist");
    CHECK(queryError(wrapQueries(R"({"op":"get_track","args":{"trackId":"x"}})")) ==
          "Query JSON: track 'x' does not exist");
    // No partial results: an earlier good query does not hide a later failure.
    expectQueryParseError(wrapQueries(R"({"op":"get_project_summary"},)"),
                          "invalid JSON", "trailing comma is invalid JSON");
    expectQueryParseError(
        wrapQueries(R"({"op":"list_tracks"},{"op":"get_clip","args":{"clipId":"missing"}})"),
        "clip 'missing' does not exist", "failure after a valid query");
}

TEST_CASE(queryJsonMarkersFormatsArrayInExactKeyOrder) {
    CHECK(QueryJson::markers({}) == "[]");
    const std::vector<Marker> markers = {
        Marker{"m5", 0, "Intro"},
        Marker{"m6", 960, "Verse"},
    };
    CHECK(QueryJson::markers(markers) ==
          R"([{"id":"m5","tick":0,"name":"Intro"},{"id":"m6","tick":960,"name":"Verse"}])");
    CHECK(QueryJson::markers({Marker{"m10", 0, "A"}}) ==
          R"([{"id":"m10","tick":0,"name":"A"}])");
}

TEST_CASE(queryJsonRunListMarkersMatchesDirectQueryOutput) {
    Project project = makeProject();
    project.markers = {Marker{"m6", 960, "Verse"}, Marker{"m5", 0, "Intro"}};
    const Project snapshot = project;
    const std::string expected = QueryJson::markers(listMarkers(project));
    CHECK(expected ==
          R"([{"id":"m5","tick":0,"name":"Intro"},{"id":"m6","tick":960,"name":"Verse"}])");
    CHECK(QueryJson::run(project, wrapQueries(R"({"op":"list_markers"})")) ==
          "[" + expected + "]");
    // args: {} is equivalent to omitted args; unknown args fields are ignored.
    CHECK(QueryJson::run(project, wrapQueries(R"({"op":"list_markers","args":{}})")) ==
          "[" + expected + "]");
    CHECK(QueryJson::run(project,
                         wrapQueries(R"({"op":"list_markers","args":{"futureArg":42}})")) ==
          "[" + expected + "]");
    CHECK(QueryJson::run(
              project,
              wrapQueries(R"({"op":"get_project_summary"},{"op":"list_markers"})")) ==
          "[" + QueryJson::summary(summarizeProject(project)) + "," + expected + "]");
    CHECK(project == snapshot);

    // A project without markers yields an empty marker array.
    const Project empty = Project{};
    CHECK(QueryJson::run(empty, wrapQueries(R"({"op":"list_markers"})")) == "[[]]");
}

TEST_CASE(queryJsonRunRejectsNonObjectArgsForListMarkers) {
    expectQueryParseError(wrapQueries(R"({"op":"list_markers","args":[]})"),
                          "queries[0].args must be an object", "list_markers args array");
    expectQueryParseError(wrapQueries(R"({"op":"list_markers","args":null})"),
                          "queries[0].args must be an object", "list_markers args null");
    expectQueryParseError(wrapQueries(R"({"op":"list_markers","args":"x"})"),
                          "queries[0].args must be an object", "list_markers args string");
    expectQueryParseError(wrapQueries(R"({"op":"list_markers","args":1})"),
                          "queries[0].args must be an object", "list_markers args number");
}

namespace {

// makeMultiProject() plus two audio sources in project array order (s31 before s30).
// nextId is raised to 32 so the sources are valid against the existing tracks.
Project makeAudioQueryProject() {
    Project project = makeMultiProject();
    project.audioSources = {
        AudioSource{"s31", "kick.wav", 48000, 2, 4800},
        AudioSource{"s30", "hat.wav", 44100, 2, 10},
    };
    project.nextId = 32;
    return project;
}

}  // namespace

TEST_CASE(queryJsonAudioSourcesFormatsArrayInExactKeyOrder) {
    CHECK(QueryJson::audioSources({}) == "[]");
    const std::vector<AudioSource> sources = {
        AudioSource{"s31", "kick.wav", 48000, 2, 4800},
        AudioSource{"s30", "hat.wav", 44100, 2, 10},
    };
    CHECK(QueryJson::audioSources(sources) ==
          R"([{"id":"s31","path":"kick.wav","sampleRate":48000,"channels":2,"frameCount":4800},)"
          R"({"id":"s30","path":"hat.wav","sampleRate":44100,"channels":2,"frameCount":10}])");
    CHECK(QueryJson::audioSources({AudioSource{"s5", "", 1, 2, 0}}) ==
          R"([{"id":"s5","path":"","sampleRate":1,"channels":2,"frameCount":0}])");
}

TEST_CASE(queryJsonRunListAudioSourcesMatchesDirectQueryOutput) {
    const Project project = makeAudioQueryProject();
    const Project snapshot = project;
    const std::string expected = QueryJson::audioSources(listAudioSources(project));
    CHECK(expected ==
          R"([{"id":"s31","path":"kick.wav","sampleRate":48000,"channels":2,"frameCount":4800},)"
          R"({"id":"s30","path":"hat.wav","sampleRate":44100,"channels":2,"frameCount":10}])");
    CHECK(QueryJson::run(project, wrapQueries(R"({"op":"list_audio_sources"})")) ==
          "[" + expected + "]");
    // args: {} is equivalent to omitted args; unknown args fields are ignored.
    CHECK(QueryJson::run(project, wrapQueries(R"({"op":"list_audio_sources","args":{}})")) ==
          "[" + expected + "]");
    CHECK(QueryJson::run(project, wrapQueries(R"({"op":"list_audio_sources","args":{"futureArg":42}})")) ==
          "[" + expected + "]");
    CHECK(project == snapshot);

    // A project without sources yields an empty array; s ids are not sorted like markers.
    CHECK(QueryJson::run(Project{}, wrapQueries(R"({"op":"list_audio_sources"})")) == "[[]]");
    CHECK(QueryJson::run(makeProject(), wrapQueries(R"({"op":"list_audio_sources"})")) == "[[]]");
}

TEST_CASE(queryJsonRunListAudioSourcesResultPosition) {
    const Project project = makeAudioQueryProject();
    const std::string queries = R"(
        {"op":"get_project_summary"},
        {"op":"list_audio_sources"},
        {"op":"get_timeline"},
        {"op":"list_audio_sources","args":{}}
    )";
    const std::string expected =
        "[" + QueryJson::summary(summarizeProject(project)) + "," +
        QueryJson::audioSources(listAudioSources(project)) + "," +
        QueryJson::timeline(timelineOf(project)) + "," +
        QueryJson::audioSources(listAudioSources(project)) + "]";
    CHECK(QueryJson::run(project, wrapQueries(queries)) == expected);
}

TEST_CASE(queryJsonRunRejectsNonObjectArgsForListAudioSources) {
    expectQueryParseError(wrapQueries(R"({"op":"list_audio_sources","args":[]})"),
                          "queries[0].args must be an object", "list_audio_sources args array");
    expectQueryParseError(wrapQueries(R"({"op":"list_audio_sources","args":null})"),
                          "queries[0].args must be an object", "list_audio_sources args null");
    expectQueryParseError(wrapQueries(R"({"op":"list_audio_sources","args":"x"})"),
                          "queries[0].args must be an object", "list_audio_sources args string");
    expectQueryParseError(wrapQueries(R"({"op":"list_audio_sources","args":1})"),
                          "queries[0].args must be an object", "list_audio_sources args number");
    expectQueryParseError(
        wrapQueries(R"({"op":"list_markers"},{"op":"list_audio_sources","args":[]})"),
        "queries[1].args must be an object", "list_audio_sources bad args in second item");
}

TEST_CASE(queryJsonSummaryOmitsAudioSourcesCount) {
    const Project project = makeAudioQueryProject();
    const ProjectSummary summary = summarizeProject(project);
    CHECK(summary.audioSources == 2U);
    // The summary shape is unchanged: no audioSources key.
    const std::string summaryText = QueryJson::summary(summary);
    CHECK(summaryText.find("audioSources") == std::string::npos);
    CHECK(summaryText == R"({"ppq":960,"tracks":2,"clips":3,"notes":4,"controlEvents":7})");
    CHECK(QueryJson::showLine(summary) ==
          "ppq=960 tracks=2 clips=3 notes=4 controlEvents=7");
    CHECK(QueryJson::run(project, wrapQueries(R"({"op":"get_project_summary"})")) ==
          "[" + summaryText + "]");
}

namespace {

Effect effectForQuery(const std::string& id, EffectKind kind, bool enabled,
                      std::vector<EffectParameter> overrides = {}) {
    Effect effect;
    effect.id = id;
    effect.kind = kind;
    effect.enabled = enabled;
    for (const EffectParameterSpec& spec : effectParameterSpecs(kind)) {
        double value = spec.defaultValue;
        for (const EffectParameter& entry : overrides) {
            if (entry.name == spec.name) value = entry.value;
        }
        effect.parameters.push_back(EffectParameter{std::string(spec.name), value});
    }
    return effect;
}

// makeProject() plus an eq (f12) and a bypassed delay (f13) on t1 so the Track JSON shows
// effect objects between instrument and clips.
Project makeEffectQueryProject() {
    Project project = makeProject();
    project.tracks[0].effects = {
        effectForQuery("f12", EffectKind::Eq, true, {{"lowGainDb", 3.0}, {"midQ", 0.9}}),
        effectForQuery("f13", EffectKind::Delay, false),
    };
    project.nextId = 14;
    return project;
}

}  // namespace

TEST_CASE(queryJsonTracksFormatEffectsInExactKeyOrder) {
    // No effects: the array is empty and still sits between instrument and clips.
    {
        const Track track;
        CHECK(QueryJson::track(track) ==
              R"({"id":"","name":"","channel":0,"gain":1.0,"pan":0.0,"mute":false,"solo":false,"route":"master",)"
              R"("instrument":{"id":"builtin.synth","preset":"default"},"effects":[],"clips":[],"automation":[]})");
        const Project project = makeProject();
        Track withEmpty = project.tracks[0];
        withEmpty.effects.clear();
        const std::string text = QueryJson::track(withEmpty);
        CHECK(text.find(R"("instrument":{"id":"builtin.synth","preset":"lead"},"effects":[],"clips":[)") !=
              std::string::npos);
    }
    // One effect: keys id, kind, enabled, parameters; parameter keys name, value.
    {
        Track track;
        track.id = "t1";
        track.name = "Piano";
        track.effects = {effectForQuery("f12", EffectKind::Eq, true,
                                        {{"highFreqHz", 6000.0}, {"lowGainDb", 3.0}, {"midQ", 0.9}})};
        const std::string expectedEffect =
            R"({"id":"f12","kind":"eq","enabled":true,"parameters":[)"
            R"({"name":"highFreqHz","value":6000.0},)"
            R"({"name":"highGainDb","value":0.0},)"
            R"({"name":"lowFreqHz","value":120.0},)"
            R"({"name":"lowGainDb","value":3.0},)"
            R"({"name":"midFreqHz","value":1000.0},)"
            R"({"name":"midGainDb","value":0.0},)"
            R"({"name":"midQ","value":0.9}]})";
        CHECK(QueryJson::track(track) ==
              R"({"id":"t1","name":"Piano","channel":0,"gain":1.0,"pan":0.0,"mute":false,"solo":false,"route":"master",)"
              R"("instrument":{"id":"builtin.synth","preset":"default"},"effects":[)" +
                  expectedEffect +
                  R"(],"clips":[],"automation":[]})");
    }
    // Two effects keep chain order (not sorted by id or kind) and the exact compact shape.
    {
        const Track track = makeEffectQueryProject().tracks[0];
        const std::string eqText =
            R"({"id":"f12","kind":"eq","enabled":true,"parameters":[)"
            R"({"name":"highFreqHz","value":6000.0},)"
            R"({"name":"highGainDb","value":0.0},)"
            R"({"name":"lowFreqHz","value":120.0},)"
            R"({"name":"lowGainDb","value":3.0},)"
            R"({"name":"midFreqHz","value":1000.0},)"
            R"({"name":"midGainDb","value":0.0},)"
            R"({"name":"midQ","value":0.9}]})";
        const std::string delayText =
            R"({"id":"f13","kind":"delay","enabled":false,"parameters":[)"
            R"({"name":"delayMs","value":250.0},)"
            R"({"name":"feedback","value":0.3},)"
            R"({"name":"mix","value":0.5}]})";
        const std::string text = QueryJson::track(track);
        CHECK(text ==
              R"({"id":"t1","name":"Piano","channel":1,"gain":0.5,"pan":-0.25,"mute":true,"solo":false,"route":"master",)"
              R"("instrument":{"id":"builtin.synth","preset":"lead"},"effects":[)" +
                  eqText + "," + delayText +
                  R"(],"clips":[)"
                  R"({"id":"c2","startTick":100,"lengthTicks":1000,)"
                  R"("notes":[{"id":"n3","pitch":60,"velocity":100,"channel":1,"startTick":0,"durationTicks":240},)"
                  R"({"id":"n4","pitch":64,"velocity":90,"channel":1,"startTick":240,"durationTicks":120}],)"
                  R"("controlEvents":[)"
                  R"({"id":"e5","tick":0,"type":"control_change","channel":1,"number":7,"value":100},)"
                  R"({"id":"e6","tick":10,"type":"program_change","channel":1,"program":3},)"
                  R"({"id":"e7","tick":20,"type":"pitch_bend","channel":1,"value":8192},)"
                  R"({"id":"e8","tick":30,"type":"poly_pressure","channel":1,"number":60,"value":10},)"
                  R"({"id":"e9","tick":40,"type":"channel_pressure","channel":1,"value":20}])"
                  R"(,"kind":"midi","sourceId":"","sourceOffsetTicks":0,"gain":1.0,"fadeInTicks":0,"fadeOutTicks":0,"loopEnabled":false,"loopTicks":0}],)"
                  R"("automation":[)"
                  R"({"id":"a10","parameter":"gain","points":[{"tick":0,"value":1.0},{"tick":480,"value":0.5}]},)"
                  R"({"id":"a11","parameter":"pan","points":[{"tick":0,"value":-0.5}]}]})");
        // Instrument comes before effects, effects before clips.
        const std::size_t instrumentPos = text.find(R"("instrument":)");
        const std::size_t effectsPos = text.find(R"("effects":)");
        const std::size_t clipsPos = text.find(R"("clips":)");
        CHECK(instrumentPos < effectsPos);
        CHECK(effectsPos < clipsPos);
        // Shortest value forms match nlohmann's default dump: 6000.0, 0.0, 120.0, 0.9.
        CHECK(eqText.find("\"value\":6000.0") != std::string::npos);
        CHECK(eqText.find("\"value\":0.0") != std::string::npos);
        CHECK(eqText.find("\"value\":120.0") != std::string::npos);
    }
    // All four kinds serialize with the expected kind string.
    {
        Track track;
        track.effects = {
            effectForQuery("f1", EffectKind::Eq, true),
            effectForQuery("f2", EffectKind::Compressor, false),
            effectForQuery("f3", EffectKind::Delay, true),
            effectForQuery("f4", EffectKind::Reverb, false),
        };
        const std::string text = QueryJson::track(track);
        CHECK(text.find(R"({"id":"f1","kind":"eq","enabled":true,"parameters":[)") != std::string::npos);
        CHECK(text.find(R"({"id":"f2","kind":"compressor","enabled":false,"parameters":[)") != std::string::npos);
        CHECK(text.find(R"({"id":"f3","kind":"delay","enabled":true,"parameters":[)") != std::string::npos);
        CHECK(text.find(R"({"id":"f4","kind":"reverb","enabled":false,"parameters":[)") != std::string::npos);
        // Value 0.70710678 is printed in shortest form without lying about precision.
        const Effect eq = effectForQuery("f1", EffectKind::Eq, true);
        CHECK(text.find(R"({"name":"midQ","value":0.70710678})") != std::string::npos);
        CHECK(eq.parameters.back().value == 0.70710678);
    }
}

TEST_CASE(queryJsonRunListTracksAndGetTrackIncludeEffects) {
    const Project project = makeEffectQueryProject();
    const Project snapshot = project;
    const std::string trackText = QueryJson::track(project.tracks[0]);
    CHECK(trackText ==
          R"({"id":"t1","name":"Piano","channel":1,"gain":0.5,"pan":-0.25,"mute":true,"solo":false,"route":"master",)"
          R"("instrument":{"id":"builtin.synth","preset":"lead"},"effects":[)"
          R"({"id":"f12","kind":"eq","enabled":true,"parameters":[)"
          R"({"name":"highFreqHz","value":6000.0},)"
          R"({"name":"highGainDb","value":0.0},)"
          R"({"name":"lowFreqHz","value":120.0},)"
          R"({"name":"lowGainDb","value":3.0},)"
          R"({"name":"midFreqHz","value":1000.0},)"
          R"({"name":"midGainDb","value":0.0},)"
          R"({"name":"midQ","value":0.9}]},)"
          R"({"id":"f13","kind":"delay","enabled":false,"parameters":[)"
          R"({"name":"delayMs","value":250.0},)"
          R"({"name":"feedback","value":0.3},)"
          R"({"name":"mix","value":0.5}]}],)"
          R"("clips":[)"
          R"({"id":"c2","startTick":100,"lengthTicks":1000,)"
          R"("notes":[{"id":"n3","pitch":60,"velocity":100,"channel":1,"startTick":0,"durationTicks":240},)"
          R"({"id":"n4","pitch":64,"velocity":90,"channel":1,"startTick":240,"durationTicks":120}],)"
          R"("controlEvents":[)"
          R"({"id":"e5","tick":0,"type":"control_change","channel":1,"number":7,"value":100},)"
          R"({"id":"e6","tick":10,"type":"program_change","channel":1,"program":3},)"
          R"({"id":"e7","tick":20,"type":"pitch_bend","channel":1,"value":8192},)"
          R"({"id":"e8","tick":30,"type":"poly_pressure","channel":1,"number":60,"value":10},)"
          R"({"id":"e9","tick":40,"type":"channel_pressure","channel":1,"value":20}])"
          R"(,"kind":"midi","sourceId":"","sourceOffsetTicks":0,"gain":1.0,"fadeInTicks":0,"fadeOutTicks":0,"loopEnabled":false,"loopTicks":0}],)"
          R"("automation":[)"
          R"({"id":"a10","parameter":"gain","points":[{"tick":0,"value":1.0},{"tick":480,"value":0.5}]},)"
          R"({"id":"a11","parameter":"pan","points":[{"tick":0,"value":-0.5}]}]})");
    CHECK(QueryJson::tracks(project.tracks) == "[" + trackText + "]");
    CHECK(QueryJson::run(project, wrapQueries(R"({"op":"get_track","args":{"trackId":"t1"}})")) ==
          "[" + trackText + "]");
    CHECK(QueryJson::run(project, wrapQueries(R"({"op":"list_tracks"})")) ==
          "[" + QueryJson::tracks(project.tracks) + "]");
    // Summary and showLine carry no effect counts.
    const ProjectSummary summary = summarizeProject(project);
    CHECK(QueryJson::showLine(summary) == "ppq=960 tracks=1 clips=1 notes=2 controlEvents=5");
    CHECK(QueryJson::summary(summary) ==
          R"({"ppq":960,"tracks":1,"clips":1,"notes":2,"controlEvents":5})");
    CHECK(QueryJson::run(project, wrapQueries(R"({"op":"get_project_summary"})")) ==
          R"([{"ppq":960,"tracks":1,"clips":1,"notes":2,"controlEvents":5}])");
    CHECK(project == snapshot);

    // makeMultiProject() has no effects: each Track still prints an empty effects array.
    const Project multi = makeMultiProject();
    const std::string multiText = QueryJson::tracks(multi.tracks);
    CHECK(multiText.find(R"("instrument":{"id":"builtin.synth","preset":"lead"},"effects":[],"clips":[)") !=
          std::string::npos);
    CHECK(multiText.find(R"("instrument":{"id":"builtin.drum","preset":"kit"},"effects":[],"clips":[)") !=
          std::string::npos);
    CHECK(multiText.find("f1") == std::string::npos);
}

TEST_CASE(queryJsonRejectsRawNulByte) {
    const Project project = makeProject();
    const std::string valid = wrapQueries(R"({"op":"get_track","args":{"trackId":"t1"}})");
    CHECK(queryError(valid, project).empty());
    CHECK(queryError(valid + "\n", project).empty());
    CHECK(queryError(valid + " \t\n", project).empty());

    std::string nulSuffix = valid;
    nulSuffix.push_back('\0');
    CHECK(queryError(nulSuffix, project) == "Query JSON: invalid JSON: raw NUL byte in input");
    std::string nulGarbage = valid;
    nulGarbage.push_back('\0');
    nulGarbage += "garbage";
    CHECK(queryError(nulGarbage, project) == "Query JSON: invalid JSON: raw NUL byte in input");

    // Plain trailing garbage keeps nlohmann's existing invalid JSON message.
    const std::string garbage = queryError(valid + "garbage", project);
    CHECK(garbage.rfind("Query JSON: invalid JSON: ", 0) == 0);
    CHECK(garbage != "Query JSON: invalid JSON: raw NUL byte in input");

    // A \u0000 escape in an ignored args field still parses; the query runs normally.
    const std::string escaped =
        wrapQueries(R"({"op":"get_project_summary","args":{"note":"a\u0000b"}})");
    CHECK(QueryJson::run(project, escaped) ==
          "[" + QueryJson::summary(summarizeProject(project)) + "]");
}
