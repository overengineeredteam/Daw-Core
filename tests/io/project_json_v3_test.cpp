#include "test_framework.hpp"

#include "daw/core/document.hpp"
#include "daw/io/project_json.hpp"

#include <chrono>
#include <iostream>
#include <string>
#include <vector>

using namespace daw::core;
using namespace daw::io;
using namespace daw::test;

namespace {

const std::string kTimeline =
    "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
    "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],";

std::string v3Doc(
    const std::string& markersField,
    const std::string& nextId = "20",
    const std::string& tracks = "[]") {
    return "{\"format\":\"daw.project\",\"version\":5,\"ppq\":960,\"nextId\":" + nextId + "," +
           kTimeline + markersField + "\"tracks\":" + tracks + "}";
}

std::string v2Doc(
    const std::string& markersField = "",
    const std::string& nextId = "20",
    const std::string& tracks = "[]") {
    return "{\"format\":\"daw.project\",\"version\":2,\"ppq\":960,\"nextId\":" + nextId + "," +
           kTimeline + markersField + "\"tracks\":" + tracks + "}";
}

std::string loadError(const std::string& json) {
    try {
        (void)ProjectJson::read(json);
    } catch (const ProjectJsonError& error) {
        return error.what();
    }
    return {};
}

Project baseProject() {
    Project project;
    project.tempoMap = {TempoEvent{0, 500000}};
    project.timeSignatures = {TimeSignatureEvent{0, 4, 4}};
    return project;
}

}  // namespace

// ---- v3 structure and round trips ----

TEST_CASE(projectV3VersionConstantsMatch) {
    CHECK(ProjectJson::kVersion == 5);
    CHECK(kProjectVersion == 5);
    CHECK(ProjectJson::kVersion == kProjectVersion);
    CHECK(LoadResult{}.sourceVersion == ProjectJson::kVersion);
}

TEST_CASE(projectV3RoundTripsWithoutMarkers) {
    const Project project = baseProject();
    const std::string text = ProjectJson::serialize(project);
    CHECK(text.find("\"version\": 5,") != std::string::npos);
    CHECK(text.find("\"keySignatures\": [\n  ],\n  \"markers\": [\n  ],\n"
                    "  \"audioSources\": [\n  ],\n  \"tracks\": []\n}") !=
          std::string::npos);

    const LoadResult loaded = ProjectJson::read(text);
    CHECK(loaded.sourceVersion == ProjectJson::kVersion);
    CHECK(loaded.project == project);
    CHECK(loaded.project.markers.empty());
    CHECK(ProjectJson::serialize(loaded.project) == text);
}

TEST_CASE(projectV3RoundTripsMarkersAtDifferentTicks) {
    Project project = baseProject();
    project.markers = {Marker{"m1", 0, "Intro"}, Marker{"m2", 960, "Verse"}};
    project.nextId = 3;
    const std::string text = ProjectJson::serialize(project);

    const auto pos = [&](const std::string& needle) { return text.find(needle); };
    CHECK(pos("\"version\": 5,") != std::string::npos);
    CHECK(pos("\"keySignatures\"") < pos("\"markers\""));
    CHECK(pos("\"markers\"") < pos("\"audioSources\""));
    CHECK(pos("\"audioSources\"") < pos("\"tracks\""));
    CHECK(text.find("  \"markers\": [\n"
                    "    { \"id\": \"m1\", \"tick\": 0, \"name\": \"Intro\" },\n"
                    "    { \"id\": \"m2\", \"tick\": 960, \"name\": \"Verse\" }\n"
                    "  ],\n"
                    "  \"audioSources\": [\n"
                    "  ],\n"
                    "  \"tracks\": []\n"
                    "}\n") != std::string::npos);

    const LoadResult loaded = ProjectJson::read(text);
    CHECK(loaded.sourceVersion == ProjectJson::kVersion);
    CHECK(loaded.project == project);
    CHECK((loaded.project.markers[0] == Marker{"m1", 0, "Intro"}));
    CHECK((loaded.project.markers[1] == Marker{"m2", 960, "Verse"}));
    CHECK(ProjectJson::serialize(loaded.project) == text);
}

