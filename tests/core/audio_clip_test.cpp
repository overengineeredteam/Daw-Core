#include "test_framework.hpp"

#include "daw/core/commands.hpp"
#include "daw/core/document.hpp"
#include "daw/core/editor.hpp"
#include "daw/core/query.hpp"
#include "daw/io/project_json.hpp"

#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <limits>
#include <optional>
#include <string>
#include <utility>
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

namespace {

// Source s3 plus track t4 with midi clip c5 (no notes); nextId 6.
Project audioCommandProject() {
    Project project = projectWithSource();
    project.tracks.push_back(trackWith("t4", {midiClip("c5")}));
    project.nextId = 6;
    return project;
}

// Sources s3/s8, track t4 with audio clip c5 (s3) and midi clip c6; nextId 9.
Project audioEditProject() {
    Project project = baseProject();
    project.audioSources = {AudioSource{"s3", "kick.wav", 48000, 2, 4800},
                            AudioSource{"s8", "snare.wav", 44100, 2, 100}};
    Clip audio = audioClip("c5");
    audio.sourceOffsetTicks = 60;
    audio.gain = 0.5;
    audio.fadeInTicks = 30;
    audio.fadeOutTicks = 40;
    Track track = trackWith("t4", {audio, midiClip("c6")});
    project.tracks.push_back(track);
    project.nextId = 9;
    return project;
}

// Source s3, midi track t4 with c5 (note n6, CC e7), audio track t8 with audio clip c9.
Project midiAndAudioClipProject() {
    Project project = baseProject();
    project.audioSources = {validSource("s3")};
    Clip midi{"c5", 0, 960, {Note{"n6", 60, 100, 0, 0, 120}},
              {ControlEvent{"e7", 0, ControlEventType::ControlChange, 0, 7, 100, 0}}};
    project.tracks.push_back(trackWith("t4", {midi}));
    project.tracks.push_back(trackWith("t8", {audioClip("c9")}));
    project.nextId = 10;
    return project;
}

CommandResult execCommand(Editor& editor, EditCommand command) {
    const std::vector<EditCommand> commands{std::move(command)};
    return editor.executeBatch(commands, editor.version());
}

std::string commandError(Editor& editor, EditCommand command) {
    try {
        (void)execCommand(editor, std::move(command));
    } catch (const CommandError& error) {
        return error.what();
    }
    return {};
}

}  // namespace

TEST_CASE(audioCommandsAddAudioSourceAllocatesIdAndCounts) {
    const AddAudioSourceCommand defaults;
    CHECK(defaults.sampleRate == 48000);
    CHECK(defaults.channels == 2);
    CHECK(defaults.frameCount == 0U);

    const Project base = audioCommandProject();
    Editor editor(base);
    const CommandResult result =
        execCommand(editor, AddAudioSourceCommand{"lead.wav", 44100, 2, 1234});
    CHECK(result.createdIds == (std::vector<std::string>{"s6"}));
    CHECK(result.affectedAudioSources == 1U);
    CHECK(result.affectedTracks == 0U);
    CHECK(result.affectedClips == 0U);
    CHECK(result.affectedNotes == 0U);
    CHECK(result.affectedControlEvents == 0U);
    CHECK(result.affectedMarkers == 0U);
    CHECK(editor.project().audioSources.size() == 2U);
    CHECK((editor.project().audioSources.back() == AudioSource{"s6", "lead.wav", 44100, 2, 1234}));
    CHECK(editor.project().nextId == 7U);
    CHECK(editor.version() == 1U);
    CHECK(validateProject(editor.project()).empty());

    const Project after = editor.project();
    CHECK(editor.undo());
    CHECK(editor.version() == 2U);
    CHECK(editor.project().audioSources.size() == 1U);
    CHECK(editor.project().nextId == 7U);  // allocated sequence stays taken
    CHECK(editor.redo());
    CHECK(editor.project() == after);

    // Sample rate bounds are inclusive.
    Editor boundary(base);
    CHECK(execCommand(boundary, AddAudioSourceCommand{"a.wav", 1, 2, 0}).affectedAudioSources == 1U);
    CHECK(execCommand(boundary, AddAudioSourceCommand{"b.wav", 0x7FFFFFFF, 2, 0})
              .affectedAudioSources == 1U);
}

TEST_CASE(audioCommandsAddAudioSourceValidation) {
    const Project base = audioCommandProject();
    Editor editor(base);
    CHECK(commandError(editor, AddAudioSourceCommand{"", 48000, 2, 0}) ==
          "path must not be empty");
    CHECK(commandError(editor, AddAudioSourceCommand{"", 0, 1, 0}) == "path must not be empty");
    CHECK(commandError(editor, AddAudioSourceCommand{"a.wav", 0, 2, 0}) ==
          "sampleRate out of range 1..0x7FFFFFFF");
    CHECK(commandError(editor, AddAudioSourceCommand{"a.wav", -48000, 2, 0}) ==
          "sampleRate out of range 1..0x7FFFFFFF");
    CHECK(commandError(editor, AddAudioSourceCommand{"a.wav", 48000, 1, 0}) == "channels must be 2");
    // 0x80000000 does not fit in int; the range error is reached with -2147483647 - 1.
    CHECK(commandError(editor, AddAudioSourceCommand{"a.wav", -2147483647 - 1, 2, 0}) ==
          "sampleRate out of range 1..0x7FFFFFFF");
    CHECK(commandError(editor, AddAudioSourceCommand{"a.wav", 48000, 3, 0}) == "channels must be 2");
    CHECK(commandError(editor, AddAudioSourceCommand{"a.wav", 48000, 0, 0}) == "channels must be 2");
    CHECK(editor.project() == base);

    // A failing batch leaves project, version and history untouched.
    Editor failing(base);
    try {
        failing.executeBatch(
            std::vector<EditCommand>{AddAudioSourceCommand{"ok.wav"},
                                     AddAudioSourceCommand{"bad.wav", 48000, 1, 0}},
            0);
        CHECK(false);
    } catch (const CommandError&) {
    }
    CHECK(failing.project() == base);
    CHECK(failing.version() == 0U);
    CHECK(!failing.canUndo());
}

