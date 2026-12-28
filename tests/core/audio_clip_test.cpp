#include "test_framework.hpp"

#include "daw/core/document.hpp"
#include "daw/io/project_json.hpp"

#include <chrono>
#include <cmath>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

using namespace daw::core;
using namespace daw::test;

namespace {

Project baseProject() {
    Project project;
    project.tempoMap = {TempoEvent{0, 500000}};
    project.timeSignatures = {TimeSignatureEvent{0, 4, 4}};
    return project;
}

Project projectWithSource() {
    Project project = baseProject();
    project.audioSources = {AudioSource{"s3", "kick.wav", 48000, 2, 4800}};
    project.nextId = 4;
    return project;
}

AudioSource validSource(const std::string& id = "s3") {
    return AudioSource{id, "kick.wav", 48000, 2, 4800};
}

Clip midiClip(const std::string& id = "c2") {
    return Clip{id, 0, 960, {}, {}};
}

Clip audioClip(const std::string& id = "c2", const std::string& sourceId = "s3") {
    Clip clip;
    clip.id = id;
    clip.startTick = 0;
    clip.lengthTicks = 960;
    clip.kind = ClipKind::Audio;
    clip.sourceId = sourceId;
    return clip;
}

Track trackWith(const std::string& id, std::vector<Clip> clips = {}) {
    Track track;
    track.id = id;
    track.name = "T";
    track.clips = std::move(clips);
    return track;
}

bool hasIssue(const Project& project, const std::string& expected) {
    for (const auto& issue : validateProject(project)) {
        if (issue == expected) return true;
    }
    return false;
}

std::string firstIssue(const Project& project) {
    const auto issues = validateProject(project);
    return issues.empty() ? std::string() : issues.front();
}

}  // namespace

TEST_CASE(clipKindNamesAndParsing) {
    CHECK(clipKindName(ClipKind::Midi) == "midi");
    CHECK(clipKindName(ClipKind::Audio) == "audio");
    CHECK(parseClipKind("midi") == ClipKind::Midi);
    CHECK(parseClipKind("audio") == ClipKind::Audio);
    CHECK(!parseClipKind("").has_value());
    CHECK(!parseClipKind("Midi").has_value());
    CHECK(!parseClipKind("midi ").has_value());
    CHECK(!parseClipKind("unknown").has_value());
}

TEST_CASE(clipDefaultsMatchModel) {
    const Clip clip;
    CHECK(clip.kind == ClipKind::Midi);
    CHECK(clip.sourceId.empty());
    CHECK(clip.sourceOffsetTicks == 0);
    CHECK(clip.gain == 1.0);
    CHECK(clip.fadeInTicks == 0);
    CHECK(clip.fadeOutTicks == 0);
    CHECK(!clip.loopEnabled);
    CHECK(clip.loopTicks == 0);

    // Existing five-field aggregate initialization stays valid.
    const Clip aggregate{"c2", 10, 20, {}, {}};
    CHECK((aggregate == Clip{"c2", 10, 20, {}, {}}));
    CHECK((aggregate == clip) == false);
}

TEST_CASE(audioSourceDefaultsAndEquality) {
    const AudioSource source;
    CHECK(source.id.empty());
    CHECK(source.path.empty());
    CHECK(source.sampleRate == 48000);
    CHECK(source.channels == 2);
    CHECK(source.frameCount == 0U);

    const AudioSource full{"s5", "kick.wav", 44100, 2, 4800};
    CHECK(full == (AudioSource{"s5", "kick.wav", 44100, 2, 4800}));
    CHECK((full == AudioSource{"s5", "kick.wav", 48000, 2, 4800}) == false);
    CHECK((full == AudioSource{"s5", "kick.wav", 44100, 1, 4800}) == false);
    CHECK((full == AudioSource{"s5", "kick.wav", 44100, 2, 4801}) == false);
    CHECK((full == AudioSource{"s6", "kick.wav", 44100, 2, 4800}) == false);

    Project project;
    CHECK(project.audioSources.empty());
}

