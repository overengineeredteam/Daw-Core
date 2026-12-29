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

Track makeTrack(const std::string& id, std::vector<Clip> clips = {}) {
    Track track;
    track.id = id;
    track.name = "T";
    track.clips = std::move(clips);
    return track;
}

Clip midiClip(const std::string& id) {
    Clip clip;
    clip.id = id;
    clip.startTick = 0;
    clip.lengthTicks = 960;
    clip.notes = {Note{"n3", 60, 100, 0, 0, 240}};
    return clip;
}

Project fullProject(int sourceCount) {
    Project project = baseProject();
    project.nextId = 20;
    project.markers = {Marker{"m1", 0, "Intro"}};
    if (sourceCount >= 1) {
        project.audioSources.push_back(AudioSource{"s5", "kick.wav", 48000, 2, 4800});
    }
    if (sourceCount >= 2) {
        project.audioSources.push_back(AudioSource{"s6", "snare.wav", 44100, 2, 100});
    }
    std::vector<Clip> clips;
    clips.push_back(midiClip("c2"));
    if (sourceCount >= 1) {
        Clip audio;
        audio.id = "c7";
        audio.startTick = 960;
        audio.lengthTicks = 480;
        audio.kind = ClipKind::Audio;
        audio.sourceId = "s5";
        audio.sourceOffsetTicks = 120;
        audio.gain = 0.5;
        audio.fadeInTicks = 60;
        audio.fadeOutTicks = 30;
        audio.loopEnabled = true;
        audio.loopTicks = 240;
        clips.push_back(audio);
    }
    project.tracks.push_back(makeTrack("t10", clips));
    return project;
}

std::string v4Doc(
    const std::string& markerField = "",
    const std::string& sourcesField = "",
    const std::string& tracks = "[]",
    const std::string& nextId = "20") {
    return "{\"format\":\"daw.project\",\"version\":5,\"ppq\":960,\"nextId\":" + nextId + "," +
           "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}]," +
           "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}]," +
           markerField + sourcesField + "\"tracks\":" + tracks + "}";
}

std::string trackJson(const std::string& clips = "[]") {
    return "{\"id\":\"t1\",\"name\":\"T\",\"channel\":0,\"gain\":1.0,\"pan\":0.0,"
           "\"mute\":false,\"solo\":false,\"route\":\"master\","
           "\"instrument\":{\"id\":\"builtin.synth\",\"preset\":\"default\"},"
           "\"clips\":" + clips + ",\"automation\":[]}";
}

std::string clipJson(const std::string& tail) {
    return "{\"id\":\"c2\",\"startTick\":0,\"lengthTicks\":960,\"notes\":[],"
           "\"controlEvents\":[]" + tail + "}";
}

}  // namespace

// ---- v4 structure and round trips ----

TEST_CASE(projectV4VersionConstantsMatch) {
    CHECK(kProjectVersion == 5);
    CHECK(ProjectJson::kVersion == 5);
    CHECK(LoadResult{}.sourceVersion == ProjectJson::kVersion);
    CHECK(LoadResult{}.sourceVersion == 5);
}

TEST_CASE(projectV4TopLevelOrderAndAudioSourcesText) {
    Project project = baseProject();
    const std::string emptyText = ProjectJson::serialize(project);
    CHECK(emptyText.find("\"version\": 5,") != std::string::npos);
    CHECK(emptyText.find("\"keySignatures\": [\n  ],\n"
                         "  \"markers\": [\n  ],\n"
                         "  \"audioSources\": [\n  ],\n"
                         "  \"tracks\": []\n") != std::string::npos);
    const auto pos = [&](const std::string& needle) { return emptyText.find(needle); };
    CHECK(pos("\"keySignatures\"") < pos("\"markers\""));
    CHECK(pos("\"markers\"") < pos("\"audioSources\""));
    CHECK(pos("\"audioSources\"") < pos("\"tracks\""));

    Project withSources = baseProject();
    withSources.audioSources = {AudioSource{"s5", "kick.wav", 48000, 2, 4800}};
    withSources.nextId = 6;
    const std::string text = ProjectJson::serialize(withSources);
    CHECK(text.find("  \"audioSources\": [\n"
                    "    { \"id\": \"s5\", \"path\": \"kick.wav\", \"sampleRate\": 48000, "
                    "\"channels\": 2, \"frameCount\": 4800 }\n"
                    "  ],\n"
                    "  \"tracks\": []\n") != std::string::npos);
    // Element key order.
    const auto sourcePos = text.find("\"id\": \"s5\"");
    CHECK(sourcePos != std::string::npos);
    CHECK(sourcePos < text.find("\"path\": \"kick.wav\"", sourcePos));
    CHECK(text.find("\"path\": \"kick.wav\"", sourcePos) <
          text.find("\"sampleRate\": 48000", sourcePos));
    CHECK(text.find("\"sampleRate\": 48000", sourcePos) <
          text.find("\"channels\": 2", sourcePos));
    CHECK(text.find("\"channels\": 2", sourcePos) <
          text.find("\"frameCount\": 4800", sourcePos));
}