TEST_CASE(audioCommandsRemoveAudioSourceChecksReferences) {
    Project project = baseProject();
    project.audioSources = {AudioSource{"s3", "kick.wav", 48000, 2, 4800},
                            AudioSource{"s7", "hat.wav", 48000, 2, 10}};
    Track audioTrack = trackWith("t4", {audioClip("c5", "s3")});
    project.tracks.push_back(audioTrack);
    project.nextId = 8;
    CHECK(validateProject(project).empty());

    // Unreferenced source is removed.
    Editor editor(project);
    const CommandResult removed = execCommand(editor, RemoveAudioSourceCommand{"s7"});
    CHECK(removed.affectedAudioSources == 1U);
    CHECK(removed.createdIds.empty());
    CHECK(removed.affectedClips == 0U);
    CHECK(editor.project().audioSources.size() == 1U);
    CHECK(editor.project().audioSources[0].id == "s3");
    const Project after = editor.project();
    CHECK(editor.undo());
    CHECK(editor.project() == project);
    CHECK(editor.redo());
    CHECK(editor.project() == after);

    // Referenced by an audio clip.
    CHECK(commandError(editor, RemoveAudioSourceCommand{"s3"}) ==
          "audio source 's3' is in use");
    // Missing source.
    CHECK(commandError(editor, RemoveAudioSourceCommand{"s9"}) ==
          "audio source 's9' does not exist");
    CHECK(commandError(editor, RemoveAudioSourceCommand{""}) ==
          "audio source '' does not exist");
    CHECK(editor.project() == after);
    CHECK(editor.version() == 3U);

    // Referenced by a sampler track.
    Editor samplerEditor(project);
    const std::vector<EditCommand> addSampler{
        AddTrackCommand{"Sampler", std::nullopt, std::nullopt, std::nullopt, std::nullopt,
                        std::nullopt, Instrument{"builtin.sampler", "s3"}}};
    (void)samplerEditor.executeBatch(addSampler, samplerEditor.version());
    CHECK(commandError(samplerEditor, RemoveAudioSourceCommand{"s3"}) ==
          "audio source 's3' is in use");
    // s7 is still unreferenced and can be removed.
    CHECK(commandError(samplerEditor, RemoveAudioSourceCommand{"s7"}) == "");

    // Only builtin.sampler preset counts as a sampler reference.
    Project nonSampler = baseProject();
    nonSampler.audioSources = {AudioSource{"s3", "kick.wav", 48000, 2, 4800}};
    Track synthTrack = trackWith("t1");
    synthTrack.instrument = Instrument{"builtin.synth", "s3"};
    nonSampler.tracks.push_back(synthTrack);
    nonSampler.nextId = 4;
    Editor nonSamplerEditor(nonSampler);
    CHECK(commandError(nonSamplerEditor, RemoveAudioSourceCommand{"s3"}) == "");
    CHECK(nonSamplerEditor.project().audioSources.empty());

    // A sampler track referencing s7 blocks s7 even without audio clips.
    Project samplerOnly = baseProject();
    samplerOnly.audioSources = {AudioSource{"s7", "hat.wav", 48000, 2, 10}};
    Track s = trackWith("t1");
    s.instrument = Instrument{"builtin.sampler", "s7"};
    samplerOnly.tracks.push_back(s);
    samplerOnly.nextId = 8;
    Editor samplerOnlyEditor(samplerOnly);
    CHECK(commandError(samplerOnlyEditor, RemoveAudioSourceCommand{"s7"}) ==
          "audio source 's7' is in use");
    CHECK(samplerOnlyEditor.project() == samplerOnly);
}

