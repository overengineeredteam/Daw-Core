#include "test_framework.hpp"

#include "daw/core/document.hpp"
#include "daw/core/editor.hpp"
#include "daw/core/query.hpp"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

using namespace daw::core;
using namespace daw::test;

namespace {

// Valid project with two tracks:
//   t1 "Piano" (channel 1): clips c2 (start 0; notes n3, n4; events e5, e6),
//       c7 (start 500; note n8), automation a9 "pan" (points 100, 0), a10 "gain" (point 0)
//   t11 "Bass" (channel 2): clip c12 (start 960; no events, no automation)
// nextId is 13.
Project makeProject() {
    Project project;
    project.tempoMap = {TempoEvent{0, 500000}, TempoEvent{960, 400000}};
    project.timeSignatures = {TimeSignatureEvent{0, 4, 4}, TimeSignatureEvent{1920, 3, 4}};
    project.keySignatures = {KeySignatureEvent{0, -2, false}};

    Track piano;
    piano.id = allocateId(project, IdKind::Track);
    piano.name = "Piano";
    piano.channel = 1;
    piano.gain = 0.5;
    piano.pan = -0.25;
    piano.mute = true;
    piano.solo = false;
    piano.instrument = Instrument{"builtin.synth", "lead"};

    Clip first;
    first.id = allocateId(project, IdKind::Clip);
    first.startTick = 0;
    first.lengthTicks = 1000;
    first.notes = {
        Note{allocateId(project, IdKind::Note), 60, 100, 1, 0, 480},
        Note{allocateId(project, IdKind::Note), 64, 90, 1, 480, 240},
    };
    first.controlEvents = {
        ControlEvent{allocateId(project, IdKind::ControlEvent), 0, ControlEventType::ControlChange,
                     1, 7, 100, 0},
        ControlEvent{allocateId(project, IdKind::ControlEvent), 0, ControlEventType::ProgramChange,
                     1, 0, 0, 5},
    };
    Clip second;
    second.id = allocateId(project, IdKind::Clip);
    second.startTick = 500;
    second.lengthTicks = 200;
    second.notes = {Note{allocateId(project, IdKind::Note), 67, 80, 1, 0, 100}};
    piano.clips = {first, second};

    AutomationLane pan;
    pan.id = allocateId(project, IdKind::AutomationLane);
    pan.parameter = "pan";
    pan.points = {{100, 0.5}, {0, -0.5}};
    AutomationLane gain;
    gain.id = allocateId(project, IdKind::AutomationLane);
    gain.parameter = "gain";
    gain.points = {{0, 0.25}};
    piano.automation = {pan, gain};
    project.tracks.push_back(std::move(piano));

    Track bass;
    bass.id = allocateId(project, IdKind::Track);
    bass.name = "Bass";
    bass.channel = 2;
    Clip bassClip;
    bassClip.id = allocateId(project, IdKind::Clip);
    bassClip.startTick = 960;
    bassClip.lengthTicks = 480;
    bass.clips = {bassClip};
    project.tracks.push_back(std::move(bass));
    return project;
}

}  // namespace

TEST_CASE(querySummaryCountsWholeProject) {
    const Project project = makeProject();
    const Project before = project;
    const ProjectSummary summary = summarizeProject(project);
    CHECK(summary.ppq == 960);
    CHECK(summary.tracks == 2U);
    CHECK(summary.clips == 3U);
    CHECK(summary.notes == 3U);
    CHECK(summary.controlEvents == 2U);
    CHECK(project == before);
}

