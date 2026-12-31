#include "test_framework.hpp"

#include "daw/core/document.hpp"
#include "daw/io/project_json.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <utility>
#include <vector>

using namespace daw::core;
using namespace daw::io;
using namespace daw::test;

namespace {

// Two tracks; IDs are chosen so that the smallest free sequence is 12. Piano holds one
// clip with all control event types plus a gain lane; Bass holds a clip and a pan lane.
Project makeProject() {
    Project project;
    project.nextId = 16;
    project.tempoMap = {
        TempoEvent{0, 500000},
        TempoEvent{960, 600000},
    };
    project.timeSignatures = {
        TimeSignatureEvent{0, 4, 4},
        TimeSignatureEvent{3840, 3, 4},
    };
    project.keySignatures = {
        KeySignatureEvent{0, -2, false},
        KeySignatureEvent{7680, 3, true},
    };

    Track piano;
    piano.id = "t1";
    piano.name = "Piano";
    piano.channel = 1;
    piano.gain = 0.5;
    piano.pan = -0.25;
    piano.mute = true;
    piano.solo = false;
    piano.instrument = Instrument{"builtin.synth", "lead"};
    Clip clip;
    clip.id = "c2";
    clip.startTick = 0;
    clip.lengthTicks = 4096;
    clip.notes = {
        Note{"n3", 60, 100, 0, 0, 960},
        Note{"n4", 62, 90, 1, 960, 480},
        Note{"n5", 64, 80, 2, 960, 480},
    };
    clip.controlEvents = {
        ControlEvent{"e6", 0, ControlEventType::ProgramChange, 2, 0, 0, 5},
        ControlEvent{"e7", 480, ControlEventType::ControlChange, 2, 7, 100, 0},
        ControlEvent{"e8", 720, ControlEventType::PitchBend, 2, 0, 8192, 0},
        ControlEvent{"e9", 840, ControlEventType::PolyPressure, 2, 60, 40, 0},
        ControlEvent{"e10", 900, ControlEventType::ChannelPressure, 2, 0, 50, 0},
    };
    piano.clips.push_back(clip);
    piano.automation = {
        AutomationLane{"a11", "gain", {{0, 0.5}, {1920, 1.0}}},
    };

    Track bass;
    bass.id = "t12";
    bass.name = "Bass";
    bass.channel = 2;
    bass.gain = 1.25;
    bass.pan = 0.75;
    bass.mute = false;
    bass.solo = true;
    bass.instrument = Instrument{"external.sampler", "finger"};
    Clip bassClip;
    bassClip.id = "c13";
    bassClip.startTick = 1920;
    bassClip.lengthTicks = 480;
    bassClip.notes = {
        Note{"n14", 36, 110, 2, 0, 480},
    };
    bass.clips.push_back(bassClip);
    bass.automation = {
        AutomationLane{"a15", "pan", {{1920, -1.0}, {2400, 1.0}}},
    };

    project.tracks = {piano, bass};
    return project;
}

bool loadFails(const std::string& json) {
    try {
        (void)ProjectJson::read(json);
    } catch (const ProjectJsonError&) {
        return true;
    }
    return false;
}

std::string v2Header(
    const std::string& nextId = "20",
    const std::string& tracks = "[]",
    const std::string& keySignatures = "") {
    return "{\"format\":\"daw.project\",\"version\":5,\"ppq\":960,\"nextId\":" + nextId + ","
           "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
           "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}]," +
           keySignatures + "\"tracks\":" + tracks + "}";
}

std::string v2Track(
    const std::string& id,
    const std::string& clips,
    const std::string& automation = "[]") {
    return "{\"id\":\"" + id + "\",\"name\":\"T\",\"channel\":0,\"gain\":1.0,\"pan\":0.0,"
           "\"mute\":false,\"solo\":false,\"route\":\"master\","
           "\"instrument\":{\"id\":\"builtin.synth\",\"preset\":\"default\"},"
           "\"clips\":" + clips + ",\"automation\":" + automation + "}";
}

std::string v2Clip(
    const std::string& id,
    const std::string& startTick,
    const std::string& lengthTicks,
    const std::string& notes = "[]",
    const std::string& controlEvents = "[]") {
    return "{\"id\":\"" + id + "\",\"startTick\":" + startTick + ",\"lengthTicks\":" + lengthTicks +
           ",\"notes\":" + notes + ",\"controlEvents\":" + controlEvents + "}";
}

std::string v2Note(
    const std::string& id,
    const std::string& pitch = "60",
    const std::string& startTick = "0") {
    return "{\"id\":\"" + id + "\",\"pitch\":" + pitch + ",\"velocity\":100,\"channel\":0,"
           "\"startTick\":" + startTick + ",\"durationTicks\":10}";
}

std::string v2Cc(
    const std::string& id,
    const std::string& tick,
    const std::string& type = "control_change",
    const std::string& tail = "\"channel\":0,\"number\":1,\"value\":1") {
    return "{\"id\":\"" + id + "\",\"tick\":" + tick + ",\"type\":\"" + type + "\"," + tail + "}";
}

std::string v2Lane(const std::string& id, const std::string& parameter, const std::string& points = "[]") {
    return "{\"id\":\"" + id + "\",\"parameter\":\"" + parameter + "\",\"points\":" + points + "}";
}

std::string withTrack(const std::string& track) {
    return v2Header("20", "[" + track + "]");
}

bool validTrackJson(const std::string& track) {
    return !loadFails(withTrack(track));
}

bool hasAnyIssue(const Project& project, const std::string& needle) {
    for (const auto& issue : validateProject(project)) {
        if (issue.find(needle) != std::string::npos) return true;
    }
    return false;
}

// Two tracks, each with one note: t1, c2, n3, t4, c5, n6 and nextId 7.
const std::string kV1TwoTracksOneNoteEach =
    "{\"format\":\"daw.project\",\"version\":1,\"ppq\":960,"
    "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
    "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],"
    "\"tracks\":["
    "{\"name\":\"A\",\"notes\":[{\"pitch\":60,\"velocity\":100,\"channel\":0,\"startTick\":0,\"durationTicks\":10}],\"controlEvents\":[]},"
    "{\"name\":\"B\",\"notes\":[{\"pitch\":62,\"velocity\":100,\"channel\":0,\"startTick\":0,\"durationTicks\":10}],\"controlEvents\":[]}"
    "]}";

}  // namespace

// ---- v2 structure, equality, ordering ----

TEST_CASE(v2ProjectCloneEqualsFieldByField) {
    const Project project = makeProject();
    const Project clone = project;
    CHECK(clone == project);
    CHECK(clone.nextId == 16U);
    CHECK(clone.tracks[0].id == "t1");
    CHECK(clone.tracks[0].instrument == (Instrument{"builtin.synth", "lead"}));
    CHECK(clone.tracks[0].clips[0].id == "c2");
    CHECK(clone.tracks[0].clips[0].notes[0].id == "n3");
    CHECK(clone.tracks[0].clips[0].controlEvents[0].id == "e6");
    CHECK(clone.tracks[0].automation[0].id == "a11");
    CHECK(clone.tracks[1].solo);
    CHECK(clone.tracks[1].clips[0].startTick == 1920);
    CHECK(clone.tracks[1].automation[0].points[1].value == 1.0);
}

TEST_CASE(v2DefaultsMatchSpec) {
    const Project project;
    CHECK(project.ppq == 960);
    CHECK(project.nextId == 1U);
    CHECK(project.tempoMap.empty());
    CHECK(project.timeSignatures.empty());
    CHECK(project.keySignatures.empty());
    CHECK(project.tracks.empty());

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
    CHECK(kMaxTick == 0x0FFFFFFF);
}

TEST_CASE(v2ClipSortOrderUsesLexicographicId) {
    Clip a{"c9", 100, 0, {}, {}};
    Clip b{"c10", 100, 0, {}, {}};
    Clip c{"c2", 50, 0, {}, {}};
    std::vector<Clip> clips = {b, a, c};
    sortClips(clips);
    CHECK(clips[0].id == "c2");
    CHECK(clips[1].id == "c10");
    CHECK(clips[2].id == "c9");
    CHECK(clipLess(b, a));
    CHECK(!clipLess(a, b));
}

TEST_CASE(v2AutomationSortOrder) {
    AutomationLane gain{"a1", "gain", {{960, 1.0}, {0, 0.5}}};
    AutomationLane pan{"a2", "pan", {{480, 0.0}}};
    std::vector<AutomationLane> lanes = {pan, gain};
    sortAutomation(lanes);
    sortAutomationPoints(lanes[0].points);
    CHECK(lanes[0].parameter == "gain");
    CHECK(lanes[1].parameter == "pan");
    CHECK(lanes[0].points[0].tick == 0);
    CHECK(lanes[0].points[1].tick == 960);
    CHECK(automationLaneLess(gain, pan));
    CHECK(automationPointLess(AutomationPoint{0, 0.0}, AutomationPoint{1, 0.0}));
}

TEST_CASE(v2SortProjectSortsEveryLevel) {
    Project project;
    project.tracks.resize(1);
    Track& track = project.tracks[0];
    track.clips = {
        Clip{"c10", 100, 0, {Note{"n9", 60, 100, 0, 5, 1}, Note{"n2", 60, 100, 0, 0, 1}}, {}},
        Clip{"c9", 100, 0, {}, {}},
        Clip{"c2", 50, 0, {}, {}},
    };
    track.automation = {
        AutomationLane{"a2", "pan", {{10, 1.0}, {5, 0.0}}},
        AutomationLane{"a1", "gain", {}},
    };
    sortProject(project);
    CHECK(track.clips[0].id == "c2");
    CHECK(track.clips[1].id == "c10");
    CHECK(track.clips[2].id == "c9");
    CHECK(track.clips[1].notes[0].id == "n2");
    CHECK(track.clips[1].notes[1].id == "n9");
    CHECK(track.automation[0].parameter == "gain");
    CHECK(track.automation[1].points[0].tick == 5);
}

// ---- IDs ----

TEST_CASE(v2IdFormatAndParse) {
    CHECK(parseId("t1", IdKind::Track) == (ParsedId{IdKind::Track, 1}));
    CHECK(parseId("c42", IdKind::Clip) == (ParsedId{IdKind::Clip, 42}));
    CHECK(parseId("n999", IdKind::Note) == (ParsedId{IdKind::Note, 999}));
    CHECK(parseId("e7", IdKind::ControlEvent) == (ParsedId{IdKind::ControlEvent, 7}));
    CHECK(parseId("a3", IdKind::AutomationLane) == (ParsedId{IdKind::AutomationLane, 3}));
    CHECK(formatId(IdKind::Track, 1) == "t1");
    CHECK(formatId(IdKind::Clip, 2) == "c2");
    CHECK(formatId(IdKind::Note, 3) == "n3");
    CHECK(formatId(IdKind::ControlEvent, 4) == "e4");
    CHECK(formatId(IdKind::AutomationLane, 5) == "a5");

    CHECK(!parseId("c1", IdKind::Track).has_value());
    CHECK(!parseId("t1", IdKind::Clip).has_value());
    CHECK(!parseId("t1", IdKind::Note).has_value());
    CHECK(!parseId("a1", IdKind::ControlEvent).has_value());
    CHECK(!parseId("", IdKind::Track).has_value());
    CHECK(!parseId("t", IdKind::Track).has_value());
    CHECK(!parseId("t0", IdKind::Track).has_value());
    CHECK(!parseId("t01", IdKind::Track).has_value());
    CHECK(!parseId("t-1", IdKind::Track).has_value());
    CHECK(!parseId("t1a", IdKind::Track).has_value());
    CHECK(!parseId("T1", IdKind::Track).has_value());
    CHECK(!parseId("1", IdKind::Track).has_value());
    // Beyond the 32-bit sequence range.
    CHECK(!parseId("t4294967296", IdKind::Track).has_value());
}

TEST_CASE(v2AllocateIdUsesGlobalCounterAndNeverReuses) {
    Project project;
    CHECK(allocateId(project, IdKind::Track) == "t1");
    CHECK(allocateId(project, IdKind::Clip) == "c2");
    CHECK(allocateId(project, IdKind::Note) == "n3");
    CHECK(allocateId(project, IdKind::Track) == "t4");
    CHECK(allocateId(project, IdKind::Clip) == "c5");
    CHECK(allocateId(project, IdKind::Note) == "n6");
    CHECK(project.nextId == 7U);

    // Removing an object leaves nextId untouched; freed numbers are not reused.
    project.tracks.push_back(Track{});
    project.tracks.back().id = "t4";
    project.tracks.pop_back();
    CHECK(allocateId(project, IdKind::AutomationLane) == "a7");
    CHECK(allocateId(project, IdKind::ControlEvent) == "e8");
    CHECK(project.nextId == 9U);

    // The largest allocatable sequence is kMaxIdSequence - 1; nextId then equals
    // kMaxIdSequence, which is a legal (saveable) state, and the next allocation rejects
    // without changing nextId (docs/data-models.md 17.5).
    project.tempoMap = {TempoEvent{0, 500000}};
    project.timeSignatures = {TimeSignatureEvent{0, 4, 4}};
    project.nextId = kMaxIdSequence - 1;
    CHECK(allocateId(project, IdKind::Track) == "t4294967294");
    CHECK(project.nextId == kMaxIdSequence);
    CHECK(validateProject(project).empty());
    bool threw = false;
    try {
        (void)allocateId(project, IdKind::Track);
    } catch (const std::out_of_range&) {
        threw = true;
    }
    CHECK(threw);
    CHECK(project.nextId == kMaxIdSequence);
}

