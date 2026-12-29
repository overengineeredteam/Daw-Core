#include "test_framework.hpp"

#include "daw/core/document.hpp"
#include "daw/io/project_json.hpp"

#include <chrono>
#include <cstdint>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

using namespace daw::core;
using namespace daw::io;
using namespace daw::test;

namespace {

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

Effect makeEffect(const std::string& id, EffectKind kind, bool enabled = true) {
    Effect effect;
    effect.id = id;
    effect.kind = kind;
    effect.enabled = enabled;
    for (const EffectParameterSpec& spec : effectParameterSpecs(kind)) {
        effect.parameters.push_back(EffectParameter{std::string(spec.name), spec.defaultValue});
    }
    return effect;
}

Track makeTrack(const std::string& id, std::vector<Effect> effects = {}) {
    Track track;
    track.id = id;
    track.name = "T";
    track.effects = std::move(effects);
    return track;
}

const std::string kTimeline =
    "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
    "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],";

// v5 document with a raw track body.
std::string v5Doc(const std::string& tracks, const std::string& nextId = "20",
                  const std::string& extra = "") {
    return "{\"format\":\"daw.project\",\"version\":5,\"ppq\":960,\"nextId\":" + nextId + "," +
           kTimeline + extra + "\"tracks\":" + tracks + "}";
}

// Track with an arbitrary raw effects field (omitted when empty).
std::string v5Track(const std::string& id, const std::string& effectsField = "",
                    const std::string& clips = "[]") {
    return "{\"id\":\"" + id + "\",\"name\":\"T\",\"channel\":0,\"gain\":1.0,\"pan\":0.0,"
           "\"mute\":false,\"solo\":false,\"route\":\"master\","
           "\"instrument\":{\"id\":\"builtin.synth\",\"preset\":\"default\"}," +
           effectsField + "\"clips\":" + clips + ",\"automation\":[]}";
}

std::string effectJson(const std::string& id, const std::string& kind, const std::string& enabled,
                       const std::string& parameters) {
    return "{\"id\":\"" + id + "\",\"kind\":\"" + kind + "\",\"enabled\":" + enabled +
           ",\"parameters\":" + parameters + "}";
}

// A delay effect with the given raw value expression for feedback (default 0.3).
std::string delayEffectJson(const std::string& id, const std::string& feedback = "0.3") {
    return effectJson(id, "delay", "true",
                      "[{\"name\":\"delayMs\",\"value\":250},{\"name\":\"feedback\",\"value\":" +
                          feedback + "},{\"name\":\"mix\",\"value\":0.5}]");
}

}  // namespace

// ---- version constants ----

TEST_CASE(projectV5VersionConstantsMatch) {
    CHECK(kProjectVersion == 5);
    CHECK(ProjectJson::kVersion == 5);
    CHECK(ProjectJson::kVersion == kProjectVersion);
    CHECK(LoadResult{}.sourceVersion == 5);
    CHECK(LoadResult{}.sourceVersion == ProjectJson::kVersion);
}

// ---- v5 serialization text ----