TEST_CASE(queryTrackLookupAndList) {
    const Project project = makeProject();
    const std::vector<Track> tracks = listTracks(project);
    CHECK(tracks.size() == 2U);
    CHECK(tracks[0].id == "t1");
    CHECK(tracks[1].id == "t11");

    const auto piano = findTrack(project, "t1");
    CHECK(piano.has_value());
    CHECK(piano->name == "Piano");
    CHECK(piano->channel == 1);
    CHECK(piano->gain == 0.5);
    CHECK(piano->pan == -0.25);
    CHECK(piano->mute == true);
    CHECK(piano->solo == false);
    CHECK(piano->route == "master");
    CHECK(piano->instrument == (Instrument{"builtin.synth", "lead"}));
    CHECK(piano->clips.size() == 2U);
    CHECK(piano->clips[0].id == "c2");
    CHECK(piano->clips[0].notes.size() == 2U);
    CHECK(piano->clips[0].controlEvents.size() == 2U);
    CHECK(piano->clips[1].id == "c7");
    CHECK(piano->clips[1].startTick == 500);
    CHECK(piano->clips[1].lengthTicks == 200);
    CHECK(piano->clips[1].notes.size() == 1U);
    CHECK(piano->automation.size() == 2U);
    CHECK(piano->automation[0].parameter == "gain");
    CHECK(piano->automation[1].parameter == "pan");
    CHECK((piano->automation[1].points ==
           std::vector<AutomationPoint>{{0, -0.5}, {100, 0.5}}));

    // Unknown track ID is a fixed nullptr-equivalent result.
    CHECK(!findTrack(project, "t999").has_value());
    CHECK(!findTrack(project, "n3").has_value());
    CHECK(!findTrack(project, "").has_value());
}

TEST_CASE(queryTrackLookupIsCanonicalAndIndependent) {
    Project project = makeProject();
    // Scramble storage order; a query result must still be in canonical order.
    project.tracks[0].clips[0].notes = {
        project.tracks[0].clips[0].notes[1], project.tracks[0].clips[0].notes[0]};
    project.tracks[0].clips[0].controlEvents = {
        project.tracks[0].clips[0].controlEvents[1], project.tracks[0].clips[0].controlEvents[0]};
    project.tracks[0].automation = {project.tracks[0].automation[1], project.tracks[0].automation[0]};
    project.tracks[0].automation[1].points = {
        project.tracks[0].automation[1].points[1], project.tracks[0].automation[1].points[0]};

    const Project stored = project;
    const auto track = findTrack(project, "t1");
    CHECK(track.has_value());
    CHECK(track->clips[0].notes[0].id == "n3");
    CHECK(track->clips[0].notes[1].id == "n4");
    CHECK(track->clips[0].controlEvents[0].type == ControlEventType::ControlChange);
    CHECK(track->clips[0].controlEvents[1].type == ControlEventType::ProgramChange);
    CHECK(track->automation[0].parameter == "gain");
    CHECK(track->automation[1].points[0].tick == 0);
    CHECK(track->automation[1].points[1].tick == 100);
    CHECK(project == stored);
}

TEST_CASE(queryClipLookupAndList) {
    const Project project = makeProject();
    const auto clip = findClip(project, "c2");
    CHECK(clip.has_value());
    CHECK(clip->id == "c2");
    CHECK(clip->startTick == 0);
    CHECK(clip->lengthTicks == 1000);
    CHECK(clip->notes.size() == 2U);
    CHECK(clip->controlEvents.size() == 2U);

    const auto bassClip = findClip(project, "c12");
    CHECK(bassClip.has_value());
    CHECK(bassClip->notes.empty());
    CHECK(bassClip->controlEvents.empty());

    // Clips are looked up across all tracks; unknown IDs return std::nullopt.
    CHECK(!findClip(project, "c999").has_value());
    CHECK(!findClip(project, "t1").has_value());
    CHECK(!findClip(project, "").has_value());

    const std::vector<Clip> pianoClips = listClips(project, "t1");
    CHECK(pianoClips.size() == 2U);
    CHECK(pianoClips[0].id == "c2");
    CHECK(pianoClips[1].id == "c7");
    CHECK(listClips(project, "t11").size() == 1U);
    CHECK(listClips(project, "t999").empty());
}

TEST_CASE(queryClipListUsesCanonicalOrder) {
    Project project;
    project.tempoMap = {TempoEvent{0, 500000}};
    project.timeSignatures = {TimeSignatureEvent{0, 4, 4}};
    Track track;
    track.id = "t1";
    track.name = "T";
    Clip late;
    late.id = "c10";
    late.startTick = 100;
    Clip early;
    early.id = "c9";
    early.startTick = 100;
    Clip earliest;
    earliest.id = "c20";
    earliest.startTick = 50;
    track.clips = {late, earliest, early};
    project.tracks = {track};
    project.nextId = 21;

    const std::vector<Clip> clips = listClips(project, "t1");
    CHECK(clips.size() == 3U);
    CHECK(clips[0].id == "c20");
    // Same startTick: id strings compare lexicographically, so "c10" precedes "c9".
    CHECK(clips[1].id == "c10");
    CHECK(clips[2].id == "c9");
}