// ---- validation in core ----

TEST_CASE(v2ValidationAcceptsValidProject) {
    CHECK(validateProject(makeProject()).empty());
}

TEST_CASE(v2ValidationRejectsBadTrackFields) {
    const Project base = makeProject();
    {
        Project project = base;
        project.tracks[0].pan = 1.5;
        CHECK(hasAnyIssue(project, "pan"));
        project.tracks[0].pan = -1.5;
        CHECK(hasAnyIssue(project, "pan"));
    }
    {
        Project project = base;
        project.tracks[0].pan = std::numeric_limits<double>::quiet_NaN();
        CHECK(hasAnyIssue(project, "pan"));
        project.tracks[0].pan = 1.0;
        CHECK(validateProject(project).empty());
        project.tracks[0].pan = -1.0;
        CHECK(validateProject(project).empty());
    }
    {
        Project project = base;
        project.tracks[0].gain = std::numeric_limits<double>::infinity();
        CHECK(hasAnyIssue(project, "gain"));
        project.tracks[0].gain = -std::numeric_limits<double>::infinity();
        CHECK(hasAnyIssue(project, "gain"));
        project.tracks[0].gain = std::numeric_limits<double>::quiet_NaN();
        CHECK(hasAnyIssue(project, "gain"));
    }
    {
        Project project = base;
        project.tracks[0].route = "bus1";
        CHECK(hasAnyIssue(project, "route"));
    }
    {
        Project project = base;
        project.tracks[0].name = "";
        CHECK(hasAnyIssue(project, "name"));
    }
    {
        Project project = base;
        project.tracks[0].channel = 16;
        CHECK(hasAnyIssue(project, "channel"));
        project.tracks[0].channel = -1;
        CHECK(hasAnyIssue(project, "channel"));
    }
    {
        Project project = base;
        project.tracks[0].instrument.id = "";
        CHECK(hasAnyIssue(project, "instrument"));
        project.tracks[0].instrument.id = "builtin.synth";
        project.tracks[0].instrument.preset = "";
        CHECK(hasAnyIssue(project, "instrument"));
    }
}

TEST_CASE(v2ValidationRejectsBadClipFields) {
    const Project base = makeProject();
    {
        Project project = base;
        project.tracks[0].clips[0].startTick = -1;
        CHECK(hasAnyIssue(project, "startTick"));
    }
    {
        Project project = base;
        project.tracks[0].clips[0].startTick = kMaxTick + 1;
        CHECK(hasAnyIssue(project, "startTick"));
    }
    {
        Project project = base;
        project.tracks[0].clips[0].lengthTicks = -1;
        CHECK(hasAnyIssue(project, "lengthTicks"));
    }
    {
        Project project = base;
        project.tracks[0].clips[0].startTick = kMaxTick - 10;
        project.tracks[0].clips[0].lengthTicks = 11;
        CHECK(hasAnyIssue(project, "startTick + lengthTicks"));
    }
    {
        // startTick + lengthTicks == kMaxTick is allowed.
        Project project = base;
        Clip& clip = project.tracks[0].clips[0];
        clip.startTick = kMaxTick - 10;
        clip.lengthTicks = 10;
        clip.notes.clear();
        clip.controlEvents.clear();
        CHECK(validateProject(project).empty());
    }
}

TEST_CASE(v2ValidationRejectsBadNoteFields) {
    const Project base = makeProject();
    auto withNote = [&](auto mutate) {
        Project project = base;
        mutate(project.tracks[0].clips[0].notes[0]);
        return project;
    };
    CHECK(hasAnyIssue(withNote([](Note& n) { n.pitch = 128; }), "pitch"));
    CHECK(hasAnyIssue(withNote([](Note& n) { n.pitch = -1; }), "pitch"));
    CHECK(hasAnyIssue(withNote([](Note& n) { n.velocity = 0; }), "velocity"));
    CHECK(hasAnyIssue(withNote([](Note& n) { n.velocity = 128; }), "velocity"));
    CHECK(hasAnyIssue(withNote([](Note& n) { n.channel = 16; }), "channel"));
    CHECK(hasAnyIssue(withNote([](Note& n) { n.channel = -1; }), "channel"));
    CHECK(hasAnyIssue(withNote([](Note& n) { n.startTick = -1; }), "startTick"));
    CHECK(hasAnyIssue(withNote([](Note& n) { n.startTick = kMaxTick + 1; }), "startTick"));
    CHECK(hasAnyIssue(withNote([](Note& n) { n.durationTicks = -1; }), "durationTicks"));
    CHECK(hasAnyIssue(withNote([](Note& n) {
        n.startTick = kMaxTick;
        n.durationTicks = 1;
    }), "durationTicks"));
    {
        // clip.startTick + note.startTick + durationTicks just over the limit.
        Project project = base;
        Clip& clip = project.tracks[0].clips[0];
        clip.notes.clear();
        clip.controlEvents.clear();
        clip.startTick = 100;
        clip.lengthTicks = 0;
        clip.notes.push_back(Note{"n3", 60, 100, 0, kMaxTick - 100, 1});
        CHECK(hasAnyIssue(project, "clip.startTick + note.startTick + durationTicks"));
        clip.notes[0].durationTicks = 0;
        CHECK(validateProject(project).empty());
    }
}

TEST_CASE(v2ValidationRejectsBadControlEvents) {
    const Project base = makeProject();
    auto withEvent = [&](const ControlEvent& event) {
        Project project = base;
        Clip& clip = project.tracks[0].clips[0];
        clip.notes.clear();
        clip.controlEvents = {event};
        return project;
    };
    const ControlEvent cc{"e9", 0, ControlEventType::ControlChange, 0, 1, 1, 0};
    CHECK(validateProject(withEvent(cc)).empty());

    {
        ControlEvent e = cc;
        e.number = 128;
        CHECK(hasAnyIssue(withEvent(e), "number"));
        e.number = -1;
        CHECK(hasAnyIssue(withEvent(e), "number"));
        e = cc;
        e.value = 128;
        CHECK(hasAnyIssue(withEvent(e), "value"));
        e.value = -1;
        CHECK(hasAnyIssue(withEvent(e), "value"));
        e = cc;
        e.channel = 16;
        CHECK(hasAnyIssue(withEvent(e), "channel"));
        e.channel = -1;
        CHECK(hasAnyIssue(withEvent(e), "channel"));
        e = cc;
        e.tick = -1;
        CHECK(hasAnyIssue(withEvent(e), "tick"));
        e.tick = kMaxTick + 1;
        CHECK(hasAnyIssue(withEvent(e), "tick"));
    }
    {
        ControlEvent e{"e9", 0, ControlEventType::ProgramChange, 0, 0, 0, 127};
        CHECK(validateProject(withEvent(e)).empty());
        e.program = 128;
        CHECK(hasAnyIssue(withEvent(e), "program"));
        e.program = -1;
        CHECK(hasAnyIssue(withEvent(e), "program"));
    }
    {
        ControlEvent e{"e9", 0, ControlEventType::PitchBend, 0, 0, 16383, 0};
        CHECK(validateProject(withEvent(e)).empty());
        e.value = 16384;
        CHECK(hasAnyIssue(withEvent(e), "value"));
        e.value = -1;
        CHECK(hasAnyIssue(withEvent(e), "value"));
    }
    {
        ControlEvent e{"e9", 0, ControlEventType::PolyPressure, 0, 127, 127, 0};
        CHECK(validateProject(withEvent(e)).empty());
        e.number = 128;
        CHECK(hasAnyIssue(withEvent(e), "number"));
        e.number = 60;
        e.value = 128;
        CHECK(hasAnyIssue(withEvent(e), "value"));
    }
    {
        ControlEvent e{"e9", 0, ControlEventType::ChannelPressure, 0, 0, 127, 0};
        CHECK(validateProject(withEvent(e)).empty());
        e.value = 128;
        CHECK(hasAnyIssue(withEvent(e), "value"));
    }
    {
        // clip.startTick + event.tick exactly at the limit is allowed.
        Project project = base;
        Clip& clip = project.tracks[0].clips[0];
        clip.notes.clear();
        clip.startTick = kMaxTick - 5;
        clip.lengthTicks = 0;
        clip.controlEvents = {ControlEvent{"e9", 5, ControlEventType::ChannelPressure, 0, 0, 1, 0}};
        CHECK(validateProject(project).empty());
        clip.controlEvents[0].tick = 6;
        CHECK(hasAnyIssue(project, "clip.startTick + event.tick"));
    }
}

TEST_CASE(v2ValidationRejectsBadAutomation) {
    const Project base = makeProject();
    {
        Project project = base;
        project.tracks[0].automation[0].parameter = "volume";
        CHECK(hasAnyIssue(project, "parameter"));
    }
    {
        Project project = base;
        project.tracks[0].automation[0].points[0].value = std::numeric_limits<double>::quiet_NaN();
        CHECK(hasAnyIssue(project, "value"));
        project.tracks[0].automation[0].points[0].value = std::numeric_limits<double>::infinity();
        CHECK(hasAnyIssue(project, "value"));
        project.tracks[0].automation[0].points[0].value = -std::numeric_limits<double>::infinity();
        CHECK(hasAnyIssue(project, "value"));
    }
    {
        Project project = base;
        project.tracks[0].automation[0].points[0].tick = -1;
        CHECK(hasAnyIssue(project, "tick"));
        project.tracks[0].automation[0].points[0].tick = kMaxTick + 1;
        CHECK(hasAnyIssue(project, "tick"));
    }
}

TEST_CASE(v2ValidationRejectsUnsortedArrays) {
    const Project base = makeProject();
    {
        Project project = base;
        auto& notes = project.tracks[0].clips[0].notes;
        std::swap(notes[0], notes[1]);
        CHECK(hasAnyIssue(project, "notes"));
    }
    {
        Project project = base;
        project.tracks[0].clips[0].notes = {
            Note{"n1", 60, 90, 0, 0, 10},
            Note{"n2", 60, 100, 0, 0, 10},  // higher velocity at the same key
        };
        CHECK(hasAnyIssue(project, "notes"));
    }
    {
        Project project = base;
        project.tracks[0].clips[0].notes = {
            Note{"n1", 60, 100, 1, 0, 10},
            Note{"n2", 60, 100, 0, 0, 10},  // lower channel at the same key
        };
        CHECK(hasAnyIssue(project, "notes"));
    }
    {
        Project project = base;
        project.tracks[0].clips[0].notes = {
            Note{"n1", 60, 100, 0, 0, 20},
            Note{"n2", 60, 100, 0, 0, 10},  // shorter duration at the same key
        };
        CHECK(hasAnyIssue(project, "notes"));
    }
    {
        Project project = base;
        project.tracks[0].clips[0].notes = {
            Note{"n1", 62, 100, 0, 0, 10},
            Note{"n2", 60, 100, 0, 0, 10},  // lower pitch at the same start
        };
        CHECK(hasAnyIssue(project, "notes"));
    }
    {
        Project project = base;
        Clip& clip = project.tracks[0].clips[0];
        clip.notes.clear();
        clip.controlEvents = {
            ControlEvent{"e1", 0, ControlEventType::ChannelPressure, 0, 0, 1, 0},
            ControlEvent{"e2", 0, ControlEventType::ControlChange, 0, 1, 1, 0},  // wrong type order
        };
        CHECK(hasAnyIssue(project, "controlEvents"));
    }
    {
        Project project = base;
        Clip& clip = project.tracks[0].clips[0];
        clip.notes.clear();
        clip.controlEvents = {
            ControlEvent{"e1", 10, ControlEventType::ControlChange, 0, 1, 1, 0},
            ControlEvent{"e2", 5, ControlEventType::ControlChange, 0, 1, 1, 0},
        };
        CHECK(hasAnyIssue(project, "controlEvents"));
    }
    {
        Project project = base;
        project.tracks[0].clips.push_back(Clip{"c3", 0, 0, {}, {}});  // c2 must precede c3
        CHECK(hasAnyIssue(project, "clips"));
    }
    {
        Project project = base;
        project.tracks[0].clips = {Clip{"c2", 100, 0, {}, {}}, Clip{"c3", 50, 0, {}, {}}};
        CHECK(hasAnyIssue(project, "clips"));
    }
    {
        Project project = base;
        // "c10" sorts before "c9": c2, c10, c9 is canonical; swapping c10 and c9 breaks it.
        project.tracks[0].clips = {
            Clip{"c10", 100, 0, {}, {}},
            Clip{"c9", 100, 0, {}, {}},
        };
        CHECK(validateProject(project).empty());
        std::swap(project.tracks[0].clips[0], project.tracks[0].clips[1]);
        CHECK(hasAnyIssue(project, "clips"));
    }
    {
        Project project = base;
        project.tracks[0].automation = {
            AutomationLane{"a1", "pan", {{0, 0.0}}},
            AutomationLane{"a2", "gain", {{0, 0.0}}},  // gain must come before pan
        };
        CHECK(hasAnyIssue(project, "automation"));
    }
    {
        Project project = base;
        project.tracks[0].automation[0].points = {{100, 1.0}, {10, 0.5}};
        CHECK(hasAnyIssue(project, "points"));
    }
}

