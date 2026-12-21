#include "test_framework.hpp"

#include "daw/core/document.hpp"
#include "daw/io/project_json.hpp"

#include <string>
#include <type_traits>

using namespace daw::core;
using namespace daw::io;
using namespace daw::test;

namespace {

Project makeProject() {
    Project project;
    project.ppq = 960;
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

    Track track;
    track.name = "Piano";
    track.notes = {
        Note{60, 100, 0, 0, 960},
        Note{64, 80, 2, 960, 480},
        Note{62, 90, 1, 960, 480},
    };
    track.controlEvents = {
        ControlEvent{0, ControlEventType::ProgramChange, 2, 0, 0, 5},
        ControlEvent{480, ControlEventType::ControlChange, 2, 7, 100, 0},
        ControlEvent{720, ControlEventType::PitchBend, 2, 0, 8192, 0},
        ControlEvent{840, ControlEventType::PolyPressure, 2, 60, 40, 0},
        ControlEvent{900, ControlEventType::ChannelPressure, 2, 0, 50, 0},
    };
    project.tracks.push_back(track);
    return project;
}

bool roundTripFails(const std::string& json) {
    try {
        (void)ProjectJson::deserialize(json);
    } catch (const ProjectJsonError&) {
        return true;
    }
    return false;
}

}  // namespace

TEST_CASE(projectJsonSerializesCanonicalStructure) {
    const std::string text = ProjectJson::serialize(makeProject());
    const std::string expected =
        "{\n"
        "  \"format\": \"daw.project\",\n"
        "  \"version\": 1,\n"
        "  \"ppq\": 960,\n"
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
        "  \"tracks\": [\n"
        "    {\n"
        "      \"name\": \"Piano\",\n"
        "      \"notes\": [\n"
        "        { \"pitch\": 60, \"velocity\": 100, \"channel\": 0, \"startTick\": 0, \"durationTicks\": 960 },\n"
        "        { \"pitch\": 62, \"velocity\": 90, \"channel\": 1, \"startTick\": 960, \"durationTicks\": 480 },\n"
        "        { \"pitch\": 64, \"velocity\": 80, \"channel\": 2, \"startTick\": 960, \"durationTicks\": 480 }\n"
        "      ],\n"
        "      \"controlEvents\": [\n"
        "        { \"tick\": 0, \"type\": \"program_change\", \"channel\": 2, \"program\": 5 },\n"
        "        { \"tick\": 480, \"type\": \"control_change\", \"channel\": 2, \"number\": 7, \"value\": 100 },\n"
        "        { \"tick\": 720, \"type\": \"pitch_bend\", \"channel\": 2, \"value\": 8192 },\n"
        "        { \"tick\": 840, \"type\": \"poly_pressure\", \"channel\": 2, \"number\": 60, \"value\": 40 },\n"
        "        { \"tick\": 900, \"type\": \"channel_pressure\", \"channel\": 2, \"value\": 50 }\n"
        "      ]\n"
        "    }\n"
        "  ]\n"
        "}\n";
    CHECK(text == expected);
}

TEST_CASE(projectJsonRoundTripsAllFields) {
    const Project project = makeProject();
    const std::string text = ProjectJson::serialize(project);
    const Project loaded = ProjectJson::deserialize(text);
    CHECK(loaded == project);
    CHECK(ProjectJson::serialize(loaded) == text);
}

TEST_CASE(projectJsonRoundTripsEmptyTimelineLists) {
    Project project;
    project.tempoMap = {TempoEvent{0, 500000}};
    project.timeSignatures = {TimeSignatureEvent{0, 4, 4}};
    const std::string text = ProjectJson::serialize(project);
    const Project loaded = ProjectJson::deserialize(text);
    CHECK(loaded == project);
    CHECK(loaded.keySignatures.empty());
    CHECK(loaded.tracks.empty());
}