TEST_CASE(queryNotesOfClipCanonicalAndUnknown) {
    Project project = makeProject();
    Clip& clip = project.tracks[0].clips[0];
    // Add notes at the same startTick to exercise the tie-breakers (pitch, channel,
    // duration, velocity) and scramble storage order.
    clip.notes.push_back(Note{"n30", 60, 50, 1, 0, 100});
    project.nextId = 31;
    clip.notes = {clip.notes[2], clip.notes[1], clip.notes[0]};
    // At the same startTick/pitch/channel, durationTicks breaks the tie before velocity.
    const std::vector<Note> expected = {
        Note{"n30", 60, 50, 1, 0, 100},
        Note{"n3", 60, 100, 1, 0, 480},
        Note{"n4", 64, 90, 1, 480, 240},
    };

    const auto notes = notesOfClip(project, "c2");
    CHECK(notes.has_value());
    CHECK(*notes == expected);
    // The project itself is untouched by the canonical re-sort.
    CHECK(clip.notes[0].id == "n30");

    // Existing clip with no notes returns an empty vector, not nullopt.
    const auto bassNotes = notesOfClip(project, "c12");
    CHECK(bassNotes.has_value());
    CHECK(bassNotes->empty());
    // Unknown clipId is a fixed nullopt.
    CHECK(!notesOfClip(project, "c999").has_value());
    CHECK(!notesOfClip(project, "").has_value());

    CHECK(findNote(project, "c2", "n4").has_value());
    CHECK(findNote(project, "c2", "n4")->pitch == 64);
    CHECK(!findNote(project, "c2", "n3_other").has_value());
    CHECK(!findNote(project, "c999", "n3").has_value());
    // n8 belongs to c7, not c2.
    CHECK(!findNote(project, "c2", "n8").has_value());
    CHECK(findNote(project, "c7", "n8").has_value());
}

TEST_CASE(queryControlEventsCanonicalAndUnknown) {
    Project project = makeProject();
    Clip& clip = project.tracks[0].clips[0];
    clip.controlEvents.push_back(
        ControlEvent{"e30", 0, ControlEventType::PitchBend, 1, 0, 8192, 0});
    project.nextId = 31;
    // Scramble: PitchBend at tick 0 must sort after ProgramChange at tick 0.
    clip.controlEvents = {clip.controlEvents[2], clip.controlEvents[0], clip.controlEvents[1]};

    const auto events = controlEventsOfClip(project, "c2");
    CHECK(events.has_value());
    CHECK(events->size() == 3U);
    CHECK((*events)[0].id == "e5");
    CHECK((*events)[1].id == "e6");
    CHECK((*events)[2].id == "e30");
    CHECK(clip.controlEvents[0].id == "e30");

    const auto bassEvents = controlEventsOfClip(project, "c12");
    CHECK(bassEvents.has_value());
    CHECK(bassEvents->empty());
    CHECK(!controlEventsOfClip(project, "c999").has_value());
    CHECK(!controlEventsOfClip(project, "").has_value());

    const auto event = findControlEvent(project, "c2", "e6");
    CHECK(event.has_value());
    CHECK(event->type == ControlEventType::ProgramChange);
    CHECK(event->program == 5);
    CHECK(!findControlEvent(project, "c2", "e999").has_value());
    CHECK(!findControlEvent(project, "c999", "e6").has_value());
}