TEST_CASE(v2ValidationChecksTimeline) {
    {
        Project project = makeProject();
        project.tempoMap.front().tick = 1;
        CHECK(!validateProject(project).empty());
    }
    {
        Project project = makeProject();
        project.tempoMap.clear();
        CHECK(!validateProject(project).empty());
    }
    {
        Project project = makeProject();
        project.tempoMap[1].tick = 0;
        CHECK(!validateProject(project).empty());
    }
    {
        Project project = makeProject();
        project.tempoMap[0].microsecondsPerQuarter = 0;
        CHECK(!validateProject(project).empty());
    }
    {
        Project project = makeProject();
        project.tempoMap[0].microsecondsPerQuarter = 0x1000000;
        CHECK(!validateProject(project).empty());
    }
    {
        Project project = makeProject();
        project.timeSignatures[0].numerator = 0;
        CHECK(!validateProject(project).empty());
    }
    {
        Project project = makeProject();
        project.timeSignatures[0].denominator = 3;
        CHECK(!validateProject(project).empty());
    }
    {
        Project project = makeProject();
        project.timeSignatures[0].denominator = 65536;
        CHECK(!validateProject(project).empty());
    }
    {
        Project project = makeProject();
        project.keySignatures[0].sharpsFlats = 8;
        CHECK(!validateProject(project).empty());
    }
    {
        Project project = makeProject();
        project.keySignatures[0].sharpsFlats = -8;
        CHECK(!validateProject(project).empty());
    }
    {
        Project project = makeProject();
        project.keySignatures = {};
        CHECK(validateProject(project).empty());
    }
}

TEST_CASE(v2ValidationChecksIdsAndNextId) {
    {
        Project project = makeProject();
        project.tracks[1].id = "t1";  // duplicate track ID
        CHECK(hasAnyIssue(project, "duplicate"));
    }
    {
        Project project = makeProject();
        project.tracks[0].clips[0].id = "c5";  // same sequence as the Bass clip
        CHECK(hasAnyIssue(project, "duplicate"));
    }
    {
        Project project = makeProject();
        project.tracks[0].id = "c1";  // prefix does not match object kind
        CHECK(hasAnyIssue(project, "invalid ID"));
    }
    {
        Project project = makeProject();
        project.tracks[0].clips[0].notes[0].id = "c3";
        CHECK(hasAnyIssue(project, "invalid ID"));
    }
    {
        Project project = makeProject();
        project.tracks[0].automation[0].id = "l6";
        CHECK(hasAnyIssue(project, "invalid ID"));
    }
    {
        Project project = makeProject();
        project.tracks[0].id = "t01";
        CHECK(hasAnyIssue(project, "invalid ID"));
    }
    {
        Project project = makeProject();
        project.tracks[0].id = "t";
        CHECK(hasAnyIssue(project, "invalid ID"));
    }
    {
        Project project = makeProject();
        project.tracks[0].id = "";
        CHECK(hasAnyIssue(project, "empty"));
    }
    {
        Project project = makeProject();
        project.nextId = 2;  // smaller than the largest sequence (15)
        CHECK(hasAnyIssue(project, "nextId"));
    }
    {
        Project project = makeProject();
        project.nextId = 0;
        CHECK(hasAnyIssue(project, "nextId"));
    }
    {
        // Equal to the largest sequence is also invalid: nextId must be strictly larger.
        Project project = makeProject();
        project.nextId = 15;
        CHECK(hasAnyIssue(project, "nextId"));
    }
    {
        Project project = makeProject();
        project.nextId = kMaxIdSequence;
        CHECK(validateProject(project).empty());
        project.nextId = kMaxIdSequence + 1;
        CHECK(hasAnyIssue(project, "nextId"));
    }
}

// ---- JSON v2 serialization ----

TEST_CASE(v2JsonFieldOrderIsFixed) {
    const std::string text = ProjectJson::serialize(makeProject());
    const std::string prefix =
        "{\n"
        "  \"format\": \"daw.project\",\n"
        "  \"version\": 5,\n"
        "  \"ppq\": 960,\n"
        "  \"nextId\": 16,\n"
        "  \"tempoMap\": [\n"
        "    { \"tick\": 0, \"microsecondsPerQuarter\": 500000 },\n"
        "    { \"tick\": 960, \"microsecondsPerQuarter\": 600000 }\n"
        "  ],\n"
        "  \"timeSignatures\": [\n"
        "    { \"tick\": 0, \"numerator\": 4, \"denominator\": 4 },\n"
        "    { \"tick\": 3840, \"numerator\": 3, \"denominator\": 4 }\n"
        "  ],\n"
        "  \"keySignatures\": [\n"
        "    { \"tick\": 0, \"sharpsFlats\": -2, \"minor\": false },\n"
        "    { \"tick\": 7680, \"sharpsFlats\": 3, \"minor\": true }\n"
        "  ],\n"
        "  \"markers\": [\n"
        "  ],\n"
        "  \"audioSources\": [\n"
        "  ],\n"
        "  \"tracks\": [\n";
    CHECK(text.rfind(prefix, 0) == 0);

    const auto pos = [&](const std::string& needle) { return text.find(needle); };
    CHECK(pos("\"format\"") < pos("\"version\""));
    CHECK(pos("\"version\"") < pos("\"ppq\""));
    CHECK(pos("\"ppq\"") < pos("\"nextId\""));
    CHECK(pos("\"nextId\"") < pos("\"tempoMap\""));
    CHECK(pos("\"tempoMap\"") < pos("\"timeSignatures\""));
    CHECK(pos("\"timeSignatures\"") < pos("\"keySignatures\""));
    CHECK(pos("\"keySignatures\"") < pos("\"markers\""));
    CHECK(pos("\"markers\"") < pos("\"audioSources\""));
    CHECK(pos("\"audioSources\"") < pos("\"tracks\""));

    const auto trackPos = text.find("\"id\": \"t1\"");
    CHECK(trackPos != std::string::npos);
    CHECK(pos("\"id\": \"t1\"") < pos("\"name\": \"Piano\""));
    CHECK(pos("\"name\": \"Piano\"") < pos("\"channel\": 1"));
    CHECK(pos("\"channel\": 1") < pos("\"gain\": 0.5"));
    CHECK(pos("\"gain\": 0.5") < pos("\"pan\": -0.25"));
    CHECK(pos("\"pan\": -0.25") < pos("\"mute\": true"));
    CHECK(pos("\"mute\": true") < pos("\"solo\": false"));
    CHECK(pos("\"solo\": false") < pos("\"route\": \"master\""));
    CHECK(pos("\"route\": \"master\"") < pos("\"instrument\": { \"id\": \"builtin.synth\", \"preset\": \"lead\" }"));
    CHECK(pos("\"instrument\": { \"id\": \"builtin.synth\", \"preset\": \"lead\" }") <
          text.find("\"effects\": [],", trackPos));
    CHECK(text.find("\"effects\": [],", trackPos) < text.find("\"clips\": [", trackPos));
    CHECK(text.find("\"clips\": [", trackPos) < text.find("\"automation\": [", trackPos));

    const auto clipPos = text.find("\"id\": \"c2\"");
    CHECK(clipPos != std::string::npos);
    CHECK(clipPos < text.find("\"startTick\": 0", clipPos));
    CHECK(text.find("\"startTick\": 0", clipPos) < text.find("\"lengthTicks\": 4096", clipPos));
    CHECK(text.find("\"lengthTicks\": 4096", clipPos) < text.find("\"notes\": [", clipPos));
    CHECK(text.find("\"notes\": [", clipPos) < text.find("\"controlEvents\": [", clipPos));
    CHECK(text.find("\"controlEvents\": [", clipPos) <
          text.find("\"kind\": \"midi\"", clipPos));
    CHECK(text.find("\"kind\": \"midi\"", clipPos) <
          text.find("\"sourceId\": \"\"", clipPos));
    CHECK(text.find("\"sourceId\": \"\"", clipPos) <
          text.find("\"sourceOffsetTicks\": 0", clipPos));
    CHECK(text.find("\"sourceOffsetTicks\": 0", clipPos) <
          text.find("\"gain\": 1.0", clipPos));
    CHECK(text.find("\"gain\": 1.0", clipPos) < text.find("\"fadeInTicks\": 0", clipPos));
    CHECK(text.find("\"fadeInTicks\": 0", clipPos) < text.find("\"fadeOutTicks\": 0", clipPos));
    CHECK(text.find("\"fadeOutTicks\": 0", clipPos) <
          text.find("\"loopEnabled\": false", clipPos));
    CHECK(text.find("\"loopEnabled\": false", clipPos) <
          text.find("\"loopTicks\": 0", clipPos));

    CHECK(text.find("{ \"id\": \"n3\", \"pitch\": 60, \"velocity\": 100, \"channel\": 0, \"startTick\": 0, \"durationTicks\": 960 }") != std::string::npos);
    CHECK(text.find("{ \"id\": \"n4\", \"pitch\": 62, \"velocity\": 90, \"channel\": 1, \"startTick\": 960, \"durationTicks\": 480 }") != std::string::npos);
    CHECK(text.find("{ \"id\": \"e6\", \"tick\": 0, \"type\": \"program_change\", \"channel\": 2, \"program\": 5 }") != std::string::npos);
    CHECK(text.find("{ \"id\": \"e7\", \"tick\": 480, \"type\": \"control_change\", \"channel\": 2, \"number\": 7, \"value\": 100 }") != std::string::npos);
    CHECK(text.find("{ \"id\": \"e8\", \"tick\": 720, \"type\": \"pitch_bend\", \"channel\": 2, \"value\": 8192 }") != std::string::npos);
    CHECK(text.find("{ \"id\": \"e9\", \"tick\": 840, \"type\": \"poly_pressure\", \"channel\": 2, \"number\": 60, \"value\": 40 }") != std::string::npos);
    CHECK(text.find("{ \"id\": \"e10\", \"tick\": 900, \"type\": \"channel_pressure\", \"channel\": 2, \"value\": 50 }") != std::string::npos);

    const auto lanePos = text.find("\"id\": \"a11\"");
    CHECK(lanePos != std::string::npos);
    CHECK(lanePos < text.find("\"parameter\": \"gain\"", lanePos));
    CHECK(text.find("\"parameter\": \"gain\"", lanePos) < text.find("\"points\": [", lanePos));
    CHECK(text.find("{ \"tick\": 0, \"value\": 0.5 }", lanePos) != std::string::npos);
    CHECK(text.find("{ \"tick\": 1920, \"value\": 1.0 }", lanePos) != std::string::npos);
}

TEST_CASE(v2JsonRoundTripsAllFields) {
    const Project project = makeProject();
    const std::string text = ProjectJson::serialize(project);
    const LoadResult loaded = ProjectJson::read(text);
    CHECK(loaded.project == project);
    CHECK(loaded.sourceVersion == ProjectJson::kVersion);
    CHECK(ProjectJson::serialize(loaded.project) == text);
}

TEST_CASE(v2JsonRoundTripsDoublesExactly) {
    Project project = makeProject();
    project.tracks[0].gain = 0.1;
    project.tracks[0].pan = -0.3;
    project.tracks[0].automation[0].points[0].value = 1.0 / 3.0;
    project.tracks[0].automation[0].points[1].value = -2.5e-7;
    const std::string text = ProjectJson::serialize(project);
    const LoadResult loaded = ProjectJson::read(text);
    CHECK(loaded.project == project);
    CHECK(loaded.project.tracks[0].gain == 0.1);
    CHECK(loaded.project.tracks[0].automation[0].points[0].value == 1.0 / 3.0);
}

