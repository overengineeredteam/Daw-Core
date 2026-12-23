#include "test_framework.hpp"

#include "daw/core/document.hpp"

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