TEST_CASE(projectV5WritesTrackEffectsText) {
    Project project = baseProject();
    project.nextId = 16;
    project.tracks.push_back(makeTrack("t1", {
        makeEffect("f12", EffectKind::Eq),
        makeEffect("f13", EffectKind::Delay, false),
    }));
    // Make the EQ values match the data-models 15.4 example.
    Effect& eq = project.tracks[0].effects[0];
    eq.parameters[3].value = 3.0;  // lowGainDb
    eq.parameters[6].value = 0.9;  // midQ
    const std::string text = ProjectJson::serialize(project);

    CHECK(text.find("\"version\": 5,\n") != std::string::npos);
    const std::string expected =
        "      \"instrument\": { \"id\": \"builtin.synth\", \"preset\": \"default\" },\n"
        "      \"effects\": [\n"
        "        {\n"
        "          \"id\": \"f12\",\n"
        "          \"kind\": \"eq\",\n"
        "          \"enabled\": true,\n"
        "          \"parameters\": [\n"
        "            { \"name\": \"highFreqHz\", \"value\": 6000.0 },\n"
        "            { \"name\": \"highGainDb\", \"value\": 0.0 },\n"
        "            { \"name\": \"lowFreqHz\", \"value\": 120.0 },\n"
        "            { \"name\": \"lowGainDb\", \"value\": 3.0 },\n"
        "            { \"name\": \"midFreqHz\", \"value\": 1000.0 },\n"
        "            { \"name\": \"midGainDb\", \"value\": 0.0 },\n"
        "            { \"name\": \"midQ\", \"value\": 0.9 }\n"
        "          ]\n"
        "        },\n"
        "        {\n"
        "          \"id\": \"f13\",\n"
        "          \"kind\": \"delay\",\n"
        "          \"enabled\": false,\n"
        "          \"parameters\": [\n"
        "            { \"name\": \"delayMs\", \"value\": 250.0 },\n"
        "            { \"name\": \"feedback\", \"value\": 0.3 },\n"
        "            { \"name\": \"mix\", \"value\": 0.5 }\n"
        "          ]\n"
        "        }\n"
        "      ],\n"
        "      \"clips\": [],\n";
    CHECK(text.find(expected) != std::string::npos);

    // Track key order: instrument -> effects -> clips -> automation.
    const auto pos = [&](const std::string& needle) { return text.find(needle); };
    CHECK(pos("\"instrument\": { \"id\": \"builtin.synth\", \"preset\": \"default\" }") <
          pos("\"effects\": ["));
    CHECK(pos("\"effects\": [") < pos("\"clips\": [],"));
    CHECK(pos("\"clips\": [],") < pos("\"automation\": []"));

    // Effect key order inside the first effect.
    const auto effectPos = text.find("\"id\": \"f12\"");
    CHECK(effectPos != std::string::npos);
    CHECK(effectPos < text.find("\"kind\": \"eq\"", effectPos));
    CHECK(text.find("\"kind\": \"eq\"", effectPos) < text.find("\"enabled\": true", effectPos));
    CHECK(text.find("\"enabled\": true", effectPos) < text.find("\"parameters\": [", effectPos));
    CHECK(text.find("\"parameters\": [", effectPos) < text.find("\"name\": \"highFreqHz\"", effectPos));
    CHECK(text.find("\"name\": \"highFreqHz\"", effectPos) <
          text.find("\"value\": 6000.0", effectPos));
}

TEST_CASE(projectV5WritesEmptyEffectsAlways) {
    Project project = baseProject();
    project.tracks.push_back(makeTrack("t1"));
    project.nextId = 2;
    const std::string text = ProjectJson::serialize(project);
    CHECK(text.find("      \"instrument\": { \"id\": \"builtin.synth\", \"preset\": \"default\" },\n"
                    "      \"effects\": [],\n"
                    "      \"clips\": [],\n") != std::string::npos);
}

TEST_CASE(projectV5WritesAllFourKindsAndFormatsNumbers) {
    Project project = baseProject();
    project.tracks.push_back(makeTrack("t1", {
        makeEffect("f2", EffectKind::Eq),
        makeEffect("f3", EffectKind::Compressor),
        makeEffect("f4", EffectKind::Delay),
        makeEffect("f5", EffectKind::Reverb),
    }));
    project.nextId = 6;
    const std::string text = ProjectJson::serialize(project);
    CHECK(text.find("\"kind\": \"eq\",\n") != std::string::npos);
    CHECK(text.find("\"kind\": \"compressor\",\n") != std::string::npos);
    CHECK(text.find("\"kind\": \"delay\",\n") != std::string::npos);
    CHECK(text.find("\"kind\": \"reverb\",\n") != std::string::npos);
    // Shortest round-trip double text: integer-valued doubles keep ".0", midQ is exact.
    CHECK(text.find("{ \"name\": \"midQ\", \"value\": 0.70710678 }") != std::string::npos);
    CHECK(text.find("{ \"name\": \"thresholdDb\", \"value\": -18.0 }") != std::string::npos);
    CHECK(text.find("{ \"name\": \"highGainDb\", \"value\": 0.0 }") != std::string::npos);
    CHECK(text.find("{ \"name\": \"attackMs\", \"value\": 10.0 }") != std::string::npos);
    CHECK(text.find("{ \"name\": \"feedback\", \"value\": 0.3 }") != std::string::npos);
    CHECK(text.find("{ \"name\": \"mix\", \"value\": 0.33 }") != std::string::npos);
    CHECK(text.find("{ \"name\": \"roomSize\", \"value\": 0.5 }") != std::string::npos);
    CHECK(text.find("{ \"name\": \"width\", \"value\": 1.0 }") != std::string::npos);
    // No "-18" without the .0 suffix.
    CHECK(text.find("\"value\": -18 }") == std::string::npos);
}