TEST_CASE(v2JsonRoundTripsEmptyTracksAndClips) {
    Project project;
    project.tempoMap = {TempoEvent{0, 500000}};
    project.timeSignatures = {TimeSignatureEvent{0, 4, 4}};
    Track empty;
    empty.id = "t1";
    empty.name = "Empty";
    project.tracks.push_back(empty);
    project.nextId = 2;
    const std::string text = ProjectJson::serialize(project);
    const LoadResult loaded = ProjectJson::read(text);
    CHECK(loaded.project == project);
    CHECK(loaded.project.keySignatures.empty());
    CHECK(loaded.project.tracks[0].clips.empty());
    CHECK(loaded.project.tracks[0].automation.empty());
    CHECK(text.find("\"effects\": [],") != std::string::npos);
    CHECK(text.find("\"clips\": [],") != std::string::npos);
    CHECK(text.find("\"automation\": []") != std::string::npos);

    project.tracks[0].clips.push_back(Clip{"c2", 0, 0, {}, {}});
    project.nextId = 3;
    const std::string text2 = ProjectJson::serialize(project);
    const LoadResult loaded2 = ProjectJson::read(text2);
    CHECK(loaded2.project == project);
    CHECK(loaded2.project.tracks[0].clips[0].notes.empty());
    CHECK(loaded2.project.tracks[0].clips[0].controlEvents.empty());
    CHECK(text2.find("\"notes\": [],\n          \"controlEvents\": [],\n"
                     "          \"kind\": \"midi\",\n") != std::string::npos);
}

TEST_CASE(v2JsonAcceptsOmittedKeySignaturesAndUnknownFields) {
    const std::string json =
        "{\n"
        "  \"format\": \"daw.project\",\n"
        "  \"version\": 5,\n"
        "  \"ppq\": 960,\n"
        "  \"nextId\": 4,\n"
        "  \"extra\": 123,\n"
        "  \"tempoMap\": [ { \"tick\": 0, \"microsecondsPerQuarter\": 500000 } ],\n"
        "  \"timeSignatures\": [ { \"tick\": 0, \"numerator\": 4, \"denominator\": 4 } ],\n"
        "  \"tracks\": [\n"
        "    {\n"
        "      \"id\": \"t1\",\n"
        "      \"name\": \"T\",\n"
        "      \"channel\": 0,\n"
        "      \"gain\": 1.0,\n"
        "      \"pan\": 0.0,\n"
        "      \"mute\": false,\n"
        "      \"solo\": false,\n"
        "      \"route\": \"master\",\n"
        "      \"future\": true,\n"
        "      \"effects\": [],\n"
        "      \"instrument\": { \"id\": \"builtin.synth\", \"preset\": \"default\", \"vendor\": \"x\" },\n"
        "      \"clips\": [\n"
        "        {\n"
        "          \"id\": \"c2\",\n"
        "          \"startTick\": 0,\n"
        "          \"lengthTicks\": 10,\n"
        "          \"unknownClipField\": 1,\n"
        "          \"notes\": [],\n"
        "          \"controlEvents\": [\n"
        "            { \"id\": \"e3\", \"tick\": 0, \"type\": \"control_change\", \"channel\": 0, \"number\": 7, \"value\": 100, \"zzz\": 0 }\n"
        "          ]\n"
        "        }\n"
        "      ],\n"
        "      \"automation\": []\n"
        "    }\n"
        "  ]\n"
        "}\n";
    const LoadResult loaded = ProjectJson::read(json);
    CHECK(loaded.sourceVersion == ProjectJson::kVersion);
    CHECK(loaded.project.tempoMap.size() == 1U);
    CHECK(loaded.project.keySignatures.empty());
    CHECK(loaded.project.tracks.size() == 1U);
    CHECK(loaded.project.tracks[0].name == "T");
    CHECK(loaded.project.tracks[0].clips.size() == 1U);
    CHECK(loaded.project.tracks[0].clips[0].controlEvents.size() == 1U);
    CHECK(loaded.project.tracks[0].clips[0].controlEvents[0].id == "e3");
}

// ---- JSON v2 rejections ----

TEST_CASE(v2JsonRejectsEnvelopeErrors) {
    CHECK(loadFails(
        "{\"format\":\"other\",\"version\":2,\"ppq\":960,\"nextId\":1,"
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],\"tracks\":[]}"));
    CHECK(loadFails(
        "{\"format\":\"daw.project\",\"version\":6,\"ppq\":960,\"nextId\":1,"
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],\"tracks\":[]}"));
    CHECK(loadFails(
        "{\"format\":\"daw.project\",\"version\":0,\"ppq\":960,\"nextId\":1,"
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],\"tracks\":[]}"));
    CHECK(loadFails(
        "{\"format\":\"daw.project\",\"ppq\":960,\"nextId\":1,"
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],\"tracks\":[]}"));
    CHECK(loadFails(
        "{\"version\":2,\"ppq\":960,\"nextId\":1,"
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],\"tracks\":[]}"));
    CHECK(loadFails(
        "{\"format\":\"daw.project\",\"version\":2,\"ppq\":480,\"nextId\":1,"
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],\"tracks\":[]}"));
    CHECK(loadFails("[]"));
    CHECK(loadFails("not json"));
    CHECK(loadFails(""));
    CHECK(loadFails(
        "{\"format\":\"daw.project\",\"version\":2,\"ppq\":960,\"nextId\":1,"
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}]}"));
    CHECK(loadFails(
        "{\"format\":\"daw.project\",\"version\":2,\"ppq\":960,"
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],\"tracks\":[]}"));
    CHECK(loadFails(v2Header("0")));
    CHECK(loadFails(v2Header("-1")));
    CHECK(loadFails(
        "{\"format\":\"daw.project\",\"version\":2,\"ppq\":960,\"nextId\":\"1\","
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],\"tracks\":[]}"));
    CHECK(loadFails(v2Header("1", "[]", "\"keySignatures\":{},")));
    // nextId beyond the 32-bit ID sequence range.
    CHECK(loadFails(v2Header("4294967296")));
    CHECK(!loadFails(v2Header("4294967295")));
}

TEST_CASE(v2JsonRejectsTimelineErrors) {
    const std::string head = "{\"format\":\"daw.project\",\"version\":5,\"ppq\":960,\"nextId\":1,";
    const std::string tail = ",\"tracks\":[]}";
    CHECK(loadFails(head +
        "\"tempoMap\":[],\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}]" + tail));
    CHECK(loadFails(head +
        "\"tempoMap\":[{\"tick\":1,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}]" + tail));
    CHECK(loadFails(head +
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000},"
        "{\"tick\":100,\"microsecondsPerQuarter\":400000},"
        "{\"tick\":50,\"microsecondsPerQuarter\":300000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}]" + tail));
    CHECK(loadFails(head +
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000},"
        "{\"tick\":0,\"microsecondsPerQuarter\":400000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}]" + tail));
    CHECK(loadFails(head +
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":0}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}]" + tail));
    CHECK(loadFails(head +
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":-1}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}]" + tail));
    CHECK(loadFails(head +
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":16777216}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}]" + tail));
    CHECK(loadFails(head +
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],\"timeSignatures\":[]" + tail));
    CHECK(loadFails(head +
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":10,\"numerator\":4,\"denominator\":4}]" + tail));
    CHECK(loadFails(head +
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":0,\"denominator\":4}]" + tail));
    CHECK(loadFails(head +
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":256,\"denominator\":4}]" + tail));
    CHECK(loadFails(head +
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":3}]" + tail));
    CHECK(loadFails(head +
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":65536}]" + tail));
    // denominator 1 is valid (exponent 0)
    CHECK(!loadFails(head +
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":1}]" + tail));
    CHECK(loadFails(head +
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],"
        "\"keySignatures\":[{\"tick\":0,\"sharpsFlats\":8,\"minor\":false}]" + tail));
    CHECK(loadFails(head +
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],"
        "\"keySignatures\":[{\"tick\":0,\"sharpsFlats\":-8,\"minor\":false}]" + tail));
    CHECK(loadFails(head +
        "\"tempoMap\":[{\"tick\":-1,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}]" + tail));
    CHECK(loadFails(head +
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000},"
        "{\"tick\":268435456,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}]" + tail));
    CHECK(loadFails(head +
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],"
        "\"keySignatures\":[{\"tick\":10,\"sharpsFlats\":0,\"minor\":false},"
        "{\"tick\":5,\"sharpsFlats\":0,\"minor\":false}]" + tail));
}

TEST_CASE(v2JsonRejectsV1ShapeTrackInVersion2) {
    // A version 2 track carrying notes/controlEvents but no clips fails for the missing
    // required clips field.
    CHECK(loadFails(
        "{\"format\":\"daw.project\",\"version\":2,\"ppq\":960,\"nextId\":4,"
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],"
        "\"tracks\":[{\"id\":\"t1\",\"name\":\"T\",\"channel\":0,\"gain\":1.0,\"pan\":0.0,"
        "\"mute\":false,\"solo\":false,\"route\":\"master\","
        "\"instrument\":{\"id\":\"builtin.synth\",\"preset\":\"default\"},"
        "\"automation\":[],"
        "\"notes\":[{\"id\":\"n2\",\"pitch\":60,\"velocity\":100,\"channel\":0,\"startTick\":0,\"durationTicks\":10}],"
        "\"controlEvents\":[]}]}"));

    CHECK(validTrackJson(v2Track("t1", "[]")));
    CHECK(loadFails(v2Header("2",
        "[{\"id\":\"t1\",\"name\":\"T\",\"channel\":0,\"gain\":1.0,\"pan\":0.0,"
        "\"mute\":false,\"solo\":false,\"route\":\"master\","
        "\"instrument\":{\"id\":\"builtin.synth\",\"preset\":\"default\"},\"clips\":[]}]")));
    CHECK(loadFails(v2Header("2",
        "[{\"id\":\"t1\",\"name\":\"T\",\"channel\":0,\"gain\":1.0,\"pan\":0.0,"
        "\"mute\":false,\"solo\":false,\"route\":\"master\",\"clips\":[],\"automation\":[]}]")));
    CHECK(loadFails(v2Header("2",
        "[{\"name\":\"T\",\"channel\":0,\"gain\":1.0,\"pan\":0.0,"
        "\"mute\":false,\"solo\":false,\"route\":\"master\","
        "\"instrument\":{\"id\":\"builtin.synth\",\"preset\":\"default\"},\"clips\":[],\"automation\":[]}]")));
    CHECK(loadFails(v2Header("2",
        "[{\"id\":\"t1\",\"channel\":0,\"gain\":1.0,\"pan\":0.0,"
        "\"mute\":false,\"solo\":false,\"route\":\"master\","
        "\"instrument\":{\"id\":\"builtin.synth\",\"preset\":\"default\"},\"clips\":[],\"automation\":[]}]")));
}

TEST_CASE(v2JsonRejectsInvalidTrackValues) {
    const auto trackWith = [](const std::string& fields) {
        return "{\"id\":\"t1\"," + fields + ",\"clips\":[],\"automation\":[]}";
    };
    CHECK(validTrackJson(v2Track("t1", "[]")));
    CHECK(loadFails(v2Header("2", "[" + trackWith(
        "\"name\":\"T\",\"channel\":0,\"gain\":true,\"pan\":0.0,\"mute\":false,\"solo\":false,"
        "\"route\":\"master\",\"instrument\":{\"id\":\"builtin.synth\",\"preset\":\"default\"}") + "]")));
    CHECK(loadFails(v2Header("2", "[" + trackWith(
        "\"name\":\"T\",\"channel\":0,\"gain\":1.0,\"pan\":0.0,\"mute\":0,\"solo\":false,"
        "\"route\":\"master\",\"instrument\":{\"id\":\"builtin.synth\",\"preset\":\"default\"}") + "]")));
    CHECK(loadFails(v2Header("2", "[" + trackWith(
        "\"name\":5,\"channel\":0,\"gain\":1.0,\"pan\":0.0,\"mute\":false,\"solo\":false,"
        "\"route\":\"master\",\"instrument\":{\"id\":\"builtin.synth\",\"preset\":\"default\"}") + "]")));
    CHECK(loadFails(v2Header("2", "[" + trackWith(
        "\"name\":\"\",\"channel\":0,\"gain\":1.0,\"pan\":0.0,\"mute\":false,\"solo\":false,"
        "\"route\":\"master\",\"instrument\":{\"id\":\"builtin.synth\",\"preset\":\"default\"}") + "]")));
    CHECK(loadFails(v2Header("2", "[" + trackWith(
        "\"name\":\"T\",\"channel\":16,\"gain\":1.0,\"pan\":0.0,\"mute\":false,\"solo\":false,"
        "\"route\":\"master\",\"instrument\":{\"id\":\"builtin.synth\",\"preset\":\"default\"}") + "]")));
    CHECK(loadFails(v2Header("2", "[" + trackWith(
        "\"name\":\"T\",\"channel\":0,\"gain\":1.0,\"pan\":1.5,\"mute\":false,\"solo\":false,"
        "\"route\":\"master\",\"instrument\":{\"id\":\"builtin.synth\",\"preset\":\"default\"}") + "]")));
    CHECK(loadFails(v2Header("2", "[" + trackWith(
        "\"name\":\"T\",\"channel\":0,\"gain\":1.0,\"pan\":-1.5,\"mute\":false,\"solo\":false,"
        "\"route\":\"master\",\"instrument\":{\"id\":\"builtin.synth\",\"preset\":\"default\"}") + "]")));
    CHECK(loadFails(v2Header("2", "[" + trackWith(
        "\"name\":\"T\",\"channel\":0,\"gain\":1.0,\"pan\":0.0,\"mute\":false,\"solo\":false,"
        "\"route\":\"bus\",\"instrument\":{\"id\":\"builtin.synth\",\"preset\":\"default\"}") + "]")));
    CHECK(loadFails(v2Header("2", "[" + trackWith(
        "\"name\":\"T\",\"channel\":0,\"gain\":1.0,\"pan\":0.0,\"mute\":false,\"solo\":false,"
        "\"route\":\"master\",\"instrument\":{\"id\":\"\",\"preset\":\"default\"}") + "]")));
    CHECK(loadFails(v2Header("2", "[" + trackWith(
        "\"name\":\"T\",\"channel\":0,\"gain\":1.0,\"pan\":0.0,\"mute\":false,\"solo\":false,"
        "\"route\":\"master\",\"instrument\":{\"id\":\"builtin.synth\",\"preset\":\"\"}") + "]")));
    CHECK(loadFails(v2Header("2", "[" + trackWith(
        "\"name\":\"T\",\"channel\":0,\"gain\":1.0,\"pan\":0.0,\"mute\":false,\"solo\":false,"
        "\"route\":\"master\",\"instrument\":{\"id\":\"builtin.synth\"}") + "]")));
}