TEST_CASE(projectV3RoundTripsSameTickMarkersByLexicographicId) {
    Project project = baseProject();
    // "m10" sorts before "m9": lexicographic string order at the same tick.
    project.markers = {Marker{"m10", 0, "Ten"}, Marker{"m9", 0, "Nine"}};
    project.nextId = 11;
    const std::string text = ProjectJson::serialize(project);
    CHECK(text.find("  \"markers\": [\n"
                    "    { \"id\": \"m10\", \"tick\": 0, \"name\": \"Ten\" },\n"
                    "    { \"id\": \"m9\", \"tick\": 0, \"name\": \"Nine\" }\n"
                    "  ],\n") != std::string::npos);

    const LoadResult loaded = ProjectJson::read(text);
    CHECK(loaded.sourceVersion == ProjectJson::kVersion);
    CHECK(loaded.project == project);
    CHECK(loaded.project.markers.size() == 2U);
    CHECK(loaded.project.markers[0].id == "m10");
    CHECK(loaded.project.markers[1].id == "m9");
    CHECK(ProjectJson::serialize(loaded.project) == text);
}

TEST_CASE(projectV3WritesDataModelExampleText) {
    // docs/data-models.md 13.7 example: m5 at 0 and m6 at 960, no tracks.
    Project project = baseProject();
    project.nextId = 7;
    project.markers = {Marker{"m5", 0, "Intro"}, Marker{"m6", 960, "Verse"}};
    const std::string text = ProjectJson::serialize(project);
    CHECK(text.find("\"keySignatures\": [\n  ],\n"
                    "  \"markers\": [\n"
                    "    { \"id\": \"m5\", \"tick\": 0, \"name\": \"Intro\" },\n"
                    "    { \"id\": \"m6\", \"tick\": 960, \"name\": \"Verse\" }\n"
                    "  ],\n"
                    "  \"audioSources\": [\n"
                    "  ],\n"
                    "  \"tracks\": []\n"
                    "}") != std::string::npos);
    CHECK(text.find("\"version\": 5,") != std::string::npos);
}

TEST_CASE(projectV3EscapesMarkerName) {
    Project project = baseProject();
    project.markers = {Marker{"m1", 0, "A \"quoted\"\nline"}};
    project.nextId = 2;
    const std::string text = ProjectJson::serialize(project);
    CHECK(text.find("{ \"id\": \"m1\", \"tick\": 0, \"name\": \"A \\\"quoted\\\"\\nline\" }") !=
          std::string::npos);
    const LoadResult loaded = ProjectJson::read(text);
    CHECK(loaded.project == project);
}

// ---- v3 permissive parsing ----

TEST_CASE(projectV3AcceptsOmittedMarkersAndUnknownFields) {
    const std::string json =
        "{\"format\":\"daw.project\",\"version\":5,\"ppq\":960,\"nextId\":3,"
        "\"extra\":123," +
        kTimeline +
        "\"tracks\":[]}";
    const LoadResult loaded = ProjectJson::read(json);
    CHECK(loaded.sourceVersion == ProjectJson::kVersion);
    CHECK(loaded.project.markers.empty());
    CHECK(loaded.project.nextId == 3U);
}

TEST_CASE(projectV3AcceptsUnknownMarkerFields) {
    const std::string json = v3Doc(
        "\"markers\":[{\"id\":\"m1\",\"tick\":0,\"name\":\"Intro\",\"color\":\"red\"}],");
    const LoadResult loaded = ProjectJson::read(json);
    CHECK(loaded.sourceVersion == ProjectJson::kVersion);
    CHECK(loaded.project.markers.size() == 1U);
    CHECK((loaded.project.markers[0] == Marker{"m1", 0, "Intro"}));
}

TEST_CASE(projectV3AcceptsMarkersAtBoundaryTicks) {
    const std::string json = v3Doc(
        "\"markers\":[{\"id\":\"m1\",\"tick\":0,\"name\":\"A\"},"
        "{\"id\":\"m2\",\"tick\":268435455,\"name\":\"B\"}],");
    const LoadResult loaded = ProjectJson::read(json);
    CHECK(loaded.project.markers.size() == 2U);
    CHECK(loaded.project.markers[0].tick == 0);
    CHECK(loaded.project.markers[1].tick == kMaxTick);
}

// ---- v3 rejections ----

TEST_CASE(projectV3RejectsNonArrayMarkers) {
    CHECK(loadError(v3Doc("\"markers\":{},")) == "Project JSON: project.markers must be an array");
    CHECK(loadError(v3Doc("\"markers\":\"none\",")) ==
          "Project JSON: project.markers must be an array");
    CHECK(loadError(v3Doc("\"markers\":null,")) == "Project JSON: project.markers must be an array");
}