TEST_CASE(projectV5KeepsEffectChainOrder) {
    Project project = baseProject();
    // f9 before f3: chain order is storage order and is never sorted on write or read.
    project.tracks.push_back(makeTrack("t1", {
        makeEffect("f9", EffectKind::Reverb),
        makeEffect("f3", EffectKind::Eq),
        makeEffect("f5", EffectKind::Delay),
    }));
    project.nextId = 10;
    const std::string text = ProjectJson::serialize(project);
    const auto reverbPos = text.find("\"id\": \"f9\"");
    const auto eqPos = text.find("\"id\": \"f3\"");
    const auto delayPos = text.find("\"id\": \"f5\"");
    CHECK(reverbPos != std::string::npos);
    CHECK(eqPos != std::string::npos);
    CHECK(delayPos != std::string::npos);
    CHECK(reverbPos < eqPos);
    CHECK(eqPos < delayPos);

    const LoadResult loaded = ProjectJson::read(text);
    CHECK(loaded.project == project);
    CHECK(loaded.project.tracks[0].effects[0].id == "f9");
    CHECK(loaded.project.tracks[0].effects[1].id == "f3");
    CHECK(loaded.project.tracks[0].effects[2].id == "f5");
    CHECK(ProjectJson::serialize(loaded.project) == text);
}

// ---- round trips ----

TEST_CASE(projectV5RoundTripsZeroOneManyEffects) {
    {
        Project project = baseProject();
        project.tracks.push_back(makeTrack("t1"));
        project.nextId = 2;
        const std::string text = ProjectJson::serialize(project);
        const LoadResult loaded = ProjectJson::read(text);
        CHECK(loaded.sourceVersion == 5);
        CHECK(loaded.project == project);
        CHECK(loaded.project.tracks[0].effects.empty());
        CHECK(ProjectJson::serialize(loaded.project) == text);
    }
    {
        Project project = baseProject();
        project.tracks.push_back(makeTrack("t1", {makeEffect("f2", EffectKind::Compressor, false)}));
        project.nextId = 3;
        const std::string text = ProjectJson::serialize(project);
        const LoadResult loaded = ProjectJson::read(text);
        CHECK(loaded.project == project);
        CHECK(loaded.project.tracks[0].effects[0].enabled == false);
        CHECK(ProjectJson::serialize(loaded.project) == text);
    }
    {
        Project project = baseProject();
        Track track = makeTrack("t1", {
            makeEffect("f2", EffectKind::Eq),
            makeEffect("f3", EffectKind::Delay),
            makeEffect("f4", EffectKind::Reverb, false),
            makeEffect("f5", EffectKind::Compressor),
        });
        track.effects[0].parameters[0].value = 12345.678;
        track.effects[0].parameters[6].value = 1.0 / 3.0;
        project.tracks.push_back(std::move(track));
        project.nextId = 6;
        const std::string text = ProjectJson::serialize(project);
        const LoadResult loaded = ProjectJson::read(text);
        CHECK(loaded.project == project);
        CHECK(loaded.project.tracks[0].effects[0].parameters[6].value == 1.0 / 3.0);
        CHECK(ProjectJson::serialize(loaded.project) == text);
        CHECK(text.find("sourceVersion") == std::string::npos);
    }
}

// ---- permissive parsing ----

TEST_CASE(projectV5AcceptsOmittedEffectsAsEmpty) {
    const std::string json = v5Doc("[" + v5Track("t1") + "]", "2");
    const LoadResult loaded = ProjectJson::read(json);
    CHECK(loaded.sourceVersion == 5);
    CHECK(loaded.project.tracks.size() == 1U);
    CHECK(loaded.project.tracks[0].effects.empty());
    const std::string text = ProjectJson::serialize(loaded.project);
    CHECK(text.find("      \"effects\": [],\n") != std::string::npos);
    CHECK(text.find("\"version\": 5,") != std::string::npos);
}