TEST_CASE(audioSourceIdKindUsesSPrefix) {
    CHECK(parseId("s5", IdKind::AudioSource) == (ParsedId{IdKind::AudioSource, 5}));
    CHECK(formatId(IdKind::AudioSource, 5) == "s5");
    CHECK(!parseId("s5", IdKind::Note).has_value());
    CHECK(!parseId("n5", IdKind::AudioSource).has_value());
    CHECK(!parseId("s0", IdKind::AudioSource).has_value());
    CHECK(!parseId("s05", IdKind::AudioSource).has_value());
    CHECK(!parseId("s", IdKind::AudioSource).has_value());
    CHECK(!parseId("s5x", IdKind::AudioSource).has_value());

    Project project;
    CHECK(allocateId(project, IdKind::AudioSource) == "s1");
    CHECK(project.nextId == 2U);
}

TEST_CASE(sortProjectKeepsAudioSourceOrder) {
    Project project = projectWithSource();
    project.audioSources.push_back(AudioSource{"s5", "a.wav", 48000, 2, 10});
    project.audioSources.push_back(AudioSource{"s4", "b.wav", 48000, 2, 20});
    project.tracks.push_back(trackWith("t2", {audioClip("c6")}));
    sortProject(project);
    CHECK(project.audioSources.size() == 3U);
    CHECK(project.audioSources[0].id == "s3");
    CHECK(project.audioSources[1].id == "s5");
    CHECK(project.audioSources[2].id == "s4");
}

TEST_CASE(validateAcceptsValidAudioProjects) {
    Project project = projectWithSource();
    project.tracks.push_back(trackWith("t1", {midiClip("c2")}));
    project.tracks.push_back(trackWith("t4", {audioClip("c5")}));
    project.nextId = 6;
    CHECK(validateProject(project).empty());

    // Audio clips take gain 0 and loop settings.
    project.tracks[1].clips[0].gain = 0.0;
    project.tracks[1].clips[0].loopEnabled = true;
    project.tracks[1].clips[0].loopTicks = 480;
    CHECK(validateProject(project).empty());

    // Midi clips may loop too.
    Project midi = baseProject();
    Clip clip = midiClip("c2");
    clip.loopEnabled = true;
    clip.loopTicks = 480;
    midi.tracks.push_back(trackWith("t1", {clip}));
    midi.nextId = 3;
    CHECK(validateProject(midi).empty());
}

TEST_CASE(validateRejectsAudioSourceFields) {
    Project project = projectWithSource();
    project.audioSources[0].id = "";
    CHECK(hasIssue(project, "ID must not be empty at /audioSources/0/id"));

    project = projectWithSource();
    project.audioSources[0].id = "s0";
    CHECK(hasIssue(project, "invalid ID 's0' at /audioSources/0/id"));

    project = projectWithSource();
    project.audioSources[0].id = "s5";
    project.audioSources.push_back(validSource("s5"));
    CHECK(hasIssue(project, "duplicate ID sequence in 's5' at /audioSources/1/id"));

    project = projectWithSource();
    project.audioSources[0].path = "";
    CHECK(hasIssue(project, "audio source path must not be empty at /audioSources/0/path"));

    project = projectWithSource();
    project.audioSources[0].sampleRate = 0;
    CHECK(hasIssue(project, "audio source sampleRate out of range at /audioSources/0/sampleRate"));
    project.audioSources[0].sampleRate = -48000;
    CHECK(hasIssue(project, "audio source sampleRate out of range at /audioSources/0/sampleRate"));
    project.audioSources[0].sampleRate = 0x7FFFFFFF;
    CHECK(validateProject(project).empty());

    project = projectWithSource();
    project.audioSources[0].channels = 1;
    CHECK(hasIssue(project, "audio source channels must be 2 at /audioSources/0/channels"));
    project.audioSources[0].channels = 0;
    CHECK(hasIssue(project, "audio source channels must be 2 at /audioSources/0/channels"));
}