TEST_CASE(queryAutomationOfTrackCanonicalAndUnknown) {
    Project project = makeProject();
    const auto lanes = automationOfTrack(project, "t1");
    CHECK(lanes.has_value());
    CHECK(lanes->size() == 2U);
    CHECK((*lanes)[0].parameter == "gain");
    CHECK((*lanes)[1].parameter == "pan");
    CHECK(((*lanes)[1].points == std::vector<AutomationPoint>{{0, -0.5}, {100, 0.5}}));

    // Existing track without lanes returns an empty vector; unknown track is nullopt.
    const auto bassLanes = automationOfTrack(project, "t11");
    CHECK(bassLanes.has_value());
    CHECK(bassLanes->empty());
    CHECK(!automationOfTrack(project, "t999").has_value());

    const auto gain = findAutomationLane(project, "t1", "gain");
    CHECK(gain.has_value());
    CHECK(gain->id == "a10");
    CHECK(!findAutomationLane(project, "t1", "volume").has_value());
    CHECK(!findAutomationLane(project, "t11", "gain").has_value());
    CHECK(!findAutomationLane(project, "t999", "gain").has_value());

    const auto panPoints = automationPoints(project, "t1", "pan");
    CHECK(panPoints.has_value());
    CHECK((*panPoints == std::vector<AutomationPoint>{{0, -0.5}, {100, 0.5}}));
    CHECK(!automationPoints(project, "t1", "volume").has_value());
    CHECK(!automationPoints(project, "t11", "gain").has_value());

    const auto point = findAutomationPoint(project, "t1", "pan", 100);
    CHECK(point.has_value());
    CHECK(point->value == 0.5);
    CHECK(!findAutomationPoint(project, "t1", "pan", 101).has_value());
    CHECK(!findAutomationPoint(project, "t1", "gain", 100).has_value());
    CHECK(!findAutomationPoint(project, "t11", "gain", 0).has_value());
    CHECK(!findAutomationPoint(project, "t999", "gain", 0).has_value());
}

TEST_CASE(queryTimelineReturnsCopies) {
    const Project project = makeProject();
    const TimelineView timeline = timelineOf(project);
    CHECK(timeline.tempoMap == project.tempoMap);
    CHECK(timeline.timeSignatures == project.timeSignatures);
    CHECK(timeline.keySignatures == project.keySignatures);
    // Timeline of an empty project is three empty lists, not an error.
    const TimelineView empty = timelineOf(Project{});
    CHECK(empty.tempoMap.empty());
    CHECK(empty.timeSignatures.empty());
    CHECK(empty.keySignatures.empty());
}

TEST_CASE(queryResultsAreCopiesNotViews) {
    Project project = makeProject();
    auto notes = notesOfClip(project, "c2");
    CHECK(notes.has_value());
    (*notes)[0].pitch = 1;
    notes->clear();
    auto track = findTrack(project, "t1");
    CHECK(track.has_value());
    track->name = "Changed";
    track->clips.clear();
    auto timeline = timelineOf(project);
    timeline.tempoMap.clear();
    const auto lanes = automationOfTrack(project, "t1");
    CHECK(lanes.has_value());

    CHECK(project.tracks[0].name == "Piano");
    CHECK(project.tracks[0].clips[0].notes[0].pitch == 60);
    CHECK(project.tracks[0].clips.size() == 2U);
    CHECK(project.tempoMap.size() == 2U);
}

TEST_CASE(queryDoesNotAffectEditorStateOrVersion) {
    Editor editor(makeProject());
    const Project before = editor.project();
    const std::uint64_t version = editor.version();

    (void)summarizeProject(editor.project());
    (void)listTracks(editor.project());
    (void)findTrack(editor.project(), "t1");
    (void)findClip(editor.project(), "c2");
    (void)listClips(editor.project(), "t1");
    (void)notesOfClip(editor.project(), "c2");
    (void)controlEventsOfClip(editor.project(), "c2");
    (void)automationOfTrack(editor.project(), "t1");
    (void)timelineOf(editor.project());

    CHECK(editor.version() == version);
    CHECK(editor.project() == before);
    CHECK(!editor.canUndo());
    CHECK(!editor.canRedo());

    // A rejected batch (baseVersion mismatch) also leaves queries working on the same state.
    try {
        editor.executeBatch({}, version + 1);
        CHECK(false);
    } catch (const CommandError&) {
    }
    CHECK(editor.version() == version);
    CHECK(findTrack(editor.project(), "t1").has_value());
    CHECK(editor.project() == before);
}