TEST_CASE(projectV4ClipTextAndKeyOrder) {
    Project project = baseProject();
    project.tracks.push_back(makeTrack("t1", {midiClip("c2")}));
    project.nextId = 4;
    const std::string text = ProjectJson::serialize(project);
    CHECK(text.find("        {\n"
                    "          \"id\": \"c2\",\n"
                    "          \"startTick\": 0,\n"
                    "          \"lengthTicks\": 960,\n"
                    "          \"notes\": [\n"
                    "            { \"id\": \"n3\", \"pitch\": 60, \"velocity\": 100, "
                    "\"channel\": 0, \"startTick\": 0, \"durationTicks\": 240 }\n"
                    "          ],\n"
                    "          \"controlEvents\": [],\n"
                    "          \"kind\": \"midi\",\n"
                    "          \"sourceId\": \"\",\n"
                    "          \"sourceOffsetTicks\": 0,\n"
                    "          \"gain\": 1.0,\n"
                    "          \"fadeInTicks\": 0,\n"
                    "          \"fadeOutTicks\": 0,\n"
                    "          \"loopEnabled\": false,\n"
                    "          \"loopTicks\": 0\n"
                    "        }\n") != std::string::npos);

    // Audio clip: non-default values; controlEvents stays an empty array with trailing comma.
    Project audioProject = baseProject();
    audioProject.audioSources = {AudioSource{"s3", "tone.wav", 48000, 2, 4}};
    Clip clip;
    clip.id = "c4";
    clip.startTick = 960;
    clip.lengthTicks = 480;
    clip.kind = ClipKind::Audio;
    clip.sourceId = "s3";
    clip.sourceOffsetTicks = 10;
    clip.gain = 0.25;
    clip.fadeInTicks = 20;
    clip.fadeOutTicks = 30;
    clip.loopEnabled = true;
    clip.loopTicks = 120;
    audioProject.tracks.push_back(makeTrack("t1", {clip}));
    audioProject.nextId = 5;
    const std::string audioText = ProjectJson::serialize(audioProject);
    CHECK(audioText.find("          \"notes\": [],\n"
                         "          \"controlEvents\": [],\n"
                         "          \"kind\": \"audio\",\n"
                         "          \"sourceId\": \"s3\",\n"
                         "          \"sourceOffsetTicks\": 10,\n"
                         "          \"gain\": 0.25,\n"
                         "          \"fadeInTicks\": 20,\n"
                         "          \"fadeOutTicks\": 30,\n"
                         "          \"loopEnabled\": true,\n"
                         "          \"loopTicks\": 120\n"
                         "        }\n") != std::string::npos);

    // Non-empty controlEvents keeps the trailing comma before the audio keys.
    Project withControls = baseProject();
    Clip c = midiClip("c2");
    c.controlEvents = {ControlEvent{"e4", 0, ControlEventType::ControlChange, 0, 7, 100, 0}};
    withControls.tracks.push_back(makeTrack("t1", {c}));
    withControls.nextId = 5;
    const std::string controlText = ProjectJson::serialize(withControls);
    CHECK(controlText.find("          \"controlEvents\": [\n"
                           "            { \"id\": \"e4\", \"tick\": 0, \"type\": \"control_change\", "
                           "\"channel\": 0, \"number\": 7, \"value\": 100 }\n"
                           "          ],\n"
                           "          \"kind\": \"midi\",\n") != std::string::npos);
}

TEST_CASE(projectV4RoundTripsZeroOneTwoSources) {
    for (const int sourceCount : {0, 1, 2}) {
        const Project project = fullProject(sourceCount);
        const std::string text = ProjectJson::serialize(project);
        const LoadResult loaded = ProjectJson::read(text);
        CHECK(loaded.sourceVersion == ProjectJson::kVersion);
        CHECK(loaded.project == project);
        CHECK(loaded.project.audioSources.size() == static_cast<std::size_t>(sourceCount));
        CHECK(ProjectJson::serialize(loaded.project) == text);
        CHECK(text.find("\"version\": 5,") != std::string::npos);
        CHECK(text.find("\"effects\": [],") != std::string::npos);
        CHECK(text.find("sourceVersion") == std::string::npos);
    }
}

