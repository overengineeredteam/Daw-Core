#include "test_framework.hpp"

#include "daw/core/document.hpp"

#include <type_traits>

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
        Note{64, 80, 0, 960, 480},
        Note{60, 90, 1, 0, 960},
        Note{60, 100, 0, 0, 960},
        Note{60, 50, 0, 0, 480},
        Note{60, 100, 0, 0, 960},
        Note{62, 70, 0, 0, 960},
    };
    sortNotes(notes);
    CHECK(notes[0] == (Note{60, 50, 0, 0, 480}));
    CHECK(notes[1] == (Note{60, 100, 0, 0, 960}));
    CHECK(notes[2] == (Note{60, 100, 0, 0, 960}));
    CHECK(notes[3] == (Note{60, 90, 1, 0, 960}));
    CHECK(notes[4] == (Note{62, 70, 0, 0, 960}));
    CHECK(notes[5] == (Note{64, 80, 0, 960, 480}));
}

TEST_CASE(documentControlEventSortOrder) {
    std::vector<ControlEvent> events = {
        ControlEvent{960, ControlEventType::ControlChange, 0, 64, 127, 0},
        ControlEvent{0, ControlEventType::PolyPressure, 0, 60, 40, 0},
        ControlEvent{0, ControlEventType::ControlChange, 1, 7, 100, 0},
        ControlEvent{0, ControlEventType::ControlChange, 0, 64, 127, 0},
        ControlEvent{0, ControlEventType::ControlChange, 0, 7, 127, 0},
        ControlEvent{0, ControlEventType::ProgramChange, 0, 0, 0, 5},
        ControlEvent{0, ControlEventType::ControlChange, 0, 64, 0, 0},
        ControlEvent{0, ControlEventType::ChannelPressure, 0, 0, 50, 0},
        ControlEvent{0, ControlEventType::PitchBend, 0, 0, 8192, 0},
    };
    sortControlEvents(events);
    CHECK(events[0] == (ControlEvent{0, ControlEventType::ControlChange, 0, 7, 127, 0}));
    CHECK(events[1] == (ControlEvent{0, ControlEventType::ControlChange, 0, 64, 0, 0}));
    CHECK(events[2] == (ControlEvent{0, ControlEventType::ControlChange, 0, 64, 127, 0}));
    CHECK(events[3] == (ControlEvent{0, ControlEventType::ControlChange, 1, 7, 100, 0}));
    CHECK(events[4] == (ControlEvent{0, ControlEventType::ProgramChange, 0, 0, 0, 5}));
    CHECK(events[5] == (ControlEvent{0, ControlEventType::PitchBend, 0, 0, 8192, 0}));
    CHECK(events[6] == (ControlEvent{0, ControlEventType::PolyPressure, 0, 60, 40, 0}));
    CHECK(events[7] == (ControlEvent{0, ControlEventType::ChannelPressure, 0, 0, 50, 0}));
    CHECK(events[8] == (ControlEvent{960, ControlEventType::ControlChange, 0, 64, 127, 0}));
}

TEST_CASE(documentDefaultsMatchSpec) {
    const Project project;
    CHECK(project.ppq == 960);
    CHECK(project.tempoMap.empty());
    CHECK(project.timeSignatures.empty());
    CHECK(project.keySignatures.empty());
    CHECK(project.tracks.empty());
    CHECK(kMaxTick == 0x0FFFFFFF);
}