TEST_CASE(audioCommandsAddAudioClipFieldsDefaultsAndSorting) {
    const Project base = audioCommandProject();
    Editor editor(base);
    const CommandResult minimal =
        execCommand(editor, AddAudioClipCommand{"t4", 960, 480, "s3"});
    CHECK(minimal.createdIds == (std::vector<std::string>{"c6"}));
    CHECK(minimal.affectedClips == 1U);
    CHECK(minimal.affectedAudioSources == 0U);
    CHECK(minimal.affectedNotes == 0U);
    CHECK(minimal.affectedControlEvents == 0U);
    CHECK(editor.project().nextId == 7U);
    CHECK(validateProject(editor.project()).empty());
    const Clip& added = editor.project().tracks[0].clips[1];
    CHECK(added.id == "c6");
    CHECK(added.startTick == 960);
    CHECK(added.lengthTicks == 480);
    CHECK(added.kind == ClipKind::Audio);
    CHECK(added.sourceId == "s3");
    CHECK(added.sourceOffsetTicks == 0);
    CHECK(added.gain == 1.0);
    CHECK(added.fadeInTicks == 0);
    CHECK(added.fadeOutTicks == 0);
    CHECK(!added.loopEnabled);
    CHECK(added.loopTicks == 0);
    CHECK(added.notes.empty());
    CHECK(added.controlEvents.empty());
    // Clips stay sorted by startTick.
    CHECK(editor.project().tracks[0].clips[0].id == "c5");

    // Undo / redo round trip.
    const Project after = editor.project();
    CHECK(editor.undo());
    CHECK(editor.project().audioSources == base.audioSources);
    CHECK(editor.project().tracks == base.tracks);
    CHECK(editor.project().nextId == 7U);
    CHECK(editor.redo());
    CHECK(editor.project() == after);

    // All optional fields provided.
    Editor full(base);
    const CommandResult all = execCommand(
        full, AddAudioClipCommand{"t4", 0, 960, "s3", 120, 0.5, 60, 90, true, 240});
    CHECK(all.createdIds == (std::vector<std::string>{"c6"}));
    CHECK(all.affectedClips == 1U);
    CHECK(validateProject(full.project()).empty());
    const Clip& fullClip = full.project().tracks[0].clips[1];
    CHECK(fullClip.id == "c6");
    CHECK(fullClip.startTick == 0);
    CHECK(fullClip.sourceOffsetTicks == 120);
    CHECK(fullClip.gain == 0.5);
    CHECK(fullClip.fadeInTicks == 60);
    CHECK(fullClip.fadeOutTicks == 90);
    CHECK(fullClip.loopEnabled);
    CHECK(fullClip.loopTicks == 240);
    // Same start tick: id strings compare lexicographically, so "c5" now precedes "c6".
    CHECK(full.project().tracks[0].clips[0].id == "c5");
}

TEST_CASE(audioCommandsAddAudioClipValidationOrderAndMessages) {
    const Project base = audioCommandProject();
    Editor editor(base);
    CHECK(commandError(editor, AddAudioClipCommand{"t9", -1, -1, "s9"}) ==
          "track 't9' does not exist");
    CHECK(commandError(editor, AddAudioClipCommand{"t4", -1, -1, "s9", 0, -1.0, -1, -1, true, 0}) ==
          "clip startTick must not be negative");
    CHECK(commandError(editor, AddAudioClipCommand{"t4", kMaxTick + 1, -1, "s9"}) ==
          "clip startTick out of range");
    CHECK(commandError(editor, AddAudioClipCommand{"t4", 0, -1, "s9", 0, -1.0, -1, -1, true, 0}) ==
          "clip lengthTicks must not be negative");
    CHECK(commandError(editor,
                       AddAudioClipCommand{"t4", kMaxTick, 1, "s9", 0, -1.0, -1, -1, true, 0}) ==
          "clip startTick + lengthTicks exceeds 0x0FFFFFFF");
    CHECK(commandError(editor, AddAudioClipCommand{"t4", 0, 0, ""}) ==
          "audio clip source '' does not exist");
    CHECK(commandError(editor, AddAudioClipCommand{"t4", 0, 0, "s9", 0, -1.0, -1, -1, true, 0}) ==
          "audio clip source 's9' does not exist");
    CHECK(commandError(editor, AddAudioClipCommand{
                                 "t4", 0, 0, "s3", -1,
                                 std::numeric_limits<double>::quiet_NaN(), -1, -1, true, 0}) ==
          "audio clip gain must be finite");
    CHECK(commandError(editor, AddAudioClipCommand{
                                 "t4", 0, 0, "s3", -1,
                                 std::numeric_limits<double>::infinity(), -1, -1, true, 0}) ==
          "audio clip gain must be finite");
    CHECK(commandError(editor, AddAudioClipCommand{"t4", 0, 0, "s3", -1, -0.1, -1, -1, true, 0}) ==
          "audio clip gain must not be negative");
    CHECK(commandError(editor, AddAudioClipCommand{"t4", 0, 0, "s3", -1, 1.0, -1, -1, true, 0}) ==
          "sourceOffsetTicks out of range 0..0x0FFFFFFF");
    CHECK(commandError(editor, AddAudioClipCommand{"t4", 0, 0, "s3", kMaxTick + 1, 1.0, -1, -1,
                                                   true, 0}) ==
          "sourceOffsetTicks out of range 0..0x0FFFFFFF");
    CHECK(commandError(editor, AddAudioClipCommand{"t4", 0, 0, "s3", 0, 1.0, -1, -1, true, 0}) ==
          "fadeInTicks out of range 0..0x0FFFFFFF");
    CHECK(commandError(editor, AddAudioClipCommand{"t4", 0, 0, "s3", 0, 1.0, kMaxTick + 1, -1,
                                                   true, 0}) ==
          "fadeInTicks out of range 0..0x0FFFFFFF");
    CHECK(commandError(editor, AddAudioClipCommand{"t4", 0, 0, "s3", 0, 1.0, 0, -1, true, 0}) ==
          "fadeOutTicks out of range 0..0x0FFFFFFF");
    CHECK(commandError(editor, AddAudioClipCommand{"t4", 0, 0, "s3", 0, 1.0, 0, kMaxTick + 1,
                                                   true, 0}) ==
          "fadeOutTicks out of range 0..0x0FFFFFFF");
    CHECK(commandError(editor, AddAudioClipCommand{"t4", 0, 0, "s3", 0, 1.0, 0, 0, true, -1}) ==
          "clip loopTicks out of range 0..0x0FFFFFFF");
    CHECK(commandError(editor, AddAudioClipCommand{"t4", 0, 0, "s3", 0, 1.0, 0, 0, false,
                                                   kMaxTick + 1}) ==
          "clip loopTicks out of range 0..0x0FFFFFFF");
    CHECK(commandError(editor, AddAudioClipCommand{"t4", 0, 0, "s3", 0, 1.0, 0, 0, true, 0}) ==
          "clip loopTicks must be positive when loop is enabled");
    // Range is checked before the combination rule.
    CHECK(commandError(editor, AddAudioClipCommand{"t4", 0, 0, "s3", 0, 1.0, 0, 0, true,
                                                   kMaxTick + 1}) ==
          "clip loopTicks out of range 0..0x0FFFFFFF");
    CHECK(commandError(editor, AddAudioClipCommand{"t4", 0, 0, "s3", 0, 1.0, 0, 0, false, 240}) ==
          "clip loopTicks must be 0 when loop is disabled");
    // Default loopEnabled=false with loopTicks set is rejected the same way.
    CHECK(commandError(editor, AddAudioClipCommand{"t4", 0, 0, "s3", 0, 1.0, 0, 0,
                                                   std::nullopt, 240}) ==
          "clip loopTicks must be 0 when loop is disabled");

    // None of the failures changed state.
    CHECK(editor.project() == base);
    CHECK(editor.version() == 0U);
    CHECK(!editor.canUndo());

    // Boundary values are valid.
    CHECK(commandError(editor, AddAudioClipCommand{"t4", 0, 0, "s3", kMaxTick, 0.0, kMaxTick,
                                                   kMaxTick, true, kMaxTick}) == "");
    CHECK(validateProject(editor.project()).empty());
}