TEST_CASE(projectV4AudioClipDefaultsRoundTrip) {
    Project project = baseProject();
    project.audioSources = {AudioSource{"s3", "tone.wav", 48000, 2, 4}};
    Clip clip;
    clip.id = "c4";
    clip.startTick = 0;
    clip.lengthTicks = 50;
    clip.kind = ClipKind::Audio;
    clip.sourceId = "s3";
    project.tracks.push_back(makeTrack("t1", {clip}));
    project.nextId = 5;
    const std::string text = ProjectJson::serialize(project);
    CHECK(text.find("\"kind\": \"audio\",\n"
                    "          \"sourceId\": \"s3\",\n"
                    "          \"sourceOffsetTicks\": 0,\n"
                    "          \"gain\": 1.0,\n"
                    "          \"fadeInTicks\": 0,\n"
                    "          \"fadeOutTicks\": 0,\n"
                    "          \"loopEnabled\": false,\n"
                    "          \"loopTicks\": 0\n") != std::string::npos);
    const LoadResult loaded = ProjectJson::read(text);
    CHECK(loaded.project == project);
    CHECK(ProjectJson::serialize(loaded.project) == text);
}

// ---- omitted and unknown fields ----

TEST_CASE(projectV4AcceptsOmittedAudioSourcesAndClipFields) {
    // audioSources omitted entirely, and clip omits all eight new fields.
    const std::string json = v4Doc("", "",
                                   "[" + trackJson("[" + clipJson("") + "]") + "]");
    const LoadResult loaded = ProjectJson::read(json);
    CHECK(loaded.sourceVersion == 5);
    CHECK(loaded.project.audioSources.empty());
    CHECK(loaded.project.tracks[0].clips[0].kind == ClipKind::Midi);
    CHECK(loaded.project.tracks[0].clips[0].sourceId.empty());
    CHECK(loaded.project.tracks[0].clips[0].sourceOffsetTicks == 0);
    CHECK(loaded.project.tracks[0].clips[0].gain == 1.0);
    CHECK(loaded.project.tracks[0].clips[0].loopEnabled == false);
    CHECK(loaded.project.tracks[0].clips[0].loopTicks == 0);
    // Serialization still writes all eight fields and the empty audioSources array.
    const std::string text = ProjectJson::serialize(loaded.project);
    CHECK(text.find("\"audioSources\": [\n  ],\n") != std::string::npos);
    CHECK(text.find("\"kind\": \"midi\",\n") != std::string::npos);
}

TEST_CASE(projectV4AcceptsUnknownClipAndSourceFields) {
    const std::string sources =
        "\"audioSources\":[{\"id\":\"s3\",\"path\":\"tone.wav\",\"sampleRate\":48000,"
        "\"channels\":2,\"frameCount\":4,\"future\":true}],";
    const std::string cleanClip =
        "{\"id\":\"c2\",\"startTick\":0,\"lengthTicks\":960,\"notes\":[],"
        "\"controlEvents\":[],\"kind\":\"audio\",\"sourceId\":\"s3\",\"futureClipField\":1}";
    const std::string json = v4Doc("", sources, "[" + trackJson("[" + cleanClip + "]") + "]");
    const LoadResult loaded = ProjectJson::read(json);
    CHECK(loaded.project.audioSources.size() == 1U);
    CHECK((loaded.project.audioSources[0] == AudioSource{"s3", "tone.wav", 48000, 2, 4}));
    CHECK(loaded.project.tracks[0].clips[0].kind == ClipKind::Audio);
    CHECK(loaded.project.tracks[0].clips[0].sourceId == "s3");
}

TEST_CASE(projectV4OmittedSourceFieldsTakeDefaultsExceptIdAndPath) {
    // sampleRate/channels/frameCount are required by the v4 parser (requireInt/requireUnsigned).
    CHECK(loadError(v4Doc("", "\"audioSources\":[{\"id\":\"s3\"}],")) ==
          "Project JSON: audioSources[0].path must be a string");
}

// ---- version branches ----