TEST_CASE(projectV5AcceptsUnknownFields) {
    const std::string json = v5Doc(
        std::string("[") +
        "{\"id\":\"t1\",\"name\":\"T\",\"channel\":0,\"gain\":1.0,\"pan\":0.0,"
        "\"mute\":false,\"solo\":false,\"route\":\"master\","
        "\"instrument\":{\"id\":\"builtin.synth\",\"preset\":\"default\"},"
        "\"futureTrackField\":true,"
        "\"effects\":[{\"id\":\"f2\",\"kind\":\"delay\",\"enabled\":true,\"vendor\":\"x\","
        "\"parameters\":[{\"name\":\"delayMs\",\"value\":250,\"unit\":\"ms\"},"
        "{\"name\":\"feedback\",\"value\":0.3},{\"name\":\"mix\",\"value\":0.5}]}],"
        "\"clips\":[],\"automation\":[]}" +
        "]",
        "3", "\"futureTopField\":123,");
    const LoadResult loaded = ProjectJson::read(json);
    CHECK(loaded.sourceVersion == 5);
    CHECK(loaded.project.tracks.size() == 1U);
    CHECK(loaded.project.tracks[0].effects.size() == 1U);
    CHECK(loaded.project.tracks[0].effects[0].id == "f2");
    CHECK(loaded.project.tracks[0].effects[0].kind == EffectKind::Delay);
    CHECK(loaded.project.tracks[0].effects[0].parameters.size() == 3U);
    CHECK(loaded.project.tracks[0].effects[0].parameters[0].value == 250.0);
}

TEST_CASE(projectV5AcceptsEmptyEffectsAndEmptyParametersFailsValidation) {
    {
        const std::string json = v5Doc("[" + v5Track("t1", "\"effects\":[],") + "]", "2");
        const LoadResult loaded = ProjectJson::read(json);
        CHECK(loaded.project.tracks[0].effects.empty());
    }
    {
        const std::string json = v5Doc(
            "[" + v5Track("t1", "\"effects\":[" + effectJson("f2", "delay", "true", "[]") + "],") + "]",
            "3");
        CHECK(loadError(json) ==
              "Project JSON: effect parameter 'delayMs' is missing at /tracks/0/effects/0/parameters");
    }
}

// ---- migration from v1-v4 ----

TEST_CASE(projectV4InputMigratesToV5WithEmptyEffects) {
    const std::string json =
        "{\"format\":\"daw.project\",\"version\":4,\"ppq\":960,\"nextId\":5,"
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],"
        "\"markers\":[{\"id\":\"m3\",\"tick\":0,\"name\":\"Intro\"}],"
        "\"audioSources\":[{\"id\":\"s4\",\"path\":\"x.wav\",\"sampleRate\":48000,"
        "\"channels\":2,\"frameCount\":4}],"
        "\"tracks\":[{\"id\":\"t1\",\"name\":\"T\",\"channel\":0,\"gain\":1.0,\"pan\":0.0,"
        "\"mute\":false,\"solo\":false,\"route\":\"master\","
        "\"instrument\":{\"id\":\"builtin.sampler\",\"preset\":\"s4\"},"
        "\"clips\":[{\"id\":\"c2\",\"startTick\":0,\"lengthTicks\":960,\"notes\":[],"
        "\"controlEvents\":[],\"kind\":\"audio\",\"sourceId\":\"s4\",\"gain\":0.5}],"
        "\"automation\":[]}]}";
    const LoadResult loaded = ProjectJson::read(json);
    CHECK(loaded.sourceVersion == 4);
    CHECK(loaded.project.tracks.size() == 1U);
    CHECK(loaded.project.tracks[0].effects.empty());
    CHECK(loaded.project.audioSources.size() == 1U);
    CHECK(loaded.project.markers.size() == 1U);
    CHECK(loaded.project.tracks[0].clips[0].kind == ClipKind::Audio);
    CHECK(loaded.project.tracks[0].clips[0].gain == 0.5);
    const std::string text = ProjectJson::serialize(loaded.project);
    CHECK(text.find("\"version\": 5,") != std::string::npos);
    CHECK(text.find("      \"instrument\": { \"id\": \"builtin.sampler\", \"preset\": \"s4\" },\n"
                    "      \"effects\": [],\n"
                    "      \"clips\": [\n") != std::string::npos);
    CHECK(ProjectJson::read(text).sourceVersion == 5);
}