TEST_CASE(projectV3RejectsNonObjectMarker) {
    CHECK(loadError(v3Doc("\"markers\":[[]],")) == "Project JSON: markers[0] must be an object");
    CHECK(loadError(v3Doc("\"markers\":[{\"id\":\"m1\",\"tick\":0,\"name\":\"A\"},7],", "20")) ==
          "Project JSON: markers[1] must be an object");
}

TEST_CASE(projectV3RejectsBadMarkerFields) {
    CHECK(loadError(v3Doc("\"markers\":[{\"id\":\"m1\",\"tick\":\"0\",\"name\":\"A\"}],")) ==
          "Project JSON: markers[0].tick must be an integer tick");
    CHECK(loadError(v3Doc("\"markers\":[{\"id\":\"m1\",\"name\":\"A\"}],")) ==
          "Project JSON: markers[0].tick must be an integer tick");
    CHECK(loadError(v3Doc("\"markers\":[{\"id\":\"m1\",\"tick\":-1,\"name\":\"A\"}],")) ==
          "Project JSON: markers[0].tick is out of range");
    CHECK(loadError(v3Doc("\"markers\":[{\"id\":\"m1\",\"tick\":268435456,\"name\":\"A\"}],")) ==
          "Project JSON: markers[0].tick is out of range");
    CHECK(loadError(v3Doc("\"markers\":[{\"id\":\"m1\",\"tick\":1.5,\"name\":\"A\"}],")) ==
          "Project JSON: markers[0].tick must be an integer tick");
    CHECK(loadError(v3Doc("\"markers\":[{\"tick\":0,\"name\":\"A\"}],")) ==
          "Project JSON: markers[0].id must be a string");
    CHECK(loadError(v3Doc("\"markers\":[{\"id\":5,\"tick\":0,\"name\":\"A\"}],")) ==
          "Project JSON: markers[0].id must be a string");
    CHECK(loadError(v3Doc("\"markers\":[{\"id\":\"m1\",\"tick\":0}],")) ==
          "Project JSON: markers[0].name must be a string");
    CHECK(loadError(v3Doc("\"markers\":[{\"id\":\"m1\",\"tick\":0,\"name\":null}],")) ==
          "Project JSON: markers[0].name must be a string");
}

TEST_CASE(projectV3RejectsMarkerValidationErrors) {
    CHECK(loadError(v3Doc("\"markers\":[{\"id\":\"\",\"tick\":0,\"name\":\"A\"}],")) ==
          "Project JSON: ID must not be empty at /markers/0/id");
    CHECK(loadError(v3Doc("\"markers\":[{\"id\":\"n5\",\"tick\":0,\"name\":\"A\"}],")) ==
          "Project JSON: invalid ID 'n5' at /markers/0/id");
    CHECK(loadError(v3Doc("\"markers\":[{\"id\":\"m05\",\"tick\":0,\"name\":\"A\"}],")) ==
          "Project JSON: invalid ID 'm05' at /markers/0/id");
    CHECK(loadError(v3Doc("\"markers\":[{\"id\":\"m1\",\"tick\":0,\"name\":\"A\"},"
                          "{\"id\":\"m1\",\"tick\":10,\"name\":\"B\"}],")) ==
          "Project JSON: duplicate ID sequence in 'm1' at /markers/1/id");
    CHECK(loadError(v3Doc("\"markers\":[{\"id\":\"m1\",\"tick\":10,\"name\":\"B\"},"
                          "{\"id\":\"m2\",\"tick\":0,\"name\":\"A\"}],")) ==
          "Project JSON: markers must be sorted by tick then id at /markers/1");
    CHECK(loadError(v3Doc("\"markers\":[{\"id\":\"m9\",\"tick\":0,\"name\":\"A\"},"
                          "{\"id\":\"m10\",\"tick\":0,\"name\":\"B\"}],")) ==
          "Project JSON: markers must be sorted by tick then id at /markers/1");
    CHECK(loadError(v3Doc("\"markers\":[{\"id\":\"m1\",\"tick\":0,\"name\":\"\"}],")) ==
          "Project JSON: marker name must not be empty at /markers/0/name");
}