TEST_CASE(audioCommandsSetAudioClipUpdatesOnlyProvidedFields) {
    const Project base = audioEditProject();
    Editor editor(base);

    // Only sourceId.
    const CommandResult sourceOnly =
        execCommand(editor, SetAudioClipCommand{"c5", std::string("s8"), std::nullopt,
                                                std::nullopt, std::nullopt, std::nullopt});
    CHECK(sourceOnly.affectedClips == 1U);
    CHECK(sourceOnly.createdIds.empty());
    CHECK(sourceOnly.affectedAudioSources == 0U);
    const Clip& afterSource = editor.project().tracks[0].clips[0];
    CHECK(afterSource.sourceId == "s8");
    CHECK(afterSource.sourceOffsetTicks == 60);
    CHECK(afterSource.gain == 0.5);
    CHECK(afterSource.fadeInTicks == 30);
    CHECK(afterSource.fadeOutTicks == 40);

    // Only gain (0 is allowed).
    execCommand(editor, SetAudioClipCommand{"c5", std::nullopt, std::nullopt, 0.25, std::nullopt,
                                            std::nullopt});
    CHECK(editor.project().tracks[0].clips[0].gain == 0.25);
    CHECK(editor.project().tracks[0].clips[0].sourceId == "s8");
    execCommand(editor, SetAudioClipCommand{"c5", std::nullopt, std::nullopt, 0.0, std::nullopt,
                                            std::nullopt});
    CHECK(editor.project().tracks[0].clips[0].gain == 0.0);

    // Only fadeIn / fadeOut / sourceOffsetTicks.
    execCommand(editor, SetAudioClipCommand{"c5", std::nullopt, std::nullopt, std::nullopt, 10,
                                            std::nullopt});
    CHECK(editor.project().tracks[0].clips[0].fadeInTicks == 10);
    execCommand(editor, SetAudioClipCommand{"c5", std::nullopt, std::nullopt, std::nullopt,
                                            std::nullopt, 20});
    CHECK(editor.project().tracks[0].clips[0].fadeOutTicks == 20);
    execCommand(editor, SetAudioClipCommand{"c5", std::nullopt, 90, std::nullopt, std::nullopt,
                                            std::nullopt});
    CHECK(editor.project().tracks[0].clips[0].sourceOffsetTicks == 90);
    const Clip& edited = editor.project().tracks[0].clips[0];
    CHECK(edited.sourceId == "s8");
    CHECK(edited.gain == 0.0);
    CHECK(edited.fadeInTicks == 10);
    CHECK(edited.fadeOutTicks == 20);
    CHECK(edited.sourceOffsetTicks == 90);
    CHECK(validateProject(editor.project()).empty());

    // All fields omitted succeeds, changes nothing and counts once.
    const Project beforeNoFields = editor.project();
    const std::uint64_t versionBefore = editor.version();
    const CommandResult noFields = execCommand(editor, SetAudioClipCommand{"c5"});
    CHECK(noFields.affectedClips == 1U);
    CHECK(noFields.createdIds.empty());
    CHECK(editor.project() == beforeNoFields);
    CHECK(editor.version() == versionBefore + 1U);

    // Undo / redo round trip.
    Editor roundTrip(base);
    (void)execCommand(roundTrip, SetAudioClipCommand{"c5", std::string("s8"), 90, 0.25, 10, 20});
    const Project after = roundTrip.project();
    CHECK(roundTrip.undo());
    CHECK(roundTrip.project().tracks == base.tracks);
    CHECK(roundTrip.redo());
    CHECK(roundTrip.project() == after);

    // Errors: missing clip, midi clip (checked before parameters), field validation.
    Editor failing(base);
    CHECK(commandError(failing, SetAudioClipCommand{"c99"}) == "clip 'c99' does not exist");
    CHECK(commandError(failing, SetAudioClipCommand{"c6"}) == "clip 'c6' is not an audio clip");
    CHECK(commandError(failing, SetAudioClipCommand{"c6", std::string("s9"), -1, -5.0, -1, -1}) ==
          "clip 'c6' is not an audio clip");
    CHECK(commandError(failing, SetAudioClipCommand{"c5", std::string("")}) ==
          "audio clip source '' does not exist");
    CHECK(commandError(failing, SetAudioClipCommand{"c5", std::string("s9")}) ==
          "audio clip source 's9' does not exist");
    CHECK(commandError(failing, SetAudioClipCommand{
                                 "c5", std::nullopt, std::nullopt,
                                 std::numeric_limits<double>::quiet_NaN()}) ==
          "audio clip gain must be finite");
    CHECK(commandError(failing, SetAudioClipCommand{
                                 "c5", std::nullopt, std::nullopt,
                                 std::numeric_limits<double>::infinity()}) ==
          "audio clip gain must be finite");
    CHECK(commandError(failing, SetAudioClipCommand{"c5", std::nullopt, std::nullopt, -0.5}) ==
          "audio clip gain must not be negative");
    CHECK(commandError(failing, SetAudioClipCommand{"c5", std::nullopt, -1}) ==
          "sourceOffsetTicks out of range 0..0x0FFFFFFF");
    CHECK(commandError(failing, SetAudioClipCommand{"c5", std::nullopt, kMaxTick + 1}) ==
          "sourceOffsetTicks out of range 0..0x0FFFFFFF");
    CHECK(commandError(failing, SetAudioClipCommand{"c5", std::nullopt, std::nullopt,
                                                    std::nullopt, -1}) ==
          "fadeInTicks out of range 0..0x0FFFFFFF");
    CHECK(commandError(failing, SetAudioClipCommand{"c5", std::nullopt, std::nullopt,
                                                    std::nullopt, kMaxTick + 1}) ==
          "fadeInTicks out of range 0..0x0FFFFFFF");
    CHECK(commandError(failing, SetAudioClipCommand{"c5", std::nullopt, std::nullopt,
                                                    std::nullopt, std::nullopt, -1}) ==
          "fadeOutTicks out of range 0..0x0FFFFFFF");
    CHECK(commandError(failing, SetAudioClipCommand{"c5", std::nullopt, std::nullopt,
                                                    std::nullopt, std::nullopt, kMaxTick + 1}) ==
          "fadeOutTicks out of range 0..0x0FFFFFFF");
    // Field validation order: sourceId, gain, sourceOffsetTicks, fadeInTicks, fadeOutTicks.
    CHECK(commandError(failing, SetAudioClipCommand{"c5", std::string("s9"), -1, -1.0, -1, -1}) ==
          "audio clip source 's9' does not exist");
    CHECK(commandError(failing, SetAudioClipCommand{"c5", std::nullopt, -1, -1.0, -1, -1}) ==
          "audio clip gain must not be negative");
    CHECK(commandError(failing, SetAudioClipCommand{"c5", std::nullopt, -1, 1.0, -1, -1}) ==
          "sourceOffsetTicks out of range 0..0x0FFFFFFF");
    CHECK(commandError(failing, SetAudioClipCommand{"c5", std::nullopt, 0, 1.0, -1, -1}) ==
          "fadeInTicks out of range 0..0x0FFFFFFF");
    CHECK(failing.project() == base);
    CHECK(failing.version() == 0U);
    CHECK(!failing.canUndo());

    // Direct apply() also validates before mutating, so a failing call leaves the clip intact.
    Project direct = base;
    CommandResult directResult;
    bool threw = false;
    try {
        apply(SetAudioClipCommand{"c5", std::nullopt, 0, 0.25, 0, -1}, direct, directResult);
    } catch (const CommandError&) {
        threw = true;
    }
    CHECK(threw);
    CHECK(direct == base);
    CHECK(directResult.affectedClips == 0U);
}