TEST_CASE(projectV4InputDiscardsEffectsField) {
    // A v4 document that happens to carry an effects field must ignore it (unknown field).
    const std::string effects = "\"effects\":[" + delayEffectJson("f2") + "],";
    const std::string json =
        "{\"format\":\"daw.project\",\"version\":4,\"ppq\":960,\"nextId\":3,"
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],"
        "\"tracks\":[" +
        std::string("{\"id\":\"t1\",\"name\":\"T\",\"channel\":0,\"gain\":1.0,\"pan\":0.0,"
                    "\"mute\":false,\"solo\":false,\"route\":\"master\","
                    "\"instrument\":{\"id\":\"builtin.synth\",\"preset\":\"default\"},") +
        effects + "\"clips\":[],\"automation\":[]}]}";
    const LoadResult loaded = ProjectJson::read(json);
    CHECK(loaded.sourceVersion == 4);
    CHECK(loaded.project.tracks[0].effects.empty());
    // Even malformed effects content is not inspected by the v4 parser.
    const std::string badEffects = "\"effects\":\"not an array\",";
    const std::string badJson =
        "{\"format\":\"daw.project\",\"version\":4,\"ppq\":960,\"nextId\":2,"
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],"
        "\"tracks\":[" +
        std::string("{\"id\":\"t1\",\"name\":\"T\",\"channel\":0,\"gain\":1.0,\"pan\":0.0,"
                    "\"mute\":false,\"solo\":false,\"route\":\"master\","
                    "\"instrument\":{\"id\":\"builtin.synth\",\"preset\":\"default\"},") +
        badEffects + "\"clips\":[],\"automation\":[]}]}";
    CHECK(ProjectJson::read(badJson).project.tracks[0].effects.empty());
    const std::string text = ProjectJson::serialize(loaded.project);
    CHECK(text.find("      \"effects\": [],\n") != std::string::npos);
    CHECK(text.find("f2") == std::string::npos);
}

TEST_CASE(projectV3InputMigratesToV5) {
    const std::string json =
        "{\"format\":\"daw.project\",\"version\":3,\"ppq\":960,\"nextId\":4,"
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],"
        "\"markers\":[{\"id\":\"m3\",\"tick\":0,\"name\":\"Intro\"}],"
        "\"tracks\":[{\"id\":\"t1\",\"name\":\"T\",\"channel\":0,\"gain\":1.0,\"pan\":0.0,"
        "\"mute\":false,\"solo\":false,\"route\":\"master\","
        "\"instrument\":{\"id\":\"builtin.synth\",\"preset\":\"default\"},"
        "\"effects\":[{\"id\":\"f9\",\"kind\":\"delay\",\"enabled\":true,\"parameters\":[]}],"
        "\"clips\":[],\"automation\":[]}]}";
    const LoadResult loaded = ProjectJson::read(json);
    CHECK(loaded.sourceVersion == 3);
    CHECK(loaded.project.markers.size() == 1U);
    CHECK(loaded.project.tracks[0].effects.empty());
    CHECK(loaded.project.nextId == 4U);
    const std::string text = ProjectJson::serialize(loaded.project);
    CHECK(text.find("\"version\": 5,") != std::string::npos);
    CHECK(text.find("      \"effects\": [],\n") != std::string::npos);
    CHECK(text.find("f9") == std::string::npos);
}

TEST_CASE(projectV2InputMigratesToV5) {
    const std::string json =
        "{\"format\":\"daw.project\",\"version\":2,\"ppq\":960,\"nextId\":3,"
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],"
        "\"markers\":[{\"id\":\"m9\",\"tick\":0,\"name\":\"Dropped\"}],"
        "\"tracks\":[{\"id\":\"t1\",\"name\":\"T\",\"channel\":0,\"gain\":1.0,\"pan\":0.0,"
        "\"mute\":false,\"solo\":false,\"route\":\"master\","
        "\"instrument\":{\"id\":\"builtin.synth\",\"preset\":\"default\"},"
        "\"clips\":[],\"automation\":[]}]}";
    const LoadResult loaded = ProjectJson::read(json);
    CHECK(loaded.sourceVersion == 2);
    CHECK(loaded.project.markers.empty());
    CHECK(loaded.project.tracks[0].effects.empty());
    CHECK(loaded.project.nextId == 3U);
    const std::string text = ProjectJson::serialize(loaded.project);
    CHECK(text.find("\"version\": 5,") != std::string::npos);
    CHECK(text.find("      \"effects\": [],\n") != std::string::npos);
}

TEST_CASE(projectV1InputMigratesToV5KeepingIdAllocation) {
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
    const Project& project = loaded.project;
    CHECK(project.tracks[0].id == "t1");
    CHECK(project.tracks[0].clips[0].id == "c2");
    CHECK(project.tracks[0].clips[0].notes[0].id == "n3");
    CHECK(project.tracks[1].id == "t4");
    CHECK(project.tracks[1].clips[0].id == "c5");
    CHECK(project.tracks[1].clips[0].notes[0].id == "n6");
    CHECK(project.nextId == 7U);
    CHECK(project.tracks[0].effects.empty());
    CHECK(project.tracks[1].effects.empty());
    const std::string text = ProjectJson::serialize(project);
    CHECK(text.find("\"version\": 5,") != std::string::npos);
    CHECK(text.find("      \"effects\": [],\n") != std::string::npos);
}