TEST_CASE(v2JsonRejectsIdErrors) {
    CHECK(loadFails(v2Header("2", "[" + v2Track("c1", "[]") + "]")));
    CHECK(loadFails(v2Header("2", "[" + v2Track("", "[]") + "]")));
    CHECK(loadFails(v2Header("20", "[" + v2Track("t01", "[]") + "]")));
    CHECK(loadFails(v2Header("2", "[" + v2Track("t0", "[]") + "]")));
    CHECK(loadFails(v2Header("2", "[" + v2Track("t1x", "[]") + "]")));
    CHECK(loadFails(v2Header("2", "[" + v2Track("x1", "[]") + "]")));
    CHECK(loadFails(v2Header("2", "[" + v2Track("t1", "[]") + "," + v2Track("t1", "[]") + "]")));
    // Different types sharing a sequence: t1 and c1.
    CHECK(loadFails(v2Header("2", "[" + v2Track("t1", "[" + v2Clip("c1", "0", "0") + "]") + "]")));
    CHECK(loadFails(v2Header("2", "[" + v2Track("t1", "[" + v2Clip("n2", "0", "0") + "]") + "]")));
    CHECK(loadFails(v2Header("3", "[" +
        v2Track("t1", "[" + v2Clip("c2", "0", "0") + "]") + "," +
        v2Track("t3", "[" + v2Clip("c2", "0", "0") + "]") + "]")));
    CHECK(loadFails(v2Header("4", "[" + v2Track("t1", "[" + v2Clip("c2", "0", "0") + "," +
        v2Clip("c2", "10", "0") + "]") + "]")));
    // nextId must be strictly greater than the largest sequence, and >= 1.
    CHECK(!loadFails(v2Header("2", "[" + v2Track("t1", "[]") + "]")));
    CHECK(loadFails(v2Header("1", "[" + v2Track("t1", "[]") + "]")));
    CHECK(!loadFails(v2Header("3", "[" + v2Track("t1", "[" + v2Clip("c2", "0", "1") + "]") + "]")));
    CHECK(loadFails(v2Header("3", "[" + v2Track("t1", "[" + v2Clip("c2", "0", "1") + "]",
        "[{\"id\":\"a4\",\"parameter\":\"gain\",\"points\":[]}]") + "]")));
    CHECK(!loadFails(v2Header("5", "[" + v2Track("t1", "[" + v2Clip("c2", "0", "1") + "]",
        "[{\"id\":\"a4\",\"parameter\":\"gain\",\"points\":[]}]") + "]")));
    CHECK(loadFails(v2Header("0", "[" + v2Track("t1", "[]") + "]")));
}

TEST_CASE(v2JsonRejectsInvalidClipAndNoteValues) {
    auto singleClip = [](const std::string& clip, const std::string& nextId = "20") {
        return v2Header(nextId, "[" + v2Track("t1", "[" + clip + "]") + "]");
    };
    CHECK(!loadFails(singleClip(v2Clip("c2", "0", "4096", "[" + v2Note("n3") + "]"))));
    CHECK(loadFails(singleClip(v2Clip("c2", "-1", "0"))));
    CHECK(loadFails(singleClip(v2Clip("c2", "0", "-1"))));
    CHECK(loadFails(singleClip(v2Clip("c2", "268435450", "10"))));
    CHECK(loadFails(singleClip(v2Clip("c2", "268435456", "0"))));
    CHECK(!loadFails(singleClip(v2Clip("c2", "268435450", "5"))));
    const auto noteClip = [](const std::string& note) {
        return v2Header("20", "[" + v2Track("t1", "[" + v2Clip("c2", "0", "100", "[" + note + "]", "[]") + "]") + "]");
    };
    CHECK(!loadFails(noteClip(v2Note("n3"))));
    CHECK(loadFails(noteClip("{\"id\":\"n3\",\"pitch\":128,\"velocity\":100,\"channel\":0,\"startTick\":0,\"durationTicks\":10}")));
    CHECK(loadFails(noteClip("{\"id\":\"n3\",\"pitch\":-1,\"velocity\":100,\"channel\":0,\"startTick\":0,\"durationTicks\":10}")));
    CHECK(loadFails(noteClip("{\"id\":\"n3\",\"pitch\":60,\"velocity\":0,\"channel\":0,\"startTick\":0,\"durationTicks\":10}")));
    CHECK(loadFails(noteClip("{\"id\":\"n3\",\"pitch\":60,\"velocity\":128,\"channel\":0,\"startTick\":0,\"durationTicks\":10}")));
    CHECK(loadFails(noteClip("{\"id\":\"n3\",\"pitch\":60,\"velocity\":100,\"channel\":16,\"startTick\":0,\"durationTicks\":10}")));
    CHECK(loadFails(noteClip("{\"id\":\"n3\",\"pitch\":60,\"velocity\":100,\"channel\":0,\"startTick\":-1,\"durationTicks\":0}")));
    CHECK(loadFails(noteClip("{\"id\":\"n3\",\"pitch\":60,\"velocity\":100,\"channel\":0,\"startTick\":0,\"durationTicks\":-1}")));
    CHECK(loadFails(noteClip("{\"id\":\"n3\",\"pitch\":60,\"velocity\":100,\"channel\":0,\"startTick\":268435455,\"durationTicks\":1}")));
    CHECK(loadFails(noteClip("{\"id\":\"n3\",\"pitch\":60,\"channel\":0,\"startTick\":0,\"durationTicks\":10}")));
    CHECK(loadFails(noteClip("{\"id\":\"n3\",\"pitch\":\"60\",\"velocity\":100,\"channel\":0,\"startTick\":0,\"durationTicks\":10}")));
    CHECK(loadFails(noteClip("{\"id\":\"e3\",\"pitch\":60,\"velocity\":100,\"channel\":0,\"startTick\":0,\"durationTicks\":10}")));
    CHECK(loadFails(noteClip("{\"id\":\"n03\",\"pitch\":60,\"velocity\":100,\"channel\":0,\"startTick\":0,\"durationTicks\":10}")));
    CHECK(loadFails(noteClip("{\"id\":\"\",\"pitch\":60,\"velocity\":100,\"channel\":0,\"startTick\":0,\"durationTicks\":10}")));
    CHECK(loadFails(noteClip("{\"pitch\":60,\"velocity\":100,\"channel\":0,\"startTick\":0,\"durationTicks\":10}")));
    // clip.startTick + note.startTick + durationTicks over max.
    CHECK(loadFails(v2Header("20", "[" + v2Track("t1", "[" + v2Clip("c2", "100", "0",
        "[{\"id\":\"n3\",\"pitch\":60,\"velocity\":100,\"channel\":0,\"startTick\":268435355,\"durationTicks\":1}]") + "]") + "]")));
    CHECK(!loadFails(v2Header("20", "[" + v2Track("t1", "[" + v2Clip("c2", "100", "0",
        "[{\"id\":\"n3\",\"pitch\":60,\"velocity\":100,\"channel\":0,\"startTick\":268435354,\"durationTicks\":1}]") + "]") + "]")));
    // Clips out of canonical order: c2 before c3 at the same start is required.
    CHECK(!loadFails(v2Header("20", "[" + v2Track("t1", "[" + v2Clip("c2", "0", "0") + "," +
        v2Clip("c3", "0", "0") + "]") + "]")));
    CHECK(loadFails(v2Header("20", "[" + v2Track("t1", "[" + v2Clip("c3", "0", "0") + "," +
        v2Clip("c2", "0", "0") + "]") + "]")));
}

TEST_CASE(v2JsonRejectsInvalidControlEventValues) {
    auto eventClip = [](const std::string& event) {
        return v2Header("20", "[" + v2Track("t1", "[" +
            v2Clip("c2", "0", "100", "[]", "[" + event + "]") + "]") + "]");
    };
    CHECK(!loadFails(eventClip(v2Cc("e3", "0"))));
    CHECK(loadFails(eventClip("{\"id\":\"e3\",\"tick\":0,\"type\":\"bogus\",\"channel\":0,\"number\":7,\"value\":0}")));
    CHECK(loadFails(eventClip(v2Cc("e3", "0", "control_change", "\"channel\":0,\"number\":128,\"value\":100"))));
    CHECK(loadFails(eventClip(v2Cc("e3", "0", "control_change", "\"channel\":0,\"number\":-1,\"value\":100"))));
    CHECK(loadFails(eventClip(v2Cc("e3", "0", "control_change", "\"channel\":0,\"number\":7,\"value\":128"))));
    CHECK(loadFails(eventClip(v2Cc("e3", "0", "control_change", "\"channel\":0,\"number\":7,\"value\":-1"))));
    CHECK(loadFails(eventClip(v2Cc("e3", "0", "program_change", "\"channel\":0,\"program\":128"))));
    CHECK(loadFails(eventClip(v2Cc("e3", "0", "program_change", "\"channel\":0"))));
    CHECK(loadFails(eventClip(v2Cc("e3", "0", "pitch_bend", "\"channel\":0,\"value\":16384"))));
    CHECK(loadFails(eventClip(v2Cc("e3", "0", "poly_pressure", "\"channel\":0,\"value\":50"))));
    CHECK(loadFails(eventClip(v2Cc("e3", "0", "poly_pressure", "\"channel\":0,\"number\":60"))));
    CHECK(loadFails(eventClip(v2Cc("e3", "0", "channel_pressure", "\"channel\":0"))));
    CHECK(loadFails(eventClip(v2Cc("e3", "0", "channel_pressure", "\"channel\":16,\"value\":10"))));
    CHECK(loadFails(eventClip(v2Cc("e3", "-1", "channel_pressure", "\"channel\":0,\"value\":10"))));
    CHECK(loadFails(eventClip(v2Cc("n3", "0", "channel_pressure", "\"channel\":0,\"value\":10"))));
    CHECK(loadFails(eventClip(v2Cc("e03", "0", "channel_pressure", "\"channel\":0,\"value\":10"))));
    CHECK(loadFails(eventClip("{\"tick\":0,\"type\":\"channel_pressure\",\"channel\":0,\"value\":10}")));
    CHECK(!loadFails(eventClip(v2Cc("e3", "0", "control_change", "\"channel\":0,\"number\":0,\"value\":127"))));
    CHECK(!loadFails(eventClip(v2Cc("e3", "0", "pitch_bend", "\"channel\":0,\"value\":16383"))));
    // clip.startTick + event.tick over max.
    CHECK(loadFails(v2Header("20", "[" + v2Track("t1", "[" + v2Clip("c2", "268435450", "0", "[]",
        "[{\"id\":\"e3\",\"tick\":6,\"type\":\"channel_pressure\",\"channel\":0,\"value\":10}]") + "]") + "]")));
    CHECK(!loadFails(v2Header("20", "[" + v2Track("t1", "[" + v2Clip("c2", "268435450", "0", "[]",
        "[{\"id\":\"e3\",\"tick\":5,\"type\":\"channel_pressure\",\"channel\":0,\"value\":10}]") + "]") + "]")));
    // Control events beyond lengthTicks remain valid (hidden in playback window).
    CHECK(!loadFails(v2Header("20", "[" + v2Track("t1", "[" + v2Clip("c2", "0", "10", "[]",
        "[{\"id\":\"e3\",\"tick\":100,\"type\":\"channel_pressure\",\"channel\":0,\"value\":10}]") + "]") + "]")));
    // Canonical order: control_change before channel_pressure at the same tick.
    CHECK(loadFails(v2Header("20", "[" + v2Track("t1", "[" + v2Clip("c2", "10", "0", "[]",
        "[" + v2Cc("e3", "0", "channel_pressure", "\"channel\":0,\"value\":1") + "," +
        v2Cc("e4", "0") + "]") + "]") + "]")));
}