TEST_CASE(validateRejectsMidiClipAudioFields) {
    Project base = baseProject();
    base.tracks.push_back(trackWith("t1", {midiClip("c2")}));
    base.nextId = 3;
    CHECK(validateProject(base).empty());

    Project project = base;
    project.tracks[0].clips[0].sourceId = "s3";
    CHECK(hasIssue(project, "midi clip must not have a sourceId at /tracks/0/clips/0/sourceId"));

    project = base;
    project.tracks[0].clips[0].sourceOffsetTicks = 1;
    CHECK(hasIssue(project,
                   "midi clip sourceOffsetTicks must be 0 at /tracks/0/clips/0/sourceOffsetTicks"));
    project.tracks[0].clips[0].sourceOffsetTicks = -1;
    CHECK(hasIssue(project,
                   "midi clip sourceOffsetTicks must be 0 at /tracks/0/clips/0/sourceOffsetTicks"));

    project = base;
    project.tracks[0].clips[0].gain = 0.5;
    CHECK(hasIssue(project, "midi clip gain must be 1 at /tracks/0/clips/0/gain"));
    project.tracks[0].clips[0].gain = 0.0;
    CHECK(hasIssue(project, "midi clip gain must be 1 at /tracks/0/clips/0/gain"));

    project = base;
    project.tracks[0].clips[0].fadeInTicks = 1;
    CHECK(hasIssue(project, "midi clip fadeInTicks must be 0 at /tracks/0/clips/0/fadeInTicks"));

    project = base;
    project.tracks[0].clips[0].fadeOutTicks = 1;
    CHECK(hasIssue(project, "midi clip fadeOutTicks must be 0 at /tracks/0/clips/0/fadeOutTicks"));
}

TEST_CASE(validateRejectsAudioClipFields) {
    Project base = projectWithSource();
    base.tracks.push_back(trackWith("t1", {audioClip("c2")}));
    base.nextId = 4;
    CHECK(validateProject(base).empty());

    Project project = base;
    project.tracks[0].clips[0].sourceId.clear();
    CHECK(hasIssue(project, "audio clip sourceId must not be empty at /tracks/0/clips/0/sourceId"));

    project = base;
    project.tracks[0].clips[0].sourceId = "s9";
    CHECK(hasIssue(project, "audio clip source 's9' does not exist at /tracks/0/clips/0/sourceId"));

    project = base;
    project.tracks[0].clips[0].notes.push_back(Note{"n5", 60, 100, 0, 0, 10});
    CHECK(hasIssue(project, "audio clip must not contain notes at /tracks/0/clips/0/notes"));

    project = base;
    project.tracks[0].clips[0].controlEvents.push_back(
        ControlEvent{"e5", 0, ControlEventType::ControlChange, 0, 7, 100, 0});
    CHECK(hasIssue(project,
                   "audio clip must not contain control events at /tracks/0/clips/0/controlEvents"));

    project = base;
    project.tracks[0].clips[0].gain = std::numeric_limits<double>::quiet_NaN();
    CHECK(hasIssue(project, "audio clip gain must be finite at /tracks/0/clips/0/gain"));
    project.tracks[0].clips[0].gain = std::numeric_limits<double>::infinity();
    CHECK(hasIssue(project, "audio clip gain must be finite at /tracks/0/clips/0/gain"));

    project = base;
    project.tracks[0].clips[0].gain = -0.1;
    CHECK(hasIssue(project, "audio clip gain must not be negative at /tracks/0/clips/0/gain"));

    project = base;
    project.tracks[0].clips[0].sourceOffsetTicks = -1;
    CHECK(hasIssue(project, "sourceOffsetTicks out of range at /tracks/0/clips/0/sourceOffsetTicks"));
    project.tracks[0].clips[0].sourceOffsetTicks = kMaxTick + 1;
    CHECK(hasIssue(project, "sourceOffsetTicks out of range at /tracks/0/clips/0/sourceOffsetTicks"));

    project = base;
    project.tracks[0].clips[0].fadeInTicks = -1;
    CHECK(hasIssue(project, "fadeInTicks out of range at /tracks/0/clips/0/fadeInTicks"));
    project.tracks[0].clips[0].fadeInTicks = kMaxTick + 1;
    CHECK(hasIssue(project, "fadeInTicks out of range at /tracks/0/clips/0/fadeInTicks"));

    project = base;
    project.tracks[0].clips[0].fadeOutTicks = -1;
    CHECK(hasIssue(project, "fadeOutTicks out of range at /tracks/0/clips/0/fadeOutTicks"));
    project.tracks[0].clips[0].fadeOutTicks = kMaxTick + 1;
    CHECK(hasIssue(project, "fadeOutTicks out of range at /tracks/0/clips/0/fadeOutTicks"));
}