TEST_CASE(projectJsonAcceptsOmittedKeySignaturesAndUnknownFields) {
    const std::string json =
        "{\n"
        "  \"format\": \"daw.project\",\n"
        "  \"version\": 1,\n"
        "  \"ppq\": 960,\n"
        "  \"extra\": 123,\n"
        "  \"tempoMap\": [ { \"tick\": 0, \"microsecondsPerQuarter\": 500000 } ],\n"
        "  \"timeSignatures\": [ { \"tick\": 0, \"numerator\": 4, \"denominator\": 4 } ],\n"
        "  \"tracks\": [\n"
        "    {\n"
        "      \"name\": \"T\",\n"
        "      \"future\": true,\n"
        "      \"notes\": [],\n"
        "      \"controlEvents\": [\n"
        "        { \"tick\": 0, \"type\": \"control_change\", \"channel\": 0, \"number\": 7, \"value\": 100 }\n"
        "      ]\n"
        "    }\n"
        "  ]\n"
        "}\n";
    const Project project = ProjectJson::deserialize(json);
    CHECK(project.tempoMap.size() == 1U);
    CHECK(project.keySignatures.empty());
    CHECK(project.tracks.size() == 1U);
    CHECK(project.tracks[0].name == "T");
    CHECK(project.tracks[0].controlEvents.size() == 1U);
}

TEST_CASE(projectJsonSortsNotesAndControlEventsOnLoad) {
    const std::string json =
        "{\n"
        "  \"format\": \"daw.project\",\n"
        "  \"version\": 1,\n"
        "  \"ppq\": 960,\n"
        "  \"tempoMap\": [ { \"tick\": 0, \"microsecondsPerQuarter\": 500000 } ],\n"
        "  \"timeSignatures\": [ { \"tick\": 0, \"numerator\": 4, \"denominator\": 4 } ],\n"
        "  \"tracks\": [\n"
        "    {\n"
        "      \"name\": \"T\",\n"
        "      \"notes\": [\n"
        "        { \"pitch\": 64, \"velocity\": 80, \"channel\": 0, \"startTick\": 100, \"durationTicks\": 10 },\n"
        "        { \"pitch\": 60, \"velocity\": 90, \"channel\": 0, \"startTick\": 0, \"durationTicks\": 10 }\n"
        "      ],\n"
        "      \"controlEvents\": [\n"
        "        { \"tick\": 10, \"type\": \"channel_pressure\", \"channel\": 0, \"value\": 5 },\n"
        "        { \"tick\": 10, \"type\": \"control_change\", \"channel\": 0, \"number\": 7, \"value\": 5 },\n"
        "        { \"tick\": 0, \"type\": \"program_change\", \"channel\": 0, \"program\": 1 }\n"
        "      ]\n"
        "    }\n"
        "  ]\n"
        "}\n";
    const Project project = ProjectJson::deserialize(json);
    const Track& track = project.tracks[0];
    CHECK(track.notes[0].pitch == 60);
    CHECK(track.notes[1].pitch == 64);
    CHECK(track.controlEvents[0].type == ControlEventType::ProgramChange);
    CHECK(track.controlEvents[1].type == ControlEventType::ControlChange);
    CHECK(track.controlEvents[2].type == ControlEventType::ChannelPressure);
}

TEST_CASE(projectJsonRejectsEnvelopeErrors) {
    // format wrong
    CHECK(roundTripFails(
        "{\"format\":\"other\",\"version\":1,\"ppq\":960,"
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],\"tracks\":[]}"));
    // version wrong
    CHECK(roundTripFails(
        "{\"format\":\"daw.project\",\"version\":2,\"ppq\":960,"
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],\"tracks\":[]}"));
    // version missing
    CHECK(roundTripFails(
        "{\"format\":\"daw.project\",\"ppq\":960,"
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],\"tracks\":[]}"));
    // ppq wrong
    CHECK(roundTripFails(
        "{\"format\":\"daw.project\",\"version\":1,\"ppq\":480,"
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],\"tracks\":[]}"));
    // root not object
    CHECK(roundTripFails("[]"));
    CHECK(roundTripFails("not json"));
    CHECK(roundTripFails(""));
    // tracks missing
    CHECK(roundTripFails(
        "{\"format\":\"daw.project\",\"version\":1,\"ppq\":960,"
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}]}"));
}