// ---- v5 rejections ----

TEST_CASE(projectV5RejectsEffectsNotArray) {
    for (const char* field : {"\"effects\":{},", "\"effects\":\"none\",", "\"effects\":null,",
                              "\"effects\":5,"}) {
        CHECK(loadError(v5Doc("[" + v5Track("t1", field) + "]", "2")) ==
              "Project JSON: tracks[0].effects must be an array");
    }
}

TEST_CASE(projectV5RejectsEffectNotObject) {
    CHECK(loadError(v5Doc("[" + v5Track("t1", "\"effects\":[5],") + "]", "2")) ==
          "Project JSON: tracks[0].effects[0] must be an object");
    CHECK(loadError(v5Doc(
              "[" + v5Track("t1", "\"effects\":[" + delayEffectJson("f2") + ",[]],") + "]", "3")) ==
          "Project JSON: tracks[0].effects[1] must be an object");
    CHECK(loadError(v5Doc(
              "[" + v5Track("t1", "\"effects\":[" + delayEffectJson("f2") + ",null],") + "]", "3")) ==
          "Project JSON: tracks[0].effects[1] must be an object");
}

TEST_CASE(projectV5RejectsBadEffectFields) {
    const auto errorFor = [](const std::string& effect) {
        return loadError(v5Doc("[" + v5Track("t1", "\"effects\":[" + effect + "],") + "]", "3"));
    };
    const std::string params = "[{\"name\":\"delayMs\",\"value\":250},"
                               "{\"name\":\"feedback\",\"value\":0.3},"
                               "{\"name\":\"mix\",\"value\":0.5}]";
    // id
    CHECK(errorFor("{\"kind\":\"delay\",\"enabled\":true,\"parameters\":" + params + "}") ==
          "Project JSON: tracks[0].effects[0].id must be a string");
    CHECK(errorFor("{\"id\":5,\"kind\":\"delay\",\"enabled\":true,\"parameters\":" + params + "}") ==
          "Project JSON: tracks[0].effects[0].id must be a string");
    CHECK(errorFor("{\"id\":null,\"kind\":\"delay\",\"enabled\":true,\"parameters\":" + params + "}") ==
          "Project JSON: tracks[0].effects[0].id must be a string");
    // kind
    CHECK(errorFor("{\"id\":\"f2\",\"enabled\":true,\"parameters\":" + params + "}") ==
          "Project JSON: tracks[0].effects[0].kind must be a string");
    CHECK(errorFor("{\"id\":\"f2\",\"kind\":5,\"enabled\":true,\"parameters\":" + params + "}") ==
          "Project JSON: tracks[0].effects[0].kind must be a string");
    CHECK(errorFor("{\"id\":\"f2\",\"kind\":null,\"enabled\":true,\"parameters\":" + params + "}") ==
          "Project JSON: tracks[0].effects[0].kind must be a string");
    CHECK(errorFor("{\"id\":\"f2\",\"kind\":\"chorus\",\"enabled\":true,\"parameters\":" + params + "}") ==
          "Project JSON: tracks[0].effects[0].kind is not a known effect kind: chorus");
    CHECK(errorFor("{\"id\":\"f2\",\"kind\":\"EQ\",\"enabled\":true,\"parameters\":" + params + "}") ==
          "Project JSON: tracks[0].effects[0].kind is not a known effect kind: EQ");
    CHECK(errorFor("{\"id\":\"f2\",\"kind\":\"\",\"enabled\":true,\"parameters\":" + params + "}") ==
          "Project JSON: tracks[0].effects[0].kind is not a known effect kind: ");
    // enabled
    CHECK(errorFor("{\"id\":\"f2\",\"kind\":\"delay\",\"parameters\":" + params + "}") ==
          "Project JSON: tracks[0].effects[0].enabled must be a boolean");
    CHECK(errorFor("{\"id\":\"f2\",\"kind\":\"delay\",\"enabled\":1,\"parameters\":" + params + "}") ==
          "Project JSON: tracks[0].effects[0].enabled must be a boolean");
    CHECK(errorFor("{\"id\":\"f2\",\"kind\":\"delay\",\"enabled\":\"true\",\"parameters\":" + params + "}") ==
          "Project JSON: tracks[0].effects[0].enabled must be a boolean");
    // parameters
    CHECK(errorFor("{\"id\":\"f2\",\"kind\":\"delay\",\"enabled\":true}") ==
          "Project JSON: tracks[0].effects[0].parameters must be an array");
    CHECK(errorFor("{\"id\":\"f2\",\"kind\":\"delay\",\"enabled\":true,\"parameters\":{}}") ==
          "Project JSON: tracks[0].effects[0].parameters must be an array");
    CHECK(errorFor("{\"id\":\"f2\",\"kind\":\"delay\",\"enabled\":true,\"parameters\":null}") ==
          "Project JSON: tracks[0].effects[0].parameters must be an array");
    // Second effect's error path uses its own index.
    CHECK(loadError(v5Doc(
              "[" + v5Track("t1", "\"effects\":[" + delayEffectJson("f2") +
                                     ",{\"id\":\"f3\",\"kind\":5,\"enabled\":true,\"parameters\":[]}],") +
              "]",
              "4")) == "Project JSON: tracks[0].effects[1].kind must be a string");
}