TEST_CASE(validateRejectsLoopFieldCombinations) {
    for (const bool audio : {false, true}) {
        Project base = audio ? projectWithSource() : baseProject();
        base.tracks.push_back(trackWith("t1", {audio ? audioClip("c2") : midiClip("c2")}));
        base.nextId = audio ? 4 : 3;
        CHECK(validateProject(base).empty());

        Project project = base;
        project.tracks[0].clips[0].loopTicks = -1;
        CHECK(hasIssue(project, "clip loopTicks out of range at /tracks/0/clips/0/loopTicks"));
        project.tracks[0].clips[0].loopTicks = kMaxTick + 1;
        CHECK(hasIssue(project, "clip loopTicks out of range at /tracks/0/clips/0/loopTicks"));

        project = base;
        project.tracks[0].clips[0].loopEnabled = true;
        CHECK(hasIssue(project,
                       "clip loopTicks must be positive when loop is enabled at /tracks/0/clips/0/loopTicks"));

        project = base;
        project.tracks[0].clips[0].loopEnabled = false;
        project.tracks[0].clips[0].loopTicks = 480;
        CHECK(hasIssue(project,
                       "clip loopTicks must be 0 when loop is disabled at /tracks/0/clips/0/loopTicks"));

        // Range is checked before the combination rule.
        project = base;
        project.tracks[0].clips[0].loopEnabled = true;
        project.tracks[0].clips[0].loopTicks = kMaxTick + 1;
        CHECK(firstIssue(project) ==
              "clip loopTicks out of range at /tracks/0/clips/0/loopTicks");
    }
}

TEST_CASE(validateRejectsSamplerSourceReference) {
    Project project = projectWithSource();
    Track sampler = trackWith("t1");
    sampler.instrument = Instrument{"builtin.sampler", "s3"};
    project.tracks.push_back(sampler);
    project.nextId = 5;
    CHECK(validateProject(project).empty());

    project.tracks[0].instrument.preset = "s9";
    CHECK(hasIssue(project, "sampler source 's9' does not exist at /tracks/0/instrument/preset"));

    // Other instruments are not checked against audioSources.
    project.tracks[0].instrument = Instrument{"builtin.synth", "s9"};
    CHECK(validateProject(project).empty());
}