TEST_CASE(projectJsonRejectsInvalidTimeline) {
    const std::string prefix =
        "{\"format\":\"daw.project\",\"version\":1,\"ppq\":960,";
    const std::string suffix = ",\"tracks\":[]}";

    // tempoMap empty
    CHECK(roundTripFails(prefix +
        "\"tempoMap\":[],\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}]" + suffix));
    // tempoMap first tick not 0
    CHECK(roundTripFails(prefix +
        "\"tempoMap\":[{\"tick\":1,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}]" + suffix));
    // tempoMap unsorted
    CHECK(roundTripFails(prefix +
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000},"
        "{\"tick\":100,\"microsecondsPerQuarter\":400000},"
        "{\"tick\":50,\"microsecondsPerQuarter\":300000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}]" + suffix));
    // tempoMap duplicate tick
    CHECK(roundTripFails(prefix +
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000},"
        "{\"tick\":0,\"microsecondsPerQuarter\":400000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}]" + suffix));
    // tempo zero
    CHECK(roundTripFails(prefix +
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":0}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}]" + suffix));
    // tempo negative
    CHECK(roundTripFails(prefix +
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":-1}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}]" + suffix));
    // tempo too large for 3-byte meta
    CHECK(roundTripFails(prefix +
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":16777216}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}]" + suffix));
    // timeSignatures empty
    CHECK(roundTripFails(prefix +
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],\"timeSignatures\":[]" + suffix));
    // timeSignatures first tick not 0
    CHECK(roundTripFails(prefix +
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":10,\"numerator\":4,\"denominator\":4}]" + suffix));
    // numerator 0
    CHECK(roundTripFails(prefix +
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":0,\"denominator\":4}]" + suffix));
    // numerator 256
    CHECK(roundTripFails(prefix +
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":256,\"denominator\":4}]" + suffix));
    // denominator not power of two
    CHECK(roundTripFails(prefix +
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":3}]" + suffix));
    // denominator 1 is valid (exponent 0)
    const Project whole =
        ProjectJson::deserialize(prefix +
            "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
            "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":1}]" + suffix);
    CHECK(whole.timeSignatures[0].denominator == 1);
    // denominator 65536 exceeds exponent 15
    CHECK(roundTripFails(prefix +
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":65536}]" + suffix));
    // key signature out of range
    CHECK(roundTripFails(prefix +
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],"
        "\"keySignatures\":[{\"tick\":0,\"sharpsFlats\":8,\"minor\":false}]" + suffix));
    CHECK(roundTripFails(prefix +
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],"
        "\"keySignatures\":[{\"tick\":0,\"sharpsFlats\":-8,\"minor\":false}]" + suffix));
    // tick negative
    CHECK(roundTripFails(prefix +
        "\"tempoMap\":[{\"tick\":-1,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}]" + suffix));
    // tick exceeds max
    CHECK(roundTripFails(prefix +
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000},"
        "{\"tick\":268435456,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}]" + suffix));
}

namespace {

std::string trackDocument(const std::string& name, const std::string& notes, const std::string& controls) {
    return "{\"format\":\"daw.project\",\"version\":1,\"ppq\":960,"
           "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
           "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],"
           "\"tracks\":[{\"name\":" + name + ",\"notes\":[" + notes + "],\"controlEvents\":[" + controls + "]}]}";
}

}  // namespace