TEST_CASE(projectV3InputMigratesToV4) {
    const std::string json =
        "{\"format\":\"daw.project\",\"version\":3,\"ppq\":960,\"nextId\":4,"
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],"
        "\"markers\":[{\"id\":\"m3\",\"tick\":0,\"name\":\"Intro\"}],"
        "\"tracks\":[{\"id\":\"t1\",\"name\":\"T\",\"channel\":0,\"gain\":1.0,\"pan\":0.0,"
        "\"mute\":false,\"solo\":false,\"route\":\"master\","
        "\"instrument\":{\"id\":\"builtin.synth\",\"preset\":\"default\"},"
        "\"clips\":[{\"id\":\"c2\",\"startTick\":0,\"lengthTicks\":960,\"notes\":[],"
        "\"controlEvents\":[],\"kind\":\"audio\",\"sourceId\":\"s9\",\"gain\":0.5,"
        "\"loopEnabled\":true,\"loopTicks\":10}],\"automation\":[]}],"
        "\"audioSources\":[{\"id\":\"s9\",\"path\":\"x.wav\",\"sampleRate\":48000,"
        "\"channels\":2,\"frameCount\":4}]}";
    const LoadResult loaded = ProjectJson::read(json);
    CHECK(loaded.sourceVersion == 3);
    CHECK(loaded.project.markers.size() == 1U);
    CHECK(loaded.project.audioSources.empty());
    const Clip& clip = loaded.project.tracks[0].clips[0];
    CHECK(clip.kind == ClipKind::Midi);
    CHECK(clip.sourceId.empty());
    CHECK(clip.sourceOffsetTicks == 0);
    CHECK(clip.gain == 1.0);
    CHECK(clip.fadeInTicks == 0);
    CHECK(clip.fadeOutTicks == 0);
    CHECK(!clip.loopEnabled);
    CHECK(clip.loopTicks == 0);
    const std::string text = ProjectJson::serialize(loaded.project);
    CHECK(text.find("\"version\": 5,") != std::string::npos);
    CHECK(text.find("\"effects\": [],") != std::string::npos);
    CHECK(text.find("\"audioSources\": [\n  ],\n") != std::string::npos);
    CHECK(text.find("\"kind\": \"midi\",\n") != std::string::npos);
    CHECK(ProjectJson::read(text).sourceVersion == 5);
}

TEST_CASE(projectV2InputMigratesToV4) {
    const std::string json =
        "{\"format\":\"daw.project\",\"version\":2,\"ppq\":960,\"nextId\":3,"
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],"
        "\"tracks\":[{\"id\":\"t1\",\"name\":\"T\",\"channel\":0,\"gain\":1.0,\"pan\":0.0,"
        "\"mute\":false,\"solo\":false,\"route\":\"master\","
        "\"instrument\":{\"id\":\"builtin.synth\",\"preset\":\"default\"},"
        "\"clips\":[],\"automation\":[]}]}";
    const LoadResult loaded = ProjectJson::read(json);
    CHECK(loaded.sourceVersion == 2);
    CHECK(loaded.project.audioSources.empty());
    CHECK(loaded.project.nextId == 3U);
    const std::string text = ProjectJson::serialize(loaded.project);
    CHECK(text.find("\"version\": 5,") != std::string::npos);
    CHECK(text.find("\"effects\": [],") != std::string::npos);
    CHECK(text.find("\"audioSources\": [\n  ],\n") != std::string::npos);
}

TEST_CASE(projectV1InputMigratesToV4) {
    const std::string json =
        "{\"format\":\"daw.project\",\"version\":1,\"ppq\":960,"
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],"
        "\"tracks\":[{\"name\":\"A\",\"notes\":[{\"pitch\":60,\"velocity\":100,\"channel\":0,"
        "\"startTick\":0,\"durationTicks\":10}],\"controlEvents\":[]}]}";
    const LoadResult loaded = ProjectJson::read(json);
    CHECK(loaded.sourceVersion == 1);
    CHECK(loaded.project.nextId == 4U);
    CHECK(loaded.project.tracks[0].id == "t1");
    CHECK(loaded.project.tracks[0].clips[0].id == "c2");
    CHECK(loaded.project.tracks[0].clips[0].notes[0].id == "n3");
    CHECK(loaded.project.tracks[0].clips[0].kind == ClipKind::Midi);
    CHECK(loaded.project.audioSources.empty());
    const std::string text = ProjectJson::serialize(loaded.project);
    CHECK(text.find("\"version\": 5,") != std::string::npos);
    CHECK(text.find("\"effects\": [],") != std::string::npos);
    CHECK(text.find("\"audioSources\": [\n  ],\n") != std::string::npos);
}

TEST_CASE(projectV4RejectsUnsupportedVersions) {
    CHECK(loadError("{\"format\":\"daw.project\",\"version\":0,\"ppq\":960,\"nextId\":1,"
                    "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
                    "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],"
                    "\"tracks\":[]}") == "Project JSON: unsupported version 0");
    CHECK(loadError("{\"format\":\"daw.project\",\"version\":6,\"ppq\":960,\"nextId\":1,"
                    "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
                    "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],"
                    "\"tracks\":[]}") == "Project JSON: unsupported version 6");
    CHECK(loadError("{\"format\":\"daw.project\",\"version\":\"4\",\"ppq\":960,\"nextId\":1,"
                    "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
                    "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],"
                    "\"tracks\":[]}") == "Project JSON: project.version must be an integer");
    CHECK(loadError("{\"format\":\"daw.project\",\"ppq\":960,\"nextId\":1,"
                    "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
                    "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],"
                    "\"tracks\":[]}") == "Project JSON: project.version must be an integer");
}