TEST_CASE(audioCommandsSetClipLoopAppliesToBothKinds) {
    const Project project = audioEditProject();
    Editor editor(project);
    const CommandResult midiLoop = execCommand(editor, SetClipLoopCommand{"c6", true, 480});
    CHECK(midiLoop.affectedClips == 1U);
    CHECK(midiLoop.createdIds.empty());
    CHECK(validateProject(editor.project()).empty());
    const auto midiClip = findClip(editor.project(), "c6");
    CHECK(midiClip.has_value());
    CHECK(midiClip->loopEnabled);
    CHECK(midiClip->loopTicks == 480);
    // Midi clip audio fields remain at their defaults.
    CHECK(midiClip->kind == ClipKind::Midi);
    CHECK(midiClip->sourceId.empty());
    CHECK(midiClip->gain == 1.0);

    const CommandResult audioLoop = execCommand(editor, SetClipLoopCommand{"c5", true, 240});
    CHECK(audioLoop.affectedClips == 1U);
    const auto audio = findClip(editor.project(), "c5");
    CHECK(audio.has_value());
    CHECK(audio->loopEnabled);
    CHECK(audio->loopTicks == 240);
    CHECK(audio->sourceId == "s3");
    CHECK(validateProject(editor.project()).empty());

    // Turning loop off requires loopTicks 0.
    execCommand(editor, SetClipLoopCommand{"c5", false, 0});
    CHECK(findClip(editor.project(), "c5")->loopEnabled == false);
    CHECK(findClip(editor.project(), "c5")->loopTicks == 0);
    execCommand(editor, SetClipLoopCommand{"c6", false, 0});
    CHECK(findClip(editor.project(), "c6")->loopEnabled == false);
    CHECK(findClip(editor.project(), "c6")->loopTicks == 0);
    CHECK(validateProject(editor.project()).empty());

    // Undo / redo round trip.
    Editor roundTrip(project);
    (void)execCommand(roundTrip, SetClipLoopCommand{"c5", true, kMaxTick});
    const Project after = roundTrip.project();
    CHECK(roundTrip.undo());
    CHECK(roundTrip.project().tracks == project.tracks);
    CHECK(roundTrip.redo());
    CHECK(roundTrip.project() == after);

    // Errors on both kinds; order is range then combination.
    Editor failing(project);
    CHECK(commandError(failing, SetClipLoopCommand{"c99", true, 480}) ==
          "clip 'c99' does not exist");
    for (const char* clipId : {"c5", "c6"}) {
        CHECK(commandError(failing, SetClipLoopCommand{clipId, false, -1}) ==
              "clip loopTicks out of range 0..0x0FFFFFFF");
        CHECK(commandError(failing, SetClipLoopCommand{clipId, false, kMaxTick + 1}) ==
              "clip loopTicks out of range 0..0x0FFFFFFF");
        CHECK(commandError(failing, SetClipLoopCommand{clipId, true, 0}) ==
              "clip loopTicks must be positive when loop is enabled");
        CHECK(commandError(failing, SetClipLoopCommand{clipId, true, kMaxTick + 1}) ==
              "clip loopTicks out of range 0..0x0FFFFFFF");
        CHECK(commandError(failing, SetClipLoopCommand{clipId, false, 240}) ==
              "clip loopTicks must be 0 when loop is disabled");
    }
    CHECK(failing.project() == project);
    CHECK(failing.version() == 0U);
    CHECK(!failing.canUndo());
}