TEST_CASE(validateOrderCoreThenMarkersThenAudioSourcesThenTracks) {
    // Marker sequence clash with a track ID is reported on the later-visited track.
    Project project = baseProject();
    project.markers = {Marker{"m1", 0, "A"}};
    project.tracks.push_back(trackWith("t1"));
    project.nextId = 2;
    CHECK(firstIssue(project) == "duplicate ID sequence in 't1' at /tracks/0/id");

    // Audio source sequence clash with a track ID is reported on the later-visited track too.
    project = projectWithSource();
    project.audioSources[0].id = "s5";
    project.tracks.push_back(trackWith("t5"));
    project.nextId = 6;
    CHECK(firstIssue(project) == "duplicate ID sequence in 't5' at /tracks/0/id");

    // Marker validation errors come before audio source validation errors.
    project = projectWithSource();
    project.markers = {Marker{"m2", 10, "B"}, Marker{"m1", 0, "A"}};
    project.audioSources[0].path.clear();
    project.nextId = 6;
    CHECK(firstIssue(project) == "markers must be sorted by tick then id at /markers/1");

    // Audio source validation errors come before track errors.
    project = projectWithSource();
    project.audioSources[0].channels = 1;
    project.tracks.push_back(trackWith("t1"));
    project.tracks[0].channel = 16;
    project.nextId = 6;
    CHECK(firstIssue(project) == "audio source channels must be 2 at /audioSources/0/channels");

    // Timeline errors come before markers.
    project = baseProject();
    project.tempoMap.clear();
    project.markers = {Marker{"m2", 10, "B"}, Marker{"m1", 0, "A"}};
    CHECK(firstIssue(project) == "tempoMap must not be empty at /tempoMap");
}

TEST_CASE(validateNextIdCoversAudioSourceSequences) {
    Project project = projectWithSource();
    project.audioSources[0].id = "s9";
    project.nextId = 9;
    CHECK(firstIssue(project) ==
          "nextId must be greater than the largest assigned ID sequence (9) at /nextId");
    project.nextId = 10;
    CHECK(validateProject(project).empty());
}

TEST_CASE(audioClipThousandValidatePerformance) {
    Project project = projectWithSource();
    project.nextId = 4;
    Track track;
    track.id = "t4";
    track.name = "Audio";
    project.nextId = 2000;
    track.clips.reserve(1000);
    for (int i = 0; i < 1000; ++i) {
        Clip clip;
        clip.id = allocateId(project, IdKind::Clip);
        clip.startTick = static_cast<Tick>(i) * 960;
        clip.lengthTicks = 960;
        clip.kind = ClipKind::Audio;
        clip.sourceId = "s3";
        clip.fadeInTicks = 120;
        clip.fadeOutTicks = 120;
        track.clips.push_back(std::move(clip));
    }
    project.tracks.push_back(std::move(track));

    const auto start = std::chrono::steady_clock::now();
    const auto issues = validateProject(project);
    const auto end = std::chrono::steady_clock::now();
    const double validateMs = std::chrono::duration<double, std::milli>(end - start).count();
    std::cout << "audio clip perf (1000 clips): validate=" << validateMs << "ms\n";

    CHECK(issues.empty());
    CHECK(validateMs < 100.0);
}

TEST_CASE(audioClipThousandSerializePerformance) {
    Project project = projectWithSource();
    Track track;
    track.id = "t4";
    track.name = "Audio";
    project.nextId = 2000;
    track.clips.reserve(1000);
    for (int i = 0; i < 1000; ++i) {
        Clip clip;
        clip.id = allocateId(project, IdKind::Clip);
        clip.startTick = static_cast<Tick>(i) * 960;
        clip.lengthTicks = 960;
        clip.kind = ClipKind::Audio;
        clip.sourceId = "s3";
        clip.gain = 0.5;
        clip.fadeInTicks = 120;
        clip.fadeOutTicks = 120;
        clip.loopEnabled = true;
        clip.loopTicks = 480;
        track.clips.push_back(std::move(clip));
    }
    project.tracks.push_back(std::move(track));

    const auto start = std::chrono::steady_clock::now();
    const std::string text = daw::io::ProjectJson::serialize(project);
    const auto end = std::chrono::steady_clock::now();
    const double serializeMs = std::chrono::duration<double, std::milli>(end - start).count();
    std::cout << "audio clip perf (1000 clips): serialize=" << serializeMs << "ms\n";

    CHECK(text.find("\"kind\": \"audio\"") != std::string::npos);
    CHECK(serializeMs < 100.0);
}