TEST_CASE(v2JsonRejectsInvalidAutomation) {
    auto trackWithLanes = [](const std::string& lanes) {
        return v2Header("20", "[" + v2Track("t1", "[]", "[" + lanes + "]") + "]");
    };
    CHECK(!loadFails(trackWithLanes(v2Lane("a2", "gain", "[{\"tick\":0,\"value\":0.5}]"))));
    CHECK(loadFails(trackWithLanes(v2Lane("a2", "volume", "[{\"tick\":0,\"value\":0.5}]"))));
    CHECK(loadFails(trackWithLanes(v2Lane("a2", "gain", "[{\"tick\":-1,\"value\":0.5}]"))));
    CHECK(loadFails(trackWithLanes(v2Lane("a2", "gain", "[{\"tick\":268435456,\"value\":0.5}]"))));
    CHECK(loadFails(trackWithLanes(v2Lane("a2", "gain", "[{\"tick\":0,\"value\":\"0.5\"}]"))));
    CHECK(loadFails(trackWithLanes(v2Lane("a2", "gain", "[{\"tick\":0}]"))));
    CHECK(loadFails(trackWithLanes("{\"parameter\":\"gain\",\"points\":[]}")));
    CHECK(loadFails(trackWithLanes(v2Lane("t2", "gain", "[]"))));
    CHECK(loadFails(trackWithLanes(v2Lane("a02", "gain", "[]"))));
    // Points must be strictly ascending by tick.
    CHECK(loadFails(trackWithLanes(v2Lane("a2", "gain",
        "[{\"tick\":10,\"value\":0.5},{\"tick\":5,\"value\":0.5}]"))));
    CHECK(loadFails(trackWithLanes(v2Lane("a2", "gain",
        "[{\"tick\":5,\"value\":0.5},{\"tick\":5,\"value\":0.6}]"))));
    CHECK(loadFails(trackWithLanes(v2Lane("a2", "pan") + "," + v2Lane("a3", "gain"))));
    CHECK(!loadFails(trackWithLanes(v2Lane("a2", "gain") + "," + v2Lane("a3", "pan"))));
    CHECK(loadFails(v2Header("20", "[" + v2Track("t1", "[" + v2Clip("c3", "0", "0") + "]",
        "[" + v2Lane("a3", "gain") + "]") + "]")));
}

TEST_CASE(v2JsonRejectsUnsortedArraysOnLoad) {
    // One rejection case per canonical order: notes, controlEvents, clips, automation, points.
    CHECK(loadFails(v2Header("20", "[" + v2Track("t1", "[" + v2Clip("c2", "0", "100",
        "[" + v2Note("n3", "64", "10") + "," + v2Note("n4", "60", "0") + "]", "[]") + "]") + "]")));
    CHECK(loadFails(v2Header("20", "[" + v2Track("t1", "[" + v2Clip("c2", "0", "100", "[]",
        "[" + v2Cc("e4", "10", "channel_pressure", "\"channel\":0,\"value\":1") + "," + v2Cc("e3", "10") + "]") + "]") + "]")));
    CHECK(loadFails(v2Header("20", "[" + v2Track("t1", "[" + v2Clip("c2", "10", "0") + "," +
        v2Clip("c3", "0", "0") + "]") + "]")));
    CHECK(loadFails(v2Header("20", "[" + v2Track("t1", "[]",
        "[" + v2Lane("a2", "pan") + "," + v2Lane("a3", "gain") + "]") + "]")));
    CHECK(loadFails(v2Header("20", "[" + v2Track("t1", "[]",
        "[" + v2Lane("a2", "gain", "[{\"tick\":10,\"value\":0.5},{\"tick\":5,\"value\":0.5}]") + "]") + "]")));
    // Same-startTick clips ordered by id string: c10 before c9 is canonical (c10 < c9).
    CHECK(!loadFails(v2Header("12", "[" + v2Track("t1", "[" + v2Clip("c10", "10", "0") + "," +
        v2Clip("c9", "10", "0") + "]") + "]")));
    CHECK(loadFails(v2Header("12", "[" + v2Track("t1", "[" + v2Clip("c9", "10", "0") + "," +
        v2Clip("c10", "10", "0") + "]") + "]")));
}

// ---- v1 migration ----

TEST_CASE(v1LoadMigratesSingleClipPerTrack) {
    const std::string json =
        "{\n"
        "  \"format\": \"daw.project\",\n"
        "  \"version\": 1,\n"
        "  \"ppq\": 960,\n"
        "  \"tempoMap\": [\n"
        "    { \"tick\": 0, \"microsecondsPerQuarter\": 500000 },\n"
        "    { \"tick\": 3840, \"microsecondsPerQuarter\": 400000 }\n"
        "  ],\n"
        "  \"timeSignatures\": [\n"
        "    { \"tick\": 0, \"numerator\": 4, \"denominator\": 4 }\n"
        "  ],\n"
        "  \"keySignatures\": [\n"
        "    { \"tick\": 0, \"sharpsFlats\": -2, \"minor\": false }\n"
        "  ],\n"
        "  \"tracks\": [\n"
        "    {\n"
        "      \"name\": \"Piano\",\n"
        "      \"notes\": [\n"
        "        { \"pitch\": 62, \"velocity\": 80, \"channel\": 0, \"startTick\": 1440, \"durationTicks\": 480 },\n"
        "        { \"pitch\": 60, \"velocity\": 100, \"channel\": 0, \"startTick\": 960, \"durationTicks\": 960 }\n"
        "      ],\n"
        "      \"controlEvents\": [\n"
        "        { \"tick\": 100, \"type\": \"control_change\", \"channel\": 0, \"number\": 7, \"value\": 100 },\n"
        "        { \"tick\": 0, \"type\": \"program_change\", \"channel\": 0, \"program\": 5 }\n"
        "      ]\n"
        "    },\n"
        "    {\n"
        "      \"name\": \"Bass\",\n"
        "      \"notes\": [\n"
        "        { \"pitch\": 36, \"velocity\": 90, \"channel\": 1, \"startTick\": 0, \"durationTicks\": 960 }\n"
        "      ],\n"
        "      \"controlEvents\": []\n"
        "    }\n"
        "  ]\n"
        "}\n";
    const LoadResult loaded = ProjectJson::read(json);
    CHECK(loaded.sourceVersion == 1);
    const Project& project = loaded.project;

    CHECK(project.tempoMap == (std::vector<TempoEvent>{TempoEvent{0, 500000}, TempoEvent{3840, 400000}}));
    CHECK(project.timeSignatures == (std::vector<TimeSignatureEvent>{TimeSignatureEvent{0, 4, 4}}));
    CHECK(project.keySignatures == (std::vector<KeySignatureEvent>{KeySignatureEvent{0, -2, false}}));
    CHECK(project.ppq == 960);

    CHECK(project.tracks.size() == 2U);
    for (const auto& track : project.tracks) {
        CHECK(track.clips.size() == 1U);
        CHECK(track.automation.empty());
        CHECK(track.channel == 0);
        CHECK(track.gain == 1.0);
        CHECK(track.pan == 0.0);
        CHECK(!track.mute);
        CHECK(!track.solo);
        CHECK(track.route == "master");
        CHECK(track.instrument == (Instrument{"builtin.synth", "default"}));
    }
    CHECK(validateProject(project).empty());

    const Track& piano = project.tracks[0];
    CHECK(piano.id == "t1");
    CHECK(piano.name == "Piano");
    const Clip& pianoClip = piano.clips[0];
    CHECK(pianoClip.id == "c2");
    // Earliest event is the program_change at tick 0.
    CHECK(pianoClip.startTick == 0);
    // max(note ends 1920 and 1920, control 100) - 0 = 1920.
    CHECK(pianoClip.lengthTicks == 1920);
    // Notes in canonical order before IDs: (960, 60, 100) then (1440, 62, 80).
    CHECK(pianoClip.notes.size() == 2U);
    CHECK((pianoClip.notes[0] == Note{"n3", 60, 100, 0, 960, 960}));
    CHECK((pianoClip.notes[1] == Note{"n4", 62, 80, 0, 1440, 480}));
    // Controls in canonical order before IDs: program_change tick 0 then CC tick 100.
    CHECK(pianoClip.controlEvents.size() == 2U);
    CHECK((pianoClip.controlEvents[0] == ControlEvent{"e5", 0, ControlEventType::ProgramChange, 0, 0, 0, 5}));
    CHECK((pianoClip.controlEvents[1] == ControlEvent{"e6", 100, ControlEventType::ControlChange, 0, 7, 100, 0}));

    const Track& bass = project.tracks[1];
    CHECK(bass.id == "t7");
    CHECK(bass.name == "Bass");
    const Clip& bassClip = bass.clips[0];
    CHECK(bassClip.id == "c8");
    CHECK(bassClip.startTick == 0);
    CHECK(bassClip.lengthTicks == 960);
    CHECK((bassClip.notes[0] == Note{"n9", 36, 90, 1, 0, 960}));
    CHECK(bassClip.controlEvents.empty());
    CHECK(project.nextId == 10U);
}

TEST_CASE(v1MigrationShiftsRelativeTicksAndClampsLength) {
    const std::string json =
        "{\"format\":\"daw.project\",\"version\":1,\"ppq\":960,"
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],"
        "\"tracks\":[{\"name\":\"Late\",\"notes\":["
        "{\"pitch\":60,\"velocity\":100,\"channel\":0,\"startTick\":1000,\"durationTicks\":200}"
        "],\"controlEvents\":["
        "{\"tick\":900,\"type\":\"control_change\",\"channel\":0,\"number\":7,\"value\":50},"
        "{\"tick\":1500,\"type\":\"control_change\",\"channel\":0,\"number\":7,\"value\":60}"
        "]}]}";
    const LoadResult loaded = ProjectJson::read(json);
    CHECK(loaded.sourceVersion == 1);
    const Clip& clip = loaded.project.tracks[0].clips[0];
    // Earliest event is the control event at 900.
    CHECK(clip.startTick == 900);
    // max(note end 1200, control 1500 + 1) - 900 = 601.
    CHECK(clip.lengthTicks == 601);
    CHECK(clip.notes[0].startTick == 100);
    CHECK(clip.notes[0].durationTicks == 200);
    CHECK(clip.controlEvents[0].tick == 0);
    CHECK(clip.controlEvents[1].tick == 600);
    CHECK(clip.id == "c2");
    CHECK(clip.notes[0].id == "n3");
    CHECK(clip.controlEvents[0].id == "e4");
    CHECK(clip.controlEvents[1].id == "e5");
    CHECK(loaded.project.tracks[0].id == "t1");
    CHECK(loaded.project.nextId == 6U);

    const std::string onlyControl =
        "{\"format\":\"daw.project\",\"version\":1,\"ppq\":960,"
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],"
        "\"tracks\":[{\"name\":\"T\",\"notes\":[],\"controlEvents\":["
        "{\"tick\":5,\"type\":\"control_change\",\"channel\":0,\"number\":7,\"value\":50}]}]}";
    const LoadResult loaded2 = ProjectJson::read(onlyControl);
    CHECK(loaded2.project.tracks[0].clips[0].startTick == 5);
    CHECK(loaded2.project.tracks[0].clips[0].lengthTicks == 1);
}

TEST_CASE(v1MigrationZeroLengthClipBecomesOneAndCapsAtMax) {
    const std::string zeroLength =
        "{\"format\":\"daw.project\",\"version\":1,\"ppq\":960,"
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],"
        "\"tracks\":[{\"name\":\"T\",\"notes\":["
        "{\"pitch\":60,\"velocity\":100,\"channel\":0,\"startTick\":500,\"durationTicks\":0}"
        "],\"controlEvents\":[]}]}";
    {
        const LoadResult loaded = ProjectJson::read(zeroLength);
        const Clip& clip = loaded.project.tracks[0].clips[0];
        CHECK(clip.startTick == 500);
        CHECK(clip.lengthTicks == 1);
        CHECK(clip.notes[0].startTick == 0);
        CHECK(clip.notes[0].durationTicks == 0);
    }
    {
        // A note ending at kMaxTick gives length kMaxTick - startTick, within the cap.
        const std::int64_t start = 100;
        const std::string json =
            "{\"format\":\"daw.project\",\"version\":1,\"ppq\":960,"
            "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
            "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],"
            "\"tracks\":[{\"name\":\"T\",\"notes\":["
            "{\"pitch\":60,\"velocity\":100,\"channel\":0,\"startTick\":" + std::to_string(start) +
            ",\"durationTicks\":" + std::to_string(kMaxTick - start) + "}"
            "],\"controlEvents\":[]}]}";
        const LoadResult loaded = ProjectJson::read(json);
        const Clip& clip = loaded.project.tracks[0].clips[0];
        CHECK(clip.startTick == start);
        CHECK(clip.notes[0].durationTicks == kMaxTick - start);
        CHECK(clip.lengthTicks == kMaxTick - start);
        CHECK(clip.startTick + clip.lengthTicks == kMaxTick);
            CHECK(validateProject(loaded.project).empty());
    }
}