TEST_CASE(midiCommandsRejectAudioClips) {
    const Project base = midiAndAudioClipProject();
    Editor editor(base);
    const std::string audioError = "clip 'c9' is not a midi clip";

    // Set-type commands reject immediately after finding the clip, before validating the
    // remaining parameters (invalid payloads included).
    CHECK(commandError(editor, AddNotesCommand{"c9", {NewNote{200, 0, 99, -5, -5}}}) == audioError);
    CHECK(commandError(editor, AddNotesCommand{"c9", {}}) == audioError);
    CHECK(commandError(editor, RemoveNotesCommand{"c9", {"n999"}}) == audioError);
    CHECK(commandError(editor, MoveNotesCommand{"c9", {"n999"}, 1000000000}) == audioError);
    CHECK(commandError(editor, SetNoteVelocityCommand{"c9", {"n999"}, 0}) == audioError);
    CHECK(commandError(editor, SetNoteDurationCommand{"c9", {"n999"}, -1}) == audioError);
    CHECK(commandError(editor, QuantizeNotesCommand{"c9", 0, std::nullopt}) == audioError);
    CHECK(commandError(editor, QuantizeNotesCommand{"c9", 240, std::vector<std::string>{"n999"}}) ==
          audioError);
    CHECK(commandError(editor, AddControlEventsCommand{
                                 "c9", {NewControlEvent{-1, ControlEventType::ControlChange, 99,
                                                        std::nullopt, std::nullopt,
                                                        std::nullopt}}}) == audioError);
    CHECK(commandError(editor, AddControlEventsCommand{"c9", {}}) == audioError);
    CHECK(commandError(editor, RemoveControlEventsCommand{"c9", {"e999"}}) == audioError);
    CHECK(commandError(editor, SetControlEventCommand{"c9", "e999", -1, std::nullopt, 99, 999,
                                                      999, 999}) == audioError);
    CHECK(commandError(editor, SplitClipCommand{"c9", -1}) == audioError);
    CHECK(commandError(editor, SplitClipCommand{"c9", 0}) == audioError);

    // Missing clips still report the existing (non-midi-specific) error first.
    CHECK(commandError(editor, AddNotesCommand{"c99", {}}) == "clip 'c99' does not exist");
    CHECK(commandError(editor, SplitClipCommand{"c99", 0}) == "clip 'c99' does not exist");
    CHECK(commandError(editor, QuantizeNotesCommand{"c99", 0, std::nullopt}) ==
          "clip 'c99' does not exist");

    // The batch is rejected as a whole: no partial changes, version unchanged.
    try {
        editor.executeBatch(std::vector<EditCommand>{MoveClipCommand{"c5", 10}, SplitClipCommand{"c9", 480}},
                            editor.version());
        CHECK(false);
    } catch (const CommandError&) {
    }
    CHECK(editor.project() == base);
    CHECK(editor.version() == 0U);
    CHECK(!editor.canUndo());

    // Midi clips still work with these commands.
    Editor midiEditor(base);
    CHECK(commandError(midiEditor, AddNotesCommand{"c5", {NewNote{60, 100, std::nullopt, 0, 10}}}) ==
          "");
    CHECK(commandError(midiEditor, QuantizeNotesCommand{"c5", 240, std::nullopt}) == "");
    CHECK(commandError(midiEditor, SplitClipCommand{"c5", 480}) == "");
}