TEST_CASE(projectV5RejectsBadParameterEntries) {
    const auto errorFor = [](const std::string& parameters) {
        return loadError(v5Doc(
            "[" + v5Track("t1", "\"effects\":[" + effectJson("f2", "delay", "true", parameters) + "],") +
                "]",
            "3"));
    };
    CHECK(errorFor("[5]") == "Project JSON: tracks[0].effects[0].parameters[0] must be an object");
    CHECK(errorFor("[{\"name\":\"delayMs\",\"value\":250},[]]") ==
          "Project JSON: tracks[0].effects[0].parameters[1] must be an object");
    CHECK(errorFor("[{\"value\":250}]") ==
          "Project JSON: tracks[0].effects[0].parameters[0].name must be a string");
    CHECK(errorFor("[{\"name\":5,\"value\":250}]") ==
          "Project JSON: tracks[0].effects[0].parameters[0].name must be a string");
    CHECK(errorFor("[{\"name\":null,\"value\":250}]") ==
          "Project JSON: tracks[0].effects[0].parameters[0].name must be a string");
    CHECK(errorFor("[{\"name\":\"delayMs\"}]") ==
          "Project JSON: tracks[0].effects[0].parameters[0].value must be a number");
    CHECK(errorFor("[{\"name\":\"delayMs\",\"value\":\"250\"}]") ==
          "Project JSON: tracks[0].effects[0].parameters[0].value must be a number");
    CHECK(errorFor("[{\"name\":\"delayMs\",\"value\":null}]") ==
          "Project JSON: tracks[0].effects[0].parameters[0].value must be a number");
    CHECK(errorFor("[{\"name\":\"delayMs\",\"value\":true}]") ==
          "Project JSON: tracks[0].effects[0].parameters[0].value must be a number");
    const std::string overflow = errorFor("[{\"name\":\"delayMs\",\"value\":1e999}]");
    CHECK(overflow.rfind("Project JSON: ", 0) == 0);
    CHECK(overflow.find("invalid JSON") != std::string::npos ||
          overflow == "Project JSON: tracks[0].effects[0].parameters[0].value must be a finite number");
}