TEST_CASE(queryListMarkersEmptyAndCanonicalOrder) {
    // A project without markers returns an empty vector, not an error.
    CHECK(listMarkers(Project{}).empty());
    CHECK(listMarkers(makeProject()).empty());

    Project project = makeProject();
    project.markers = {
        Marker{"m6", 960, "Verse"},
        Marker{"m9", 960, "B"},
        Marker{"m10", 960, "A"},
        Marker{"m5", 0, "Intro"},
    };
    const Project stored = project;
    const std::vector<Marker> markers = listMarkers(project);
    // tick ascending, then id string ascending ("m10" precedes "m6" and "m9").
    CHECK(markers == (std::vector<Marker>{
                          Marker{"m5", 0, "Intro"},
                          Marker{"m10", 960, "A"},
                          Marker{"m6", 960, "Verse"},
                          Marker{"m9", 960, "B"},
                      }));
    // The project itself is untouched by the canonical re-sort.
    CHECK(project == stored);
}

TEST_CASE(queryListMarkersReturnsCopies) {
    Project project = makeProject();
    project.markers = {Marker{"m5", 0, "Intro"}};
    std::vector<Marker> markers = listMarkers(project);
    CHECK(markers.size() == 1U);
    markers[0].tick = 500;
    markers[0].name = "Changed";
    markers.clear();
    CHECK(project.markers == (std::vector<Marker>{Marker{"m5", 0, "Intro"}}));
}

TEST_CASE(queryListAudioSourcesKeepsProjectOrder) {
    // Empty project has no sources, not an error.
    CHECK(listAudioSources(Project{}).empty());

    Project project = makeProject();
    project.audioSources = {
        AudioSource{"s13", "hat.wav", 44100, 2, 10},
        AudioSource{"s14", "kick.wav", 48000, 2, 4800},
        AudioSource{"s15", "snare.wav", 48000, 2, 2400},
    };
    const Project stored = project;
    const std::vector<AudioSource> sources = listAudioSources(project);
    CHECK(sources.size() == 3U);
    // Project array order is kept (not sorted by id like markers).
    CHECK(sources[0].id == "s13");
    CHECK(sources[1].id == "s14");
    CHECK(sources[2].id == "s15");
    CHECK(sources == project.audioSources);
    CHECK(project == stored);
}

TEST_CASE(queryListAudioSourcesReturnsCopies) {
    Project project = makeProject();
    project.audioSources = {AudioSource{"s13", "hat.wav", 44100, 2, 10}};
    std::vector<AudioSource> sources = listAudioSources(project);
    CHECK(sources.size() == 1U);
    sources[0].path = "Changed.wav";
    sources[0].frameCount = 99;
    sources.clear();
    CHECK(project.audioSources ==
          (std::vector<AudioSource>{AudioSource{"s13", "hat.wav", 44100, 2, 10}}));
}

TEST_CASE(queryFindAudioSourceReturnsCopies) {
    Project project = makeProject();
    project.audioSources = {
        AudioSource{"s13", "hat.wav", 44100, 2, 10},
        AudioSource{"s14", "kick.wav", 48000, 2, 4800},
    };
    const auto found = findAudioSource(project, "s14");
    CHECK(found.has_value());
    CHECK((*found == AudioSource{"s14", "kick.wav", 48000, 2, 4800}));

    // Unknown IDs return std::nullopt, never throw.
    CHECK(!findAudioSource(project, "s99").has_value());
    CHECK(!findAudioSource(project, "t1").has_value());
    CHECK(!findAudioSource(project, "").has_value());
    CHECK(!findAudioSource(Project{}, "s14").has_value());

    // Results are copies.
    auto copy = findAudioSource(project, "s13");
    copy->path = "Changed.wav";
    CHECK(project.audioSources[0].path == "hat.wav");
}

TEST_CASE(querySummaryCountsAudioSources) {
    Project project = makeProject();
    project.audioSources = {
        AudioSource{"s13", "hat.wav", 44100, 2, 10},
        AudioSource{"s14", "kick.wav", 48000, 2, 4800},
    };
    const Project before = project;
    const ProjectSummary summary = summarizeProject(project);
    CHECK(summary.ppq == 960);
    CHECK(summary.tracks == 2U);
    CHECK(summary.clips == 3U);
    CHECK(summary.notes == 3U);
    CHECK(summary.controlEvents == 2U);
    CHECK(summary.audioSources == 2U);
    CHECK(project == before);

    // No sources -> 0; positional init of the five original fields still compiles.
    CHECK(summarizeProject(makeProject()).audioSources == 0U);
    const ProjectSummary legacy{960, 1, 2, 3, 4};
    CHECK(legacy.audioSources == 0U);
    CHECK(legacy.controlEvents == 4U);
}