// ---- v4 clip parse errors ----

TEST_CASE(projectV4RejectsBadClipFieldTypes) {
    CHECK(loadError(v4Doc("", "", "[" + trackJson("[" + clipJson(",\"kind\":\"video\"") + "]") + "]")) ==
          "Project JSON: tracks[0].clips[0].kind must be \"midi\" or \"audio\"");
    CHECK(loadError(v4Doc("", "", "[" + trackJson("[" + clipJson(",\"kind\":5") + "]") + "]")) ==
          "Project JSON: tracks[0].clips[0].kind must be \"midi\" or \"audio\"");
    CHECK(loadError(v4Doc("", "", "[" + trackJson("[" + clipJson(",\"kind\":null") + "]") + "]")) ==
          "Project JSON: tracks[0].clips[0].kind must be \"midi\" or \"audio\"");
    CHECK(loadError(v4Doc("", "", "[" + trackJson("[" + clipJson(",\"sourceId\":5") + "]") + "]")) ==
          "Project JSON: tracks[0].clips[0].sourceId must be a string");
    CHECK(loadError(v4Doc("", "", "[" + trackJson("[" + clipJson(",\"sourceId\":null") + "]") + "]")) ==
          "Project JSON: tracks[0].clips[0].sourceId must be a string");
    CHECK(loadError(v4Doc("", "", "[" + trackJson("[" + clipJson(",\"sourceOffsetTicks\":1.5") + "]") + "]")) ==
          "Project JSON: tracks[0].clips[0].sourceOffsetTicks must be an integer tick");
    CHECK(loadError(v4Doc("", "", "[" + trackJson("[" + clipJson(",\"sourceOffsetTicks\":\"0\"") + "]") + "]")) ==
          "Project JSON: tracks[0].clips[0].sourceOffsetTicks must be an integer tick");
    CHECK(loadError(v4Doc("", "", "[" + trackJson("[" + clipJson(",\"sourceOffsetTicks\":-1") + "]") + "]")) ==
          "Project JSON: tracks[0].clips[0].sourceOffsetTicks is out of range");
    CHECK(loadError(v4Doc("", "", "[" + trackJson("[" + clipJson(",\"sourceOffsetTicks\":268435456") + "]") + "]")) ==
          "Project JSON: tracks[0].clips[0].sourceOffsetTicks is out of range");
    CHECK(loadError(v4Doc("", "", "[" + trackJson("[" + clipJson(",\"fadeInTicks\":-1") + "]") + "]")) ==
          "Project JSON: tracks[0].clips[0].fadeInTicks is out of range");
    CHECK(loadError(v4Doc("", "", "[" + trackJson("[" + clipJson(",\"fadeInTicks\":\"1\"") + "]") + "]")) ==
          "Project JSON: tracks[0].clips[0].fadeInTicks must be an integer tick");
    CHECK(loadError(v4Doc("", "", "[" + trackJson("[" + clipJson(",\"fadeOutTicks\":268435456") + "]") + "]")) ==
          "Project JSON: tracks[0].clips[0].fadeOutTicks is out of range");
    CHECK(loadError(v4Doc("", "", "[" + trackJson("[" + clipJson(",\"loopTicks\":1.5") + "]") + "]")) ==
          "Project JSON: tracks[0].clips[0].loopTicks must be an integer tick");
    CHECK(loadError(v4Doc("", "", "[" + trackJson("[" + clipJson(",\"loopTicks\":-1") + "]") + "]")) ==
          "Project JSON: tracks[0].clips[0].loopTicks is out of range");
    CHECK(loadError(v4Doc("", "", "[" + trackJson("[" + clipJson(",\"gain\":\"1\"") + "]") + "]")) ==
          "Project JSON: tracks[0].clips[0].gain must be a number");
    CHECK(loadError(v4Doc("", "", "[" + trackJson("[" + clipJson(",\"gain\":null") + "]") + "]")) ==
          "Project JSON: tracks[0].clips[0].gain must be a number");
    CHECK(loadError(v4Doc("", "", "[" + trackJson("[" + clipJson(",\"loopEnabled\":1") + "]") + "]")) ==
          "Project JSON: tracks[0].clips[0].loopEnabled must be a boolean");
    CHECK(loadError(v4Doc("", "", "[" + trackJson("[" + clipJson(",\"loopEnabled\":\"true\"") + "]") + "]")) ==
          "Project JSON: tracks[0].clips[0].loopEnabled must be a boolean");
    // Tracks are parsed before markers/audioSources, so the clip error wins.
    CHECK(loadError(v4Doc("\"markers\":{},",
                          "\"audioSources\":[{\"id\":\"s3\",\"path\":\"a.wav\",\"sampleRate\":48000,"
                          "\"channels\":2,\"frameCount\":1}],",
                          "[" + trackJson("[" + clipJson(",\"kind\":\"video\"") + "]") + "]")) ==
          "Project JSON: tracks[0].clips[0].kind must be \"midi\" or \"audio\"");
}