TEST_CASE(mergeClipsRejectsAudioClipsInFirstThenSecondOrder) {
    Project project = baseProject();
    project.audioSources = {validSource("s3")};
    // Track t4 holds audio c5 (0..960), midi c6 (960..1920), audio c7 (1920..2880).
    Clip first = audioClip("c5");
    first.lengthTicks = 960;
    Clip midi = midiClip("c6");
    midi.startTick = 960;
    Clip last = audioClip("c7");
    last.startTick = 1920;
    project.tracks.push_back(trackWith("t4", {first, midi, last}));
    project.nextId = 8;
    CHECK(validateProject(project).empty());

    Editor editor(project);
    CHECK(commandError(editor, MergeClipsCommand{"c5", "c6"}) ==
          "clip 'c5' is not a midi clip");
    CHECK(commandError(editor, MergeClipsCommand{"c6", "c5"}) ==
          "clip 'c5' is not a midi clip");
    CHECK(commandError(editor, MergeClipsCommand{"c6", "c7"}) ==
          "clip 'c7' is not a midi clip");
    // Both audio: the first clip's ID is reported.
    CHECK(commandError(editor, MergeClipsCommand{"c5", "c7"}) ==
          "clip 'c5' is not a midi clip");
    CHECK(commandError(editor, MergeClipsCommand{"c7", "c5"}) ==
          "clip 'c7' is not a midi clip");
    // Missing clips are reported before the midi-kind check.
    CHECK(commandError(editor, MergeClipsCommand{"c5", "c99"}) ==
          "clip 'c99' does not exist");
    CHECK(editor.project() == project);
    CHECK(editor.version() == 0U);
}

TEST_CASE(audioClipsAllowMoveResizeRemoveAndRemoveTrack) {
    const Project base = midiAndAudioClipProject();
    Editor editor(base);

    // move_clip only changes startTick and validates the window bounds.
    CHECK(commandError(editor, MoveClipCommand{"c9", -1}) ==
          "clip startTick must not be negative");
    CHECK(commandError(editor, MoveClipCommand{"c9", kMaxTick}) ==
          "clip startTick + lengthTicks exceeds 0x0FFFFFFF");
    const CommandResult moved = execCommand(editor, MoveClipCommand{"c9", 480});
    CHECK(moved.affectedClips == 1U);
    CHECK(moved.affectedNotes == 0U);
    CHECK(moved.affectedControlEvents == 0U);
    const auto afterMove = findClip(editor.project(), "c9");
    CHECK(afterMove.has_value());
    CHECK(afterMove->startTick == 480);
    CHECK(afterMove->lengthTicks == 960);
    CHECK(afterMove->kind == ClipKind::Audio);
    CHECK(afterMove->sourceId == "s3");
    CHECK(validateProject(editor.project()).empty());

    // resize_clip only changes lengthTicks.
    CHECK(commandError(editor, ResizeClipCommand{"c9", -1}) ==
          "clip lengthTicks must not be negative");
    CHECK(commandError(editor, ResizeClipCommand{"c9", kMaxTick}) ==
          "clip startTick + lengthTicks exceeds 0x0FFFFFFF");
    const CommandResult resized = execCommand(editor, ResizeClipCommand{"c9", 240});
    CHECK(resized.affectedClips == 1U);
    const auto afterResize = findClip(editor.project(), "c9");
    CHECK(afterResize->startTick == 480);
    CHECK(afterResize->lengthTicks == 240);
    CHECK(afterResize->sourceId == "s3");
    CHECK(validateProject(editor.project()).empty());

    // remove_clip counts the clip only; audio clips have no notes or control events.
    const CommandResult removed = execCommand(editor, RemoveClipCommand{"c9"});
    CHECK(removed.affectedClips == 1U);
    CHECK(removed.affectedNotes == 0U);
    CHECK(removed.affectedControlEvents == 0U);
    CHECK(!findClip(editor.project(), "c9").has_value());

    // remove_track counts clips, and zero notes/control events for audio clips.
    Editor trackEditor(base);
    const CommandResult trackRemoved = execCommand(trackEditor, RemoveTrackCommand{"t8"});
    CHECK(trackRemoved.affectedTracks == 1U);
    CHECK(trackRemoved.affectedClips == 1U);
    CHECK(trackRemoved.affectedNotes == 0U);
    CHECK(trackRemoved.affectedControlEvents == 0U);
    CHECK(trackEditor.project().tracks.size() == 1U);
    CHECK(trackEditor.project().tracks[0].id == "t4");

    // undo / redo of move and remove clip.
    Editor roundTrip(base);
    (void)execCommand(roundTrip, MoveClipCommand{"c9", 480});
    const Project movedProject = roundTrip.project();
    CHECK(roundTrip.undo());
    CHECK(roundTrip.project().tracks == base.tracks);
    CHECK(roundTrip.redo());
    CHECK(roundTrip.project() == movedProject);
    (void)execCommand(roundTrip, RemoveClipCommand{"c9"});
    const Project removedProject = roundTrip.project();
    CHECK(roundTrip.undo());
    CHECK(roundTrip.project() == movedProject);
    CHECK(roundTrip.redo());
    CHECK(roundTrip.project() == removedProject);
}