TEST_CASE(v1MigrationAssignsIdsInDocumentedOrder) {
    const LoadResult loaded = ProjectJson::read(kV1TwoTracksOneNoteEach);
    const Project& project = loaded.project;
    CHECK(project.tracks[0].id == "t1");
    CHECK(project.tracks[0].clips[0].id == "c2");
    CHECK(project.tracks[0].clips[0].notes[0].id == "n3");
    CHECK(project.tracks[1].id == "t4");
    CHECK(project.tracks[1].clips[0].id == "c5");
    CHECK(project.tracks[1].clips[0].notes[0].id == "n6");
    CHECK(project.nextId == 7U);
}

TEST_CASE(v1MigrationMarksOnlyV1AndRoundTripsAsV3) {
    const LoadResult migrated = ProjectJson::read(kV1TwoTracksOneNoteEach);
    CHECK(migrated.sourceVersion == 1);
    const std::string v3Text = ProjectJson::serialize(migrated.project);
    CHECK(v3Text.find("\"version\": 5,") != std::string::npos);
    CHECK(v3Text.find("\"effects\": [],") != std::string::npos);
    CHECK(v3Text.find("\"version\": 1") == std::string::npos);

    const LoadResult reloaded = ProjectJson::read(v3Text);
    CHECK(reloaded.sourceVersion == ProjectJson::kVersion);
    CHECK(reloaded.project == migrated.project);
    CHECK(ProjectJson::serialize(reloaded.project) == v3Text);
}

TEST_CASE(v1MigrationKeepsEmptyKeySignaturesAndPreservesTrackOrder) {
    const std::string json =
        "{\"format\":\"daw.project\",\"version\":1,\"ppq\":960,"
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],"
        "\"tracks\":["
        "{\"name\":\"Second\",\"notes\":[{\"pitch\":61,\"velocity\":100,\"channel\":0,\"startTick\":0,\"durationTicks\":10}],\"controlEvents\":[]},"
        "{\"name\":\"First\",\"notes\":[{\"pitch\":60,\"velocity\":100,\"channel\":0,\"startTick\":0,\"durationTicks\":10}],\"controlEvents\":[]}"
        "]}";
    const LoadResult loaded = ProjectJson::read(json);
    CHECK(loaded.project.keySignatures.empty());
    // Track array order is preserved; IDs follow that order.
    CHECK(loaded.project.tracks[0].name == "Second");
    CHECK(loaded.project.tracks[0].id == "t1");
    CHECK(loaded.project.tracks[1].name == "First");
    CHECK(loaded.project.tracks[1].id == "t4");
}

TEST_CASE(v1InvalidStillRejectedByV1Rules) {
    const std::string head =
        "{\"format\":\"daw.project\",\"version\":1,\"ppq\":960,"
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],";
    const auto trackDoc = [&](const std::string& name, const std::string& notes, const std::string& controls) {
        return head + "\"tracks\":[{\"name\":" + name + ",\"notes\":[" + notes +
               "],\"controlEvents\":[" + controls + "]}]}";
    };
    const std::string validNote =
        "{\"pitch\":60,\"velocity\":100,\"channel\":0,\"startTick\":0,\"durationTicks\":10}";
    const std::string validControl =
        "{\"tick\":0,\"type\":\"control_change\",\"channel\":0,\"number\":7,\"value\":100}";

    CHECK(loadFails(trackDoc("\"T\"", "", "")));
    CHECK(loadFails(trackDoc("\"\"", validNote, "")));

    CHECK(!loadFails(trackDoc("\"T\"", validNote, "")));
    CHECK(!loadFails(trackDoc("\"T\"", "", validControl)));
    CHECK(!loadFails(trackDoc("\"T\"", "",
        "{\"tick\":0,\"type\":\"pitch_bend\",\"channel\":0,\"value\":16383}")));
    CHECK(!loadFails(trackDoc("\"T\"", "",
        "{\"tick\":0,\"type\":\"control_change\",\"channel\":0,\"number\":0,\"value\":127}")));

    CHECK(loadFails(trackDoc("\"T\"",
        "{\"pitch\":128,\"velocity\":100,\"channel\":0,\"startTick\":0,\"durationTicks\":10}", "")));
    CHECK(loadFails(trackDoc("\"T\"",
        "{\"pitch\":-1,\"velocity\":100,\"channel\":0,\"startTick\":0,\"durationTicks\":10}", "")));
    CHECK(loadFails(trackDoc("\"T\"",
        "{\"pitch\":60,\"velocity\":0,\"channel\":0,\"startTick\":0,\"durationTicks\":10}", "")));
    CHECK(loadFails(trackDoc("\"T\"",
        "{\"pitch\":60,\"velocity\":128,\"channel\":0,\"startTick\":0,\"durationTicks\":10}", "")));
    CHECK(loadFails(trackDoc("\"T\"",
        "{\"pitch\":60,\"velocity\":100,\"channel\":16,\"startTick\":0,\"durationTicks\":10}", "")));
    CHECK(loadFails(trackDoc("\"T\"",
        "{\"pitch\":60,\"velocity\":100,\"channel\":0,\"startTick\":-1,\"durationTicks\":10}", "")));
    CHECK(loadFails(trackDoc("\"T\"",
        "{\"pitch\":60,\"velocity\":100,\"channel\":0,\"startTick\":0,\"durationTicks\":-1}", "")));
    CHECK(loadFails(trackDoc("\"T\"",
        "{\"pitch\":60,\"velocity\":100,\"channel\":0,\"startTick\":268435455,\"durationTicks\":1}", "")));
    CHECK(loadFails(trackDoc("\"T\"",
        "{\"pitch\":60,\"channel\":0,\"startTick\":0,\"durationTicks\":10}", "")));
    CHECK(loadFails(trackDoc("\"T\"",
        "{\"pitch\":\"60\",\"velocity\":100,\"channel\":0,\"startTick\":0,\"durationTicks\":10}", "")));

    CHECK(loadFails(trackDoc("\"T\"", "",
        "{\"tick\":0,\"type\":\"bogus\",\"channel\":0,\"number\":7,\"value\":100}")));
    CHECK(loadFails(trackDoc("\"T\"", "",
        "{\"tick\":0,\"type\":\"control_change\",\"channel\":0,\"number\":128,\"value\":100}")));
    CHECK(loadFails(trackDoc("\"T\"", "",
        "{\"tick\":0,\"type\":\"control_change\",\"channel\":0,\"number\":7,\"value\":128}")));
    CHECK(loadFails(trackDoc("\"T\"", "",
        "{\"tick\":0,\"type\":\"program_change\",\"channel\":0,\"program\":128}")));
    CHECK(loadFails(trackDoc("\"T\"", "",
        "{\"tick\":0,\"type\":\"program_change\",\"channel\":0}")));
    CHECK(loadFails(trackDoc("\"T\"", "",
        "{\"tick\":0,\"type\":\"pitch_bend\",\"channel\":0,\"value\":16384}")));
    CHECK(loadFails(trackDoc("\"T\"", "",
        "{\"tick\":0,\"type\":\"poly_pressure\",\"channel\":0,\"value\":50}")));
    CHECK(loadFails(trackDoc("\"T\"", "",
        "{\"tick\":0,\"type\":\"poly_pressure\",\"channel\":0,\"number\":60}")));
    CHECK(loadFails(trackDoc("\"T\"", "",
        "{\"tick\":0,\"type\":\"channel_pressure\",\"channel\":0}")));
    CHECK(loadFails(trackDoc("\"T\"", "",
        "{\"tick\":0,\"type\":\"channel_pressure\",\"channel\":16,\"value\":10}")));
    CHECK(loadFails(trackDoc("\"T\"", "",
        "{\"tick\":-1,\"type\":\"channel_pressure\",\"channel\":0,\"value\":10}")));
    CHECK(loadFails(trackDoc("\"T\"", "",
        "{\"tick\":268435456,\"type\":\"control_change\",\"channel\":0,\"number\":1,\"value\":1}")));

    CHECK(loadFails(
        "{\"format\":\"daw.project\",\"version\":1,\"ppq\":960,"
        "\"tempoMap\":[{\"tick\":1,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],\"tracks\":[]}"));
    CHECK(loadFails(
        "{\"format\":\"daw.project\",\"version\":1,\"ppq\":960,"
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":0}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],\"tracks\":[]}"));
    CHECK(loadFails(
        "{\"format\":\"daw.project\",\"version\":1,\"ppq\":960,"
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":3}],\"tracks\":[]}"));
    CHECK(loadFails(
        "{\"format\":\"daw.project\",\"version\":1,\"ppq\":960,"
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],"
        "\"keySignatures\":[{\"tick\":0,\"sharpsFlats\":8,\"minor\":false}],\"tracks\":[]}"));
    CHECK(loadFails(
        "{\"format\":\"daw.project\",\"version\":1,\"ppq\":480,"
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],\"tracks\":[]}"));
    CHECK(loadFails(
        "{\"format\":\"daw.project\",\"version\":1,\"ppq\":960,"
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}]}"));
    CHECK(loadFails(head + "\"tracks\":[{\"name\":\"T\",\"notes\":[{\"pitch\":60,\"velocity\":100,\"channel\":0,\"startTick\":0,\"durationTicks\":10}]}]}"));
    CHECK(loadFails(head + "\"tracks\":[{\"name\":\"T\",\"controlEvents\":[{\"tick\":0,\"type\":\"control_change\",\"channel\":0,\"number\":7,\"value\":100}]}]}"));
}

TEST_CASE(v2ValidateFailsOnBadProjectStructurally) {
    // save() refuses invalid projects without touching the target file.
    Project project = makeProject();
    project.tracks[0].pan = 2.0;
    // Unique per process and call so parallel test runs never share the target file.
    static int sequence = 0;
    const auto path = std::filesystem::temp_directory_path() /
                      ("daw_bad_save_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) +
                       "_" + std::to_string(++sequence) + ".json");
    std::filesystem::remove(path);
    bool threw = false;
    try {
        ProjectJson::save(project, path);
    } catch (const ProjectJsonError&) {
        threw = true;
    }
    CHECK(threw);
    CHECK(!std::filesystem::exists(path));
    bool loadThrew = false;
    try {
        (void)ProjectJson::load(path);
    } catch (const ProjectJsonError&) {
        loadThrew = true;
    }
    CHECK(loadThrew);
}

TEST_CASE(v2JsonRejectsDuplicateAutomationParameter) {
    // Same-parameter lanes are rejected by validateProject with the duplicate message; the
    // second lane's index is reported for both v2 text and v5 text.
    const std::string duplicatedGain = v2Lane("a2", "gain") + "," + v2Lane("a3", "gain");
    auto readError = [](const std::string& json) -> std::string {
        try {
            (void)ProjectJson::read(json);
        } catch (const ProjectJsonError& error) {
            return error.what();
        }
        return "<no error>";
    };
    // v2Header always emits version 5; the version 2 header is spelled out to cover v2 loading.
    const std::string v2Duplicate = "{\"format\":\"daw.project\",\"version\":2,\"ppq\":960,\"nextId\":20,"
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],"
        "\"tracks\":[" + v2Track("t1", "[]", "[" + duplicatedGain + "]") + "]}";
    CHECK(readError(v2Duplicate) ==
          "Project JSON: automation parameter 'gain' is duplicated at /tracks/0/automation/1");
    const std::string v5Duplicate = v2Header("20", "[" + v2Track("t1", "[]", "[" + duplicatedGain + "]") + "]");
    CHECK(readError(v5Duplicate) ==
          "Project JSON: automation parameter 'gain' is duplicated at /tracks/0/automation/1");
    // gain then pan is the canonical strictly ascending order and still loads.
    const std::string valid = v2Header("20", "[" + v2Track("t1", "[]",
        "[" + v2Lane("a2", "gain") + "," + v2Lane("a3", "pan") + "]") + "]");
    CHECK(readError(valid) == "<no error>");
    const LoadResult loaded = ProjectJson::read(valid);
    CHECK(loaded.project.tracks[0].automation.size() == 2U);
    CHECK(loaded.project.tracks[0].automation[0].parameter == "gain");
    CHECK(loaded.project.tracks[0].automation[1].parameter == "pan");
}