TEST_CASE(projectV4RejectsGainNotFinite) {
    // JSON cannot spell NaN/inf directly; an overflowing literal is either rejected at parse
    // time as invalid JSON or as a non-finite number depending on the parser.
    const std::string message =
        loadError(v4Doc("", "", "[" + trackJson("[" + clipJson(",\"gain\":1e999") + "]") + "]"));
    CHECK(message.rfind("Project JSON: ", 0) == 0);
    CHECK(message.find("invalid JSON") != std::string::npos ||
          message == "Project JSON: tracks[0].clips[0].gain must be a finite number");
}

// ---- v4 clip validation errors ----

TEST_CASE(projectV4RejectsMidiClipNonDefaultAudioFields) {
    CHECK(loadError(v4Doc("", "", "[" + trackJson("[" +
                          clipJson(",\"sourceId\":\"s3\"") + "]") + "]")) ==
          "Project JSON: midi clip must not have a sourceId at /tracks/0/clips/0/sourceId");
    CHECK(loadError(v4Doc("", "", "[" + trackJson("[" +
                          clipJson(",\"sourceOffsetTicks\":1") + "]") + "]")) ==
          "Project JSON: midi clip sourceOffsetTicks must be 0 at /tracks/0/clips/0/sourceOffsetTicks");
    CHECK(loadError(v4Doc("", "", "[" + trackJson("[" +
                          clipJson(",\"gain\":0.5") + "]") + "]")) ==
          "Project JSON: midi clip gain must be 1 at /tracks/0/clips/0/gain");
    CHECK(loadError(v4Doc("", "", "[" + trackJson("[" +
                          clipJson(",\"fadeInTicks\":1") + "]") + "]")) ==
          "Project JSON: midi clip fadeInTicks must be 0 at /tracks/0/clips/0/fadeInTicks");
    CHECK(loadError(v4Doc("", "", "[" + trackJson("[" +
                          clipJson(",\"fadeOutTicks\":1") + "]") + "]")) ==
          "Project JSON: midi clip fadeOutTicks must be 0 at /tracks/0/clips/0/fadeOutTicks");
    CHECK(loadError(v4Doc("", "", "[" + trackJson("[" +
                          clipJson(",\"kind\":\"midi\"") + "]") + "]")) == "");
}