TEST_CASE(projectV3RejectsMarkerNextIdTooSmall) {
    CHECK(loadError(v3Doc("\"markers\":[{\"id\":\"m5\",\"tick\":0,\"name\":\"A\"}],", "5")) ==
          "Project JSON: nextId must be greater than the largest assigned ID sequence (5) at /nextId");
}

TEST_CASE(projectV3ReportsTrackErrorsBeforeMarkerErrors) {
    const std::string validTrack =
        "{\"id\":\"t1\",\"name\":\"T\",\"channel\":0,\"gain\":1.0,\"pan\":0.0,"
        "\"mute\":false,\"solo\":false,\"route\":\"master\","
        "\"instrument\":{\"id\":\"builtin.synth\",\"preset\":\"default\"},"
        "\"effects\":[],"
        "\"clips\":[],\"automation\":[]}";
    // Parse order is tracks then markers, so a bad track is reported even when markers are
    // also bad. (Validation runs after everything is parsed, so a track validation error
    // would lose to a marker validation error; the track failure here is a parse error.)
    const std::string badChannel = "{\"id\":\"t1\",\"name\":\"T\",\"channel\":\"16\",\"gain\":1.0,\"pan\":0.0,"
                                   "\"mute\":false,\"solo\":false,\"route\":\"master\","
                                   "\"instrument\":{\"id\":\"builtin.synth\",\"preset\":\"default\"},"
                                   "\"clips\":[],\"automation\":[]}";
    CHECK(loadError(v3Doc("\"markers\":[{\"id\":\"m1\",\"tick\":10,\"name\":\"A\"},"
                          "{\"id\":\"m2\",\"tick\":0,\"name\":\"B\"}],",
                          "20", "[" + badChannel + "]")) ==
          "Project JSON: tracks[0].channel must be an integer");
    // Markers are validated before tracks, so a marker/track sequence clash is reported on the
    // later-visited track.
    CHECK(loadError(v3Doc("\"markers\":[{\"id\":\"m5\",\"tick\":0,\"name\":\"A\"}],", "20",
                          "[" + validTrack + "]")) == "");
    CHECK(loadError(v3Doc("\"markers\":[{\"id\":\"m1\",\"tick\":0,\"name\":\"A\"}],", "20",
                          "[" + validTrack + "]")) ==
          "Project JSON: duplicate ID sequence in 't1' at /tracks/0/id");
}

// ---- version branches ----

TEST_CASE(projectV2InputIsAcceptedAndReserializedAsV3) {
    const LoadResult loaded = ProjectJson::read(v2Doc());
    CHECK(loaded.sourceVersion == 2);
    CHECK(loaded.project.markers.empty());
    const std::string text = ProjectJson::serialize(loaded.project);
    CHECK(text.find("\"version\": 5,") != std::string::npos);
    CHECK(text.find("\"markers\": [\n  ],\n") != std::string::npos);
    CHECK(text.find("\"audioSources\": [\n  ],\n") != std::string::npos);
    CHECK(text.find("\"sourceVersion\"") == std::string::npos);
}

TEST_CASE(projectV2InputWithMarkersDiscardsMarkers) {
    const std::string json = v2Doc(
        "\"markers\":[{\"id\":\"m5\",\"tick\":0,\"name\":\"Intro\"},"
        "{\"id\":\"m6\",\"tick\":960,\"name\":\"Verse\"}],");
    const LoadResult loaded = ProjectJson::read(json);
    CHECK(loaded.sourceVersion == 2);
    CHECK(loaded.project.markers.empty());
    CHECK(loaded.project.nextId == 20U);
    const std::string text = ProjectJson::serialize(loaded.project);
    CHECK(text.find("\"version\": 5,") != std::string::npos);
    CHECK(text.find("\"markers\": [\n  ],\n") != std::string::npos);
    CHECK(text.find("\"audioSources\": [\n  ],\n") != std::string::npos);
}

TEST_CASE(projectV2InputStillValidatesAsV2) {
    CHECK(loadError(v2Doc("", "20", "[{\"id\":\"t1\"}]")) ==
          "Project JSON: tracks[0].name must be a string");
}