TEST_CASE(trackCommandsValidateSamplerSource) {
    const Project base = audioCommandProject();  // source s3, track t4, nextId 6

    // add_track with builtin.sampler requires an existing audio source.
    Editor editor(base);
    const Instrument missingSampler{"builtin.sampler", "s9"};
    CHECK(commandError(editor, AddTrackCommand{"S", std::nullopt, std::nullopt, std::nullopt,
                                               std::nullopt, std::nullopt,
                                               missingSampler}) ==
          "sampler source 's9' does not exist");
    CHECK(commandError(editor, AddTrackCommand{"S", std::nullopt, std::nullopt, std::nullopt,
                                               std::nullopt, std::nullopt,
                                               Instrument{"builtin.sampler", ""}}) ==
          "instrument preset must not be empty");
    CHECK(editor.project() == base);
    CHECK(editor.version() == 0U);
    const CommandResult added =
        execCommand(editor, AddTrackCommand{"S", std::nullopt, std::nullopt, std::nullopt,
                                            std::nullopt, std::nullopt,
                                            Instrument{"builtin.sampler", "s3"}});
    CHECK(added.createdIds == (std::vector<std::string>{"t6"}));
    CHECK(editor.project().tracks.back().instrument == (Instrument{"builtin.sampler", "s3"}));
    CHECK(validateProject(editor.project()).empty());

    // Other instrument ids are not checked against audioSources in this layer.
    CHECK(commandError(editor, AddTrackCommand{"Synth", std::nullopt, std::nullopt, std::nullopt,
                                               std::nullopt, std::nullopt,
                                               Instrument{"builtin.synth", "s9"}}) == "");

    // set_track_instrument has the same sampler check.
    Editor setEditor(base);
    CHECK(commandError(setEditor, SetTrackInstrumentCommand{"t4", missingSampler}) ==
          "sampler source 's9' does not exist");
    CHECK(commandError(setEditor, SetTrackInstrumentCommand{"t4", Instrument{"builtin.sampler", ""}}) ==
          "instrument preset must not be empty");
    CHECK(commandError(setEditor, SetTrackInstrumentCommand{"t9", missingSampler}) ==
          "track 't9' does not exist");
    CHECK(setEditor.project() == base);
    CHECK(setEditor.version() == 0U);
    const CommandResult set =
        execCommand(setEditor, SetTrackInstrumentCommand{"t4", Instrument{"builtin.sampler", "s3"}});
    CHECK(set.affectedTracks == 1U);
    CHECK(setEditor.project().tracks[0].instrument == (Instrument{"builtin.sampler", "s3"}));
    CHECK(validateProject(setEditor.project()).empty());

    // A sampler track keeps its source in use; the source cannot be removed.
    CHECK(commandError(setEditor, RemoveAudioSourceCommand{"s3"}) ==
          "audio source 's3' is in use");
    // Unknown instrument ids still pass this layer.
    CHECK(commandError(setEditor, SetTrackInstrumentCommand{
                                     "t4", Instrument{"external.synth", "unknown"}}) == "");
}

TEST_CASE(audioQueriesListFindAndSummary) {
    Project project = baseProject();
    project.audioSources = {AudioSource{"s7", "hat.wav", 44100, 2, 10},
                            AudioSource{"s3", "kick.wav", 48000, 2, 4800}};
    project.nextId = 8;
    const Project stored = project;

    // Array order is kept (audioSources is not sorted like markers).
    const std::vector<AudioSource> sources = listAudioSources(project);
    CHECK(sources == project.audioSources);
    CHECK(sources[0].id == "s7");
    CHECK(sources[1].id == "s3");
    CHECK(project == stored);
    CHECK(listAudioSources(Project{}).empty());

    // Results are copies.
    {
        std::vector<AudioSource> copy = listAudioSources(project);
        copy[0].path = "changed.wav";
        copy.clear();
    }
    CHECK(project == stored);

    const auto found = findAudioSource(project, "s3");
    CHECK(found.has_value());
    CHECK((*found == AudioSource{"s3", "kick.wav", 48000, 2, 4800}));
    CHECK(!findAudioSource(project, "s9").has_value());
    CHECK(!findAudioSource(project, "").has_value());
    CHECK(!findAudioSource(Project{}, "s3").has_value());

    // Summary counts audio sources without affecting the other counters.
    const ProjectSummary summary = summarizeProject(project);
    CHECK(summary.audioSources == 2U);
    CHECK(summary.tracks == 0U);
    CHECK(summary.clips == 0U);
    CHECK(summary.notes == 0U);
    CHECK(summary.controlEvents == 0U);
    CHECK(summarizeProject(Project{}).audioSources == 0U);
    const ProjectSummary legacy{960, 0, 0, 0, 0};
    CHECK(legacy.audioSources == 0U);
}