TEST_CASE(projectJsonRejectsInvalidTrackContent) {
    const std::string empty = trackDocument("\"T\"", "", "");
    // Empty track: no notes and no control events
    CHECK(roundTripFails(empty));
    // Empty name
    CHECK(roundTripFails(trackDocument("\"\"", "", "")));

    const std::string validNote =
        "{\"pitch\":60,\"velocity\":100,\"channel\":0,\"startTick\":0,\"durationTicks\":10}";
    const std::string validControl =
        "{\"tick\":0,\"type\":\"control_change\",\"channel\":0,\"number\":7,\"value\":100}";

    CHECK(!roundTripFails(trackDocument("\"T\"", validNote, "")));
    CHECK(!roundTripFails(trackDocument("\"T\"", "", validControl)));

    // pitch out of range
    CHECK(roundTripFails(trackDocument("\"T\"",
        "{\"pitch\":128,\"velocity\":100,\"channel\":0,\"startTick\":0,\"durationTicks\":10}", "")));
    CHECK(roundTripFails(trackDocument("\"T\"",
        "{\"pitch\":-1,\"velocity\":100,\"channel\":0,\"startTick\":0,\"durationTicks\":10}", "")));
    // velocity 0 and 128
    CHECK(roundTripFails(trackDocument("\"T\"",
        "{\"pitch\":60,\"velocity\":0,\"channel\":0,\"startTick\":0,\"durationTicks\":10}", "")));
    CHECK(roundTripFails(trackDocument("\"T\"",
        "{\"pitch\":60,\"velocity\":128,\"channel\":0,\"startTick\":0,\"durationTicks\":10}", "")));
    // channel out of range
    CHECK(roundTripFails(trackDocument("\"T\"",
        "{\"pitch\":60,\"velocity\":100,\"channel\":16,\"startTick\":0,\"durationTicks\":10}", "")));
    // negative ticks and duration
    CHECK(roundTripFails(trackDocument("\"T\"",
        "{\"pitch\":60,\"velocity\":100,\"channel\":0,\"startTick\":-1,\"durationTicks\":10}", "")));
    CHECK(roundTripFails(trackDocument("\"T\"",
        "{\"pitch\":60,\"velocity\":100,\"channel\":0,\"startTick\":0,\"durationTicks\":-1}", "")));
    // end tick beyond maximum
    CHECK(roundTripFails(trackDocument("\"T\"",
        "{\"pitch\":60,\"velocity\":100,\"channel\":0,\"startTick\":268435455,\"durationTicks\":1}", "")));
    // missing velocity
    CHECK(roundTripFails(trackDocument("\"T\"",
        "{\"pitch\":60,\"channel\":0,\"startTick\":0,\"durationTicks\":10}", "")));
    // wrong type for pitch
    CHECK(roundTripFails(trackDocument("\"T\"",
        "{\"pitch\":\"60\",\"velocity\":100,\"channel\":0,\"startTick\":0,\"durationTicks\":10}", "")));

    // Unknown control type
    CHECK(roundTripFails(trackDocument("\"T\"", "",
        "{\"tick\":0,\"type\":\"bogus\",\"channel\":0,\"number\":7,\"value\":100}")));
    // CC number/value out of range
    CHECK(roundTripFails(trackDocument("\"T\"", "",
        "{\"tick\":0,\"type\":\"control_change\",\"channel\":0,\"number\":128,\"value\":100}")));
    CHECK(roundTripFails(trackDocument("\"T\"", "",
        "{\"tick\":0,\"type\":\"control_change\",\"channel\":0,\"number\":7,\"value\":128}")));
    // Program change program out of range and missing
    CHECK(roundTripFails(trackDocument("\"T\"", "",
        "{\"tick\":0,\"type\":\"program_change\",\"channel\":0,\"program\":128}")));
    CHECK(roundTripFails(trackDocument("\"T\"", "",
        "{\"tick\":0,\"type\":\"program_change\",\"channel\":0}")));
    // Pitch bend range
    CHECK(roundTripFails(trackDocument("\"T\"", "",
        "{\"tick\":0,\"type\":\"pitch_bend\",\"channel\":0,\"value\":16384}")));
    CHECK(!roundTripFails(trackDocument("\"T\"", "",
        "{\"tick\":0,\"type\":\"pitch_bend\",\"channel\":0,\"value\":16383}")));
    // Poly pressure needs number and value
    CHECK(roundTripFails(trackDocument("\"T\"", "",
        "{\"tick\":0,\"type\":\"poly_pressure\",\"channel\":0,\"value\":50}")));
    CHECK(roundTripFails(trackDocument("\"T\"", "",
        "{\"tick\":0,\"type\":\"poly_pressure\",\"channel\":0,\"number\":60}")));
    // Channel pressure needs value
    CHECK(roundTripFails(trackDocument("\"T\"", "",
        "{\"tick\":0,\"type\":\"channel_pressure\",\"channel\":0}")));
    // Control channel out of range
    CHECK(roundTripFails(trackDocument("\"T\"", "",
        "{\"tick\":0,\"type\":\"channel_pressure\",\"channel\":16,\"value\":10}")));
    // Control tick negative
    CHECK(roundTripFails(trackDocument("\"T\"", "",
        "{\"tick\":-1,\"type\":\"channel_pressure\",\"channel\":0,\"value\":10}")));
    // CC value 127 and number 0 valid
    CHECK(!roundTripFails(trackDocument("\"T\"", "",
        "{\"tick\":0,\"type\":\"control_change\",\"channel\":0,\"number\":0,\"value\":127}")));
}