namespace {

// Fresh ASCII-only temp directory so message comparisons against .string() hold on Windows.
std::filesystem::path freshDirectory(const std::string& name) {
    const auto dir = std::filesystem::temp_directory_path() / name;
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
    std::filesystem::create_directories(dir);
    return dir;
}

void writeTextFile(const std::filesystem::path& path, const std::string& text) {
    std::ofstream output(path, std::ios::binary);
    output << text;
}

template <typename Fn>
std::string projectError(Fn&& fn) {
    try {
        fn();
    } catch (const ProjectJsonError& error) {
        return error.what();
    }
    return "<no error>";
}

}  // namespace

TEST_CASE(v3ProjectJsonSaveRejectsDirectoryTargets) {
    const auto root = freshDirectory("daw_project_json_directory_save");
    const Project project = makeProject();

    // Empty directory target: fail before any temp file is created and keep the directory.
    const auto emptyDir = root / "empty_dir.json";
    std::filesystem::create_directories(emptyDir);
    CHECK(projectError([&] { ProjectJson::save(project, emptyDir); }) ==
          "Project JSON: output path is a directory: " + emptyDir.string());
    CHECK(std::filesystem::is_directory(emptyDir));
    CHECK(std::filesystem::is_empty(emptyDir));
    CHECK(!std::filesystem::exists(std::filesystem::path(emptyDir.string() + ".tmp")));

    // Non-empty directory target: contents stay untouched.
    const auto occupiedDir = root / "occupied_dir.json";
    std::filesystem::create_directories(occupiedDir);
    writeTextFile(occupiedDir / "keep.txt", "keep");
    CHECK(projectError([&] { ProjectJson::save(project, occupiedDir); }) ==
          "Project JSON: output path is a directory: " + occupiedDir.string());
    CHECK(std::filesystem::is_directory(occupiedDir));
    CHECK(std::filesystem::is_regular_file(occupiedDir / "keep.txt"));
    CHECK(!std::filesystem::exists(std::filesystem::path(occupiedDir.string() + ".tmp")));
}

TEST_CASE(v3ProjectJsonSaveDirectoryCheckRunsAfterSerialization) {
    // An invalid project still reports the serialization error first (requirements FR-4).
    const auto root = freshDirectory("daw_project_json_directory_serialize");
    Project project = makeProject();
    project.tracks[0].pan = 2.0;
    const auto dir = root / "invalid_project.json";
    std::filesystem::create_directories(dir);
    bool threw = false;
    std::string message;
    try {
        ProjectJson::save(project, dir);
    } catch (const ProjectJsonError& error) {
        threw = true;
        message = error.what();
    }
    CHECK(threw);
    CHECK(message.rfind("Project JSON: ", 0) == 0);
    CHECK(message.find("output path is a directory") == std::string::npos);
    CHECK(std::filesystem::is_directory(dir));
    CHECK(std::filesystem::is_empty(dir));
    CHECK(!std::filesystem::exists(std::filesystem::path(dir.string() + ".tmp")));
}

TEST_CASE(v3ProjectJsonLoadRejectsDirectory) {
    const auto root = freshDirectory("daw_project_json_directory_load");
    const auto dir = root / "project_dir.json";
    std::filesystem::create_directories(dir);
    CHECK(projectError([&] { (void)ProjectJson::loadFile(dir); }) ==
          "Project JSON: cannot open file: " + dir.string());
    CHECK(projectError([&] { (void)ProjectJson::load(dir); }) ==
          "Project JSON: cannot open file: " + dir.string());

    // Missing paths keep the same message.
    const auto missing = root / "missing_project.json";
    CHECK(!std::filesystem::exists(missing));
    CHECK(projectError([&] { (void)ProjectJson::loadFile(missing); }) ==
          "Project JSON: cannot open file: " + missing.string());
}

namespace {

std::string projectFileText(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(input)),
                       std::istreambuf_iterator<char>());
}

std::vector<std::string> projectDirectoryEntries(const std::filesystem::path& dir) {
    std::vector<std::string> names;
    for (const auto& entry : std::filesystem::directory_iterator(dir)) {
        names.push_back(entry.path().filename().string());
    }
    return names;
}

}  // namespace

TEST_CASE(v3ProjectJsonSaveUsesUniqueTempAndKeepsUserTmpFiles) {
    const auto root = freshDirectory("daw_project_json_unique_temp");
    const Project project = makeProject();
    const std::string expectedText = ProjectJson::serialize(project);

    // Success path: pre-existing <target>.tmp and <target>.1.tmp keep their content,
    // an existing target is replaced, and no numbered temp file is left behind.
    const auto successDir = root / "success";
    std::filesystem::create_directories(successDir);
    const auto target = successDir / "project.json";
    writeTextFile(target, "old json");
    const auto userTmp = std::filesystem::path(target.string() + ".tmp");
    const auto userTmp1 = std::filesystem::path(target.string() + ".1.tmp");
    writeTextFile(userTmp, "keep me");
    writeTextFile(userTmp1, "keep me 1");

    ProjectJson::save(project, target);
    CHECK(projectError([&] { (void)ProjectJson::load(target); }) == "<no error>");
    CHECK(projectFileText(target) == expectedText);
    CHECK(projectFileText(userTmp) == "keep me");
    CHECK(projectFileText(userTmp1) == "keep me 1");
    CHECK(!std::filesystem::exists(std::filesystem::path(target.string() + ".2.tmp")));
    CHECK(projectDirectoryEntries(successDir).size() == 3U);

    // Directory target: fails before temp creation; directory and preset temp files stay.
    const auto dirCase = root / "dir_case";
    std::filesystem::create_directories(dirCase);
    const auto dirTarget = dirCase / "project.json";
    std::filesystem::create_directories(dirTarget);
    const auto dirTmp = std::filesystem::path(dirTarget.string() + ".tmp");
    const auto dirTmp1 = std::filesystem::path(dirTarget.string() + ".1.tmp");
    writeTextFile(dirTmp, "keep me");
    writeTextFile(dirTmp1, "keep me 1");
    CHECK(projectError([&] { ProjectJson::save(project, dirTarget); }) ==
          "Project JSON: output path is a directory: " + dirTarget.string());
    CHECK(std::filesystem::is_directory(dirTarget));
    CHECK(std::filesystem::is_empty(dirTarget));
    CHECK(projectFileText(dirTmp) == "keep me");
    CHECK(projectFileText(dirTmp1) == "keep me 1");
    CHECK(projectDirectoryEntries(dirCase).size() == 3U);

    // Missing parent directory: fails after 32 exclusive-open attempts, creates nothing.
    const auto missingParent = root / "missing_parent";
    const auto missingTarget = missingParent / "project.json";
    CHECK(projectError([&] { ProjectJson::save(project, missingTarget); }) ==
          "Project JSON: cannot open output file: " + missingTarget.string() + ".32.tmp");
    CHECK(!std::filesystem::exists(missingParent));
}

TEST_CASE(v3ProjectJsonSaveToNonAsciiPath) {
    const auto root = freshDirectory("daw_project_json_non_ascii");
    const Project project = makeProject();
    const std::filesystem::path target =
        root / std::filesystem::path(std::u8string(u8"鸟之诗.json"));
    ProjectJson::save(project, target);
    const Project loaded = ProjectJson::load(target);
    CHECK(loaded == project);
}

TEST_CASE(v3ProjectJsonReadRejectsRawNulByte) {
    const std::string valid = ProjectJson::serialize(makeProject());
    CHECK(projectError([&] { (void)ProjectJson::read(valid); }) == "<no error>");
    CHECK(projectError([&] { (void)ProjectJson::read(valid + "\n"); }) == "<no error>");
    CHECK(projectError([&] { (void)ProjectJson::read(valid + " \t\n"); }) == "<no error>");

    std::string nulSuffix = valid;
    nulSuffix.push_back('\0');
    CHECK(projectError([&] { (void)ProjectJson::read(nulSuffix); }) ==
          "Project JSON: invalid JSON: raw NUL byte in input");
    std::string nulGarbage = valid;
    nulGarbage.push_back('\0');
    nulGarbage += "garbage";
    CHECK(projectError([&] { (void)ProjectJson::read(nulGarbage); }) ==
          "Project JSON: invalid JSON: raw NUL byte in input");
    CHECK(projectError([&] { (void)ProjectJson::deserialize(nulSuffix); }) ==
          "Project JSON: invalid JSON: raw NUL byte in input");

    // Plain trailing garbage keeps nlohmann's existing invalid JSON message.
    const std::string garbage = projectError([&] { (void)ProjectJson::read(valid + "garbage"); });
    CHECK(garbage.rfind("Project JSON: invalid JSON: ", 0) == 0);
    CHECK(garbage != "Project JSON: invalid JSON: raw NUL byte in input");

    // A JSON \u0000 escape (six ASCII characters) still parses; track names allow it.
    std::string escaped = valid;
    const std::string plainName = "\"name\": \"Piano\"";
    const auto pos = escaped.find(plainName);
    CHECK(pos != std::string::npos);
    escaped.replace(pos, plainName.size(), "\"name\": \"Pia\\u0000no\"");
    const LoadResult loaded = ProjectJson::read(escaped);
    CHECK(loaded.project.tracks[0].name == std::string("Pia\0no", 6));
}

TEST_CASE(v3ProjectJsonToBytesMatchesSerialize) {
    const Project project = makeProject();
    const std::string text = ProjectJson::serialize(project);
    const std::vector<std::uint8_t> bytes = ProjectJson::toBytes(project);
    CHECK(bytes.size() == text.size());
    CHECK(std::string(bytes.begin(), bytes.end()) == text);
    CHECK(!bytes.empty());
    // UTF-8 bytes with trailing newline and no BOM.
    CHECK(bytes.back() == static_cast<std::uint8_t>('\n'));
    CHECK(text.rfind("{", 0) == 0);

    // Invalid projects throw the same ProjectJsonError and produce no bytes.
    Project invalid = makeProject();
    invalid.tracks[0].pan = 2.0;
    CHECK(projectError([&] { (void)ProjectJson::toBytes(invalid); }) ==
          projectError([&] { (void)ProjectJson::serialize(invalid); }));
    CHECK(projectError([&] { (void)ProjectJson::toBytes(invalid); }).rfind("Project JSON: ", 0) == 0);
}

TEST_CASE(v3ProjectJsonFromBytesMatchesRead) {
    const Project project = makeProject();
    const std::vector<std::uint8_t> bytes = ProjectJson::toBytes(project);
    CHECK(ProjectJson::fromBytes(bytes) == project);

    auto fromBytesError = [](const std::vector<std::uint8_t>& input) {
        try {
            (void)ProjectJson::fromBytes(input);
        } catch (const ProjectJsonError& error) {
            return std::string(error.what());
        }
        return std::string("<no error>");
    };
    auto readError = [](const std::string& input) {
        try {
            (void)ProjectJson::read(input);
        } catch (const ProjectJsonError& error) {
            return std::string(error.what());
        }
        return std::string("<no error>");
    };

    // Empty array: same message as read("").
    CHECK(fromBytesError({}) == readError(""));
    CHECK(fromBytesError({}).rfind("Project JSON: invalid JSON: ", 0) == 0);

    // Invalid JSON text.
    const std::string badJson = "not json";
    CHECK(fromBytesError(std::vector<std::uint8_t>(badJson.begin(), badJson.end())) == readError(badJson));

    // Raw 0x00 byte is rejected before parsing.
    std::vector<std::uint8_t> withNul(bytes.begin(), bytes.end());
    withNul.push_back(0);
    const std::string nulText = std::string(bytes.begin(), bytes.end()) + '\0';
    CHECK(fromBytesError(withNul) == "Project JSON: invalid JSON: raw NUL byte in input");
    CHECK(fromBytesError(withNul) == readError(nulText));

    // Invalid UTF-8 byte sequence inside a string value.
    std::string invalidUtf8 = ProjectJson::serialize(project);
    const std::string plainName = "\"name\": \"Piano\"";
    const auto pos = invalidUtf8.find(plainName);
    CHECK(pos != std::string::npos);
    invalidUtf8.replace(pos, plainName.size(), "\"name\": \"Pia\xFFno\"");
    const std::vector<std::uint8_t> invalidUtf8Bytes(invalidUtf8.begin(), invalidUtf8.end());
    CHECK(fromBytesError(invalidUtf8Bytes) == readError(invalidUtf8));
    CHECK(fromBytesError(invalidUtf8Bytes).rfind("Project JSON: invalid JSON: ", 0) == 0);

    // Escaped 0x00 is plain ASCII in the text and still parses; the name round-trips.
    std::string escaped = ProjectJson::serialize(project);
    const auto namePos = escaped.find(plainName);
    CHECK(namePos != std::string::npos);
    escaped.replace(namePos, plainName.size(), "\"name\": \"Pia\\u0000no\"");
    const std::vector<std::uint8_t> escapedBytes(escaped.begin(), escaped.end());
    const Project loaded = ProjectJson::fromBytes(escapedBytes);
    CHECK(loaded.tracks[0].name == std::string("Pia\0no", 6));
    CHECK(ProjectJson::fromBytes(ProjectJson::toBytes(loaded)) == loaded);
}