TEST_CASE(projectV1InputMigratesAndSerializesAsV3) {
    const std::string json =
        "{\"format\":\"daw.project\",\"version\":1,\"ppq\":960,"
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],"
        "\"tracks\":["
        "{\"name\":\"A\",\"notes\":[{\"pitch\":60,\"velocity\":100,\"channel\":0,\"startTick\":0,\"durationTicks\":10}],\"controlEvents\":[]},"
        "{\"name\":\"B\",\"notes\":[{\"pitch\":62,\"velocity\":100,\"channel\":0,\"startTick\":0,\"durationTicks\":10}],\"controlEvents\":[]}"
        "]}";
    const LoadResult loaded = ProjectJson::read(json);
    CHECK(loaded.sourceVersion == 1);
    CHECK(loaded.project.markers.empty());
    CHECK(loaded.project.nextId == 7U);
    CHECK(loaded.project.tracks[0].id == "t1");
    CHECK(loaded.project.tracks[0].clips[0].id == "c2");
    CHECK(loaded.project.tracks[0].clips[0].notes[0].id == "n3");
    CHECK(loaded.project.tracks[1].id == "t4");
    CHECK(loaded.project.tracks[1].clips[0].id == "c5");
    CHECK(loaded.project.tracks[1].clips[0].notes[0].id == "n6");

    const std::string text = ProjectJson::serialize(loaded.project);
    CHECK(text.find("\"version\": 5,") != std::string::npos);
    CHECK(text.find("\"markers\": [\n  ],\n") != std::string::npos);
    CHECK(text.find("\"audioSources\": [\n  ],\n") != std::string::npos);
    const LoadResult reloaded = ProjectJson::read(text);
    CHECK(reloaded.sourceVersion == ProjectJson::kVersion);
    CHECK(reloaded.project == loaded.project);
}

TEST_CASE(projectRejectsUnsupportedAndMalformedVersions) {
    CHECK(loadError("{\"format\":\"daw.project\",\"version\":0,\"ppq\":960,\"nextId\":1,"
                    "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
                    "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],\"tracks\":[]}") ==
          "Project JSON: unsupported version 0");
    CHECK(loadError("{\"format\":\"daw.project\",\"version\":6,\"ppq\":960,\"nextId\":1,"
                    "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
                    "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],\"tracks\":[]}") ==
          "Project JSON: unsupported version 6");
    CHECK(loadError("{\"format\":\"daw.project\",\"version\":\"3\",\"ppq\":960,\"nextId\":1,"
                    "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
                    "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],\"tracks\":[]}") ==
          "Project JSON: project.version must be an integer");
    CHECK(loadError("{\"format\":\"daw.project\",\"ppq\":960,\"nextId\":1,"
                    "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
                    "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],\"tracks\":[]}") ==
          "Project JSON: project.version must be an integer");
}

TEST_CASE(projectV3DoesNotWriteSourceVersion) {
    Project project = baseProject();
    project.markers = {Marker{"m1", 0, "Intro"}};
    project.nextId = 2;
    const std::string text = ProjectJson::serialize(project);
    CHECK(text.find("sourceVersion") == std::string::npos);
    CHECK(text.find("migratedFromV1") == std::string::npos);
}

TEST_CASE(markerThousandValidateAndSerializePerformance) {
    Project project = baseProject();
    project.markers.reserve(1000);
    for (int i = 0; i < 1000; ++i) {
        Marker marker;
        marker.id = allocateId(project, IdKind::Marker);
        marker.tick = static_cast<Tick>(i) * 240;
        marker.name = "Marker " + std::to_string(i);
        project.markers.push_back(std::move(marker));
    }

    const auto validateStart = std::chrono::steady_clock::now();
    const auto issues = validateProject(project);
    const auto validateEnd = std::chrono::steady_clock::now();

    const auto serializeStart = std::chrono::steady_clock::now();
    const std::string text = ProjectJson::serialize(project);
    const auto serializeEnd = std::chrono::steady_clock::now();

    const auto ms = [](auto from, auto to) {
        return std::chrono::duration<double, std::milli>(to - from).count();
    };
    const double validateMs = ms(validateStart, validateEnd);
    const double serializeMs = ms(serializeStart, serializeEnd);
    std::cout << "marker perf (1000 markers): validate=" << validateMs
              << "ms serialize=" << serializeMs << "ms\n";

    CHECK(issues.empty());
    CHECK(text.find("\"version\": 5,") != std::string::npos);
    constexpr double kGenerousLimitMs = 100.0;
    CHECK(validateMs < kGenerousLimitMs);
    CHECK(serializeMs < kGenerousLimitMs);
    CHECK(ProjectJson::read(text).project == project);
}
