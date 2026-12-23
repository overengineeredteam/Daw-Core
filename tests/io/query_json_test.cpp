#include "test_framework.hpp"

#include "daw/core/document.hpp"
#include "daw/core/query.hpp"
#include "daw/io/query_json.hpp"

#include <string>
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

}  // namespace

TEST_CASE(queryJsonRoundTripsThroughTracker) {
    const Project project = makeProject();
    const std::string text = QueryJson::track(*findTrack(project, "t1"));
    CHECK(text ==
          R"({"id":"t1","name":"Piano","channel":1,"gain":0.5,"pan":-0.25,"mute":true,"solo":false,"route":"master",)"
          R"("instrument":{"id":"builtin.synth","preset":"lead"},)"
          R"("clips":[{"id":"c2","startTick":100,"lengthTicks":1000,)"
          R"("notes":[{"id":"n3","pitch":60,"velocity":100,"channel":1,"startTick":0,"durationTicks":240},)"
          R"({"id":"n4","pitch":64,"velocity":90,"channel":1,"startTick":240,"durationTicks":120}],)"
          R"("controlEvents":[)"
          R"({"id":"e5","tick":0,"type":"control_change","channel":1,"number":7,"value":100},)"
          R"({"id":"e6","tick":10,"type":"program_change","channel":1,"program":3},)"
          R"({"id":"e7","tick":20,"type":"pitch_bend","channel":1,"value":8192},)"
          R"({"id":"e8","tick":30,"type":"poly_pressure","channel":1,"number":60,"value":10},)"
          R"({"id":"e9","tick":40,"type":"channel_pressure","channel":1,"value":20}]}],)"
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
          R"("instrument":{"id":"builtin.synth","preset":"default"},"clips":[],"automation":[]})");
}