TEST_CASE(projectV5RejectsEffectValidationErrors) {
    // Validation runs once after parsing, so core messages carry the at-path.
    CHECK(loadError(v5Doc("[" + v5Track("t1", "\"effects\":[" + delayEffectJson("") + "],") + "]", "3")) ==
          "Project JSON: ID must not be empty at /tracks/0/effects/0/id");
    CHECK(loadError(v5Doc("[" + v5Track("t1", "\"effects\":[" + delayEffectJson("x2") + "],") + "]", "3")) ==
          "Project JSON: invalid ID 'x2' at /tracks/0/effects/0/id");
    CHECK(loadError(v5Doc("[" + v5Track("t1", "\"effects\":[" + delayEffectJson("f1") + "],") + "]", "3")) ==
          "Project JSON: duplicate ID sequence in 'f1' at /tracks/0/effects/0/id");
    CHECK(loadError(v5Doc("[" + v5Track("t1", "\"effects\":[" + delayEffectJson("f2") + "],") + "]", "2")) ==
          "Project JSON: nextId must be greater than the largest assigned ID sequence (2) at /nextId");
    CHECK(loadError(v5Doc(
              "[" + v5Track("t1", "\"effects\":[" + delayEffectJson("f2") + "," +
                                     delayEffectJson("f2") + "],") +
              "]",
              "3")) == "Project JSON: duplicate ID sequence in 'f2' at /tracks/0/effects/1/id");
    CHECK(loadError(v5Doc("[" + v5Track("t1", "\"effects\":[" + delayEffectJson("f2", "0.96") + "],") + "]", "3")) ==
          "Project JSON: effect parameter 'feedback' out of range 0..0.95 at /tracks/0/effects/0/parameters/1/value");
    const std::string missingFeedback =
        "[{\"name\":\"delayMs\",\"value\":250},{\"name\":\"mix\",\"value\":0.5}]";
    CHECK(loadError(v5Doc(
              "[" + v5Track("t1", "\"effects\":[" + effectJson("f2", "delay", "true", missingFeedback) + "],") +
              "]",
              "3")) == "Project JSON: effect parameter 'feedback' is missing at /tracks/0/effects/0/parameters");
    // Unsorted and duplicated parameter names.
    const std::string unsorted =
        "[{\"name\":\"feedback\",\"value\":0.3},{\"name\":\"delayMs\",\"value\":250},"
        "{\"name\":\"mix\",\"value\":0.5}]";
    CHECK(loadError(v5Doc(
              "[" + v5Track("t1", "\"effects\":[" + effectJson("f2", "delay", "true", unsorted) + "],") +
              "]",
              "3")) == "Project JSON: effect parameters must be sorted by name at /tracks/0/effects/0/parameters/1");
    const std::string duplicated =
        "[{\"name\":\"delayMs\",\"value\":250},{\"name\":\"delayMs\",\"value\":250},"
        "{\"name\":\"feedback\",\"value\":0.3}]";
    CHECK(loadError(v5Doc(
              "[" + v5Track("t1", "\"effects\":[" + effectJson("f2", "delay", "true", duplicated) + "],") +
              "]",
              "3")) == "Project JSON: effect parameter 'delayMs' is duplicated at /tracks/0/effects/0/parameters/1");
    // Unknown parameter name for the kind.
    const std::string unknown =
        "[{\"name\":\"delayMs\",\"value\":250},{\"name\":\"feedback\",\"value\":0.3},"
        "{\"name\":\"mix\",\"value\":0.5},{\"name\":\"extra\",\"value\":1}]";
    CHECK(loadError(v5Doc(
              "[" + v5Track("t1", "\"effects\":[" + effectJson("f2", "delay", "true", unknown) + "],") +
              "]",
              "3")) == "Project JSON: effect parameter 'extra' is not valid for delay at /tracks/0/effects/0/parameters/3/name");
}

TEST_CASE(projectV5RejectsUnsupportedVersions) {
    const std::string tail =
        "\"ppq\":960,\"nextId\":1,"
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],\"tracks\":[]}";
    CHECK(loadError("{\"format\":\"daw.project\",\"version\":0," + tail) ==
          "Project JSON: unsupported version 0");
    CHECK(loadError("{\"format\":\"daw.project\",\"version\":6," + tail) ==
          "Project JSON: unsupported version 6");
    CHECK(loadError("{\"format\":\"daw.project\",\"version\":\"5\"," + tail) ==
          "Project JSON: project.version must be an integer");
    CHECK(loadError("{\"format\":\"daw.project\",\"version\":5.0," + tail) ==
          "Project JSON: project.version must be an integer");
    CHECK(loadError("{\"format\":\"daw.project\"," + tail) ==
          "Project JSON: project.version must be an integer");
}

// ---- performance ----

TEST_CASE(projectV5ThousandEffectsSerializePerformance) {
    Project project = baseProject();
    Track track;
    track.id = "t1";
    track.name = "T";
    // Start effect sequences at 2 so they do not clash with the track's sequence 1.
    project.nextId = 2;
    track.effects.reserve(1000);
    for (int i = 0; i < 1000; ++i) {
        track.effects.push_back(makeEffect(allocateId(project, IdKind::Effect), EffectKind::Eq));
    }
    project.tracks.push_back(std::move(track));

    const auto start = std::chrono::steady_clock::now();
    const std::string text = ProjectJson::serialize(project);
    const auto end = std::chrono::steady_clock::now();
    const double serializeMs = std::chrono::duration<double, std::milli>(end - start).count();
    std::cout << "project_json v5 perf (1000 effects): serialize=" << serializeMs << "ms\n";
    CHECK(text.find("\"version\": 5,") != std::string::npos);
    CHECK(text.find("\"id\": \"f1000\"") != std::string::npos);
    CHECK(serializeMs < 100.0);
}