TEST_CASE(projectV4RejectsAudioClipValidationErrors) {
    const std::string source =
        "\"audioSources\":[{\"id\":\"s3\",\"path\":\"tone.wav\",\"sampleRate\":48000,"
        "\"channels\":2,\"frameCount\":4}],";
    const auto audioClip = [&](const std::string& tail) {
        return "{\"id\":\"c2\",\"startTick\":0,\"lengthTicks\":960,\"notes\":[],"
               "\"controlEvents\":[]" + tail + "}";
    };
    CHECK(loadError(v4Doc("", source, "[" + trackJson("[" +
                          audioClip(",\"kind\":\"audio\"") + "]") + "]")) ==
          "Project JSON: audio clip sourceId must not be empty at /tracks/0/clips/0/sourceId");
    CHECK(loadError(v4Doc("", source, "[" + trackJson("[" +
                          audioClip(",\"kind\":\"audio\",\"sourceId\":\"s9\"") + "]") + "]")) ==
          "Project JSON: audio clip source 's9' does not exist at /tracks/0/clips/0/sourceId");
    CHECK(loadError(v4Doc("", source, "[" + trackJson(
                          "[{\"id\":\"c2\",\"startTick\":0,\"lengthTicks\":960,"
                          "\"notes\":[{\"id\":\"n4\",\"pitch\":60,\"velocity\":100,\"channel\":0,"
                          "\"startTick\":0,\"durationTicks\":10}],"
                          "\"controlEvents\":[],\"kind\":\"audio\",\"sourceId\":\"s3\"}]") + "]")) ==
          "Project JSON: audio clip must not contain notes at /tracks/0/clips/0/notes");
    CHECK(loadError(v4Doc("", source, "[" + trackJson(
                          "[{\"id\":\"c2\",\"startTick\":0,\"lengthTicks\":960,\"notes\":[],"
                          "\"controlEvents\":[{\"id\":\"e4\",\"tick\":0,\"type\":\"control_change\","
                          "\"channel\":0,\"number\":7,\"value\":100}],"
                          "\"kind\":\"audio\",\"sourceId\":\"s3\"}]") + "]")) ==
          "Project JSON: audio clip must not contain control events at /tracks/0/clips/0/controlEvents");
    CHECK(loadError(v4Doc("", source, "[" + trackJson("[" +
                          audioClip(",\"kind\":\"audio\",\"sourceId\":\"s3\",\"gain\":-0.5") + "]") + "]")) ==
          "Project JSON: audio clip gain must not be negative at /tracks/0/clips/0/gain");
    CHECK(loadError(v4Doc("", source, "[" + trackJson("[" +
                          audioClip(",\"kind\":\"audio\",\"sourceId\":\"s3\",\"loopEnabled\":true") + "]") + "]")) ==
          "Project JSON: clip loopTicks must be positive when loop is enabled at /tracks/0/clips/0/loopTicks");
    CHECK(loadError(v4Doc("", source, "[" + trackJson("[" +
                          audioClip(",\"kind\":\"audio\",\"sourceId\":\"s3\",\"loopTicks\":120") + "]") + "]")) ==
          "Project JSON: clip loopTicks must be 0 when loop is disabled at /tracks/0/clips/0/loopTicks");
    // Source reference resolves because audioSources is parsed before validation runs.
    CHECK(loadError(v4Doc("", source, "[" + trackJson("[" +
                          audioClip(",\"kind\":\"audio\",\"sourceId\":\"s3\",\"loopEnabled\":true,"
                                    "\"loopTicks\":120") + "]") + "]")) == "");
}

TEST_CASE(projectV4RejectsSamplerSourceReference) {
    const std::string samplerTrack =
        "{\"id\":\"t1\",\"name\":\"S\",\"channel\":0,\"gain\":1.0,\"pan\":0.0,"
        "\"mute\":false,\"solo\":false,\"route\":\"master\","
        "\"instrument\":{\"id\":\"builtin.sampler\",\"preset\":\"s9\"},"
        "\"clips\":[],\"automation\":[]}";
    CHECK(loadError(v4Doc("", "", "[" + samplerTrack + "]")) ==
          "Project JSON: sampler source 's9' does not exist at /tracks/0/instrument/preset");
    const std::string source =
        "\"audioSources\":[{\"id\":\"s9\",\"path\":\"snare.wav\",\"sampleRate\":48000,"
        "\"channels\":2,\"frameCount\":4}],";
    CHECK(loadError(v4Doc("", source, "[" + samplerTrack + "]")) == "");
}

// ---- v4 audioSources parse errors ----

TEST_CASE(projectV4RejectsBadAudioSources) {
    CHECK(loadError(v4Doc("", "\"audioSources\":{},")) ==
          "Project JSON: project.audioSources must be an array");
    CHECK(loadError(v4Doc("", "\"audioSources\":\"none\",")) ==
          "Project JSON: project.audioSources must be an array");
    CHECK(loadError(v4Doc("", "\"audioSources\":[5],")) ==
          "Project JSON: audioSources[0] must be an object");
    CHECK(loadError(v4Doc("", "\"audioSources\":[{\"path\":\"a.wav\",\"sampleRate\":48000,"
                              "\"channels\":2,\"frameCount\":4}],")) ==
          "Project JSON: audioSources[0].id must be a string");
    CHECK(loadError(v4Doc("", "\"audioSources\":[{\"id\":5,\"path\":\"a.wav\",\"sampleRate\":48000,"
                              "\"channels\":2,\"frameCount\":4}],")) ==
          "Project JSON: audioSources[0].id must be a string");
    CHECK(loadError(v4Doc("", "\"audioSources\":[{\"id\":\"s3\",\"path\":5,\"sampleRate\":48000,"
                              "\"channels\":2,\"frameCount\":4}],")) ==
          "Project JSON: audioSources[0].path must be a string");
    CHECK(loadError(v4Doc("", "\"audioSources\":[{\"id\":\"s3\",\"path\":\"a.wav\","
                              "\"sampleRate\":\"48000\",\"channels\":2,\"frameCount\":4}],")) ==
          "Project JSON: audioSources[0].sampleRate must be an integer");
    CHECK(loadError(v4Doc("", "\"audioSources\":[{\"id\":\"s3\",\"path\":\"a.wav\","
                              "\"sampleRate\":2147483648,\"channels\":2,\"frameCount\":4}],")) ==
          "Project JSON: audioSources[0].sampleRate is out of range");
    CHECK(loadError(v4Doc("", "\"audioSources\":[{\"id\":\"s3\",\"path\":\"a.wav\","
                              "\"sampleRate\":48000,\"channels\":1.5,\"frameCount\":4}],")) ==
          "Project JSON: audioSources[0].channels must be an integer");
    CHECK(loadError(v4Doc("", "\"audioSources\":[{\"id\":\"s3\",\"path\":\"a.wav\","
                              "\"sampleRate\":48000,\"channels\":2147483648,\"frameCount\":4}],")) ==
          "Project JSON: audioSources[0].channels is out of range");
    CHECK(loadError(v4Doc("", "\"audioSources\":[{\"id\":\"s3\",\"path\":\"a.wav\","
                              "\"sampleRate\":48000,\"channels\":2,\"frameCount\":\"4\"}],")) ==
          "Project JSON: audioSources[0].frameCount must be an integer");
    CHECK(loadError(v4Doc("", "\"audioSources\":[{\"id\":\"s3\",\"path\":\"a.wav\","
                              "\"sampleRate\":48000,\"channels\":2,\"frameCount\":-1}],")) ==
          "Project JSON: audioSources[0].frameCount must not be negative");
}

TEST_CASE(projectV4RejectsAudioSourceValidationErrors) {
    const auto sources = [](const std::string& source) {
        return "\"audioSources\":[" + source + "],";
    };
    CHECK(loadError(v4Doc("", sources("{\"id\":\"x3\",\"path\":\"a.wav\",\"sampleRate\":48000,"
                                      "\"channels\":2,\"frameCount\":4}"))) ==
          "Project JSON: invalid ID 'x3' at /audioSources/0/id");
    CHECK(loadError(v4Doc("", sources("{\"id\":\"s3\",\"path\":\"\",\"sampleRate\":48000,"
                                      "\"channels\":2,\"frameCount\":4}"))) ==
          "Project JSON: audio source path must not be empty at /audioSources/0/path");
    CHECK(loadError(v4Doc("", sources("{\"id\":\"s3\",\"path\":\"a.wav\",\"sampleRate\":0,"
                                      "\"channels\":2,\"frameCount\":4}"))) ==
          "Project JSON: audio source sampleRate out of range at /audioSources/0/sampleRate");
    CHECK(loadError(v4Doc("", sources("{\"id\":\"s3\",\"path\":\"a.wav\",\"sampleRate\":48000,"
                                      "\"channels\":1,\"frameCount\":4}"))) ==
          "Project JSON: audio source channels must be 2 at /audioSources/0/channels");
}

TEST_CASE(projectV4ReportsParseErrorsBeforeValidationErrors) {
    // A bad marker parse error is reported before an audioSources validation error.
    CHECK(loadError(v4Doc("\"markers\":[{\"id\":\"m1\",\"tick\":0}],",
                          "\"audioSources\":[{\"id\":\"s3\",\"path\":\"a.wav\",\"sampleRate\":48000,"
                          "\"channels\":1,\"frameCount\":4}],")) ==
          "Project JSON: markers[0].name must be a string");
    // Track parse errors are reported before marker parse errors.
    CHECK(loadError(v4Doc("\"markers\":{},",
                          "",
                          "[{\"id\":\"t1\"}]")) ==
          "Project JSON: tracks[0].name must be a string");
}

TEST_CASE(projectV4ThousandClipSerializePerformance) {
    Project project = baseProject();
    Track track;
    track.id = "t1";
    track.name = "T";
    project.nextId = 5000;
    track.clips.reserve(1000);
    for (int i = 0; i < 1000; ++i) {
        Clip clip;
        clip.id = allocateId(project, IdKind::Clip);
        clip.startTick = static_cast<Tick>(i) * 960;
        clip.lengthTicks = 960;
        clip.notes = {Note{allocateId(project, IdKind::Note), 60, 100, 0, 0, 240}};
        track.clips.push_back(std::move(clip));
    }
    project.tracks.push_back(std::move(track));

    const auto start = std::chrono::steady_clock::now();
    const std::string text = ProjectJson::serialize(project);
    const auto end = std::chrono::steady_clock::now();
    const double serializeMs = std::chrono::duration<double, std::milli>(end - start).count();
    std::cout << "project_json v4 perf (1000 clips): serialize=" << serializeMs << "ms\n";
    CHECK(text.find("\"version\": 5,") != std::string::npos);
    CHECK(text.find("\"effects\": [],") != std::string::npos);
    CHECK(serializeMs < 100.0);
}
