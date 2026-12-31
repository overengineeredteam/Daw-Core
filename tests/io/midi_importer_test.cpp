#include "test_framework.hpp"
#include "smf_builder.hpp"

#include "daw/engine/render_snapshot.hpp"
#include "daw/engine/renderer.hpp"
#include "daw/io/midi_importer.hpp"
#include "daw/io/project_json.hpp"
#include "daw/io/smf_reader.hpp"

#include <algorithm>
#include <cstdint>
#include <string>

using namespace daw::test;
using namespace daw::io;
using namespace daw::core;

namespace {

Bytes onsetData(int microseconds) {
    return bytes({
        (microseconds >> 16) & 0xFF,
        (microseconds >> 8) & 0xFF,
        microseconds & 0xFF,
    });
}

Bytes tempoTrack(int microseconds = 500000) {
    Bytes events;
    addMeta(events, 0, 0x03, ascii("Conductor"));
    addMeta(events, 0, 0x51, onsetData(microseconds));
    addMeta(events, 0, 0x58, bytes({4, 2, 24, 8}));
    addMeta(events, 0, 0x2F, {});
    return events;
}

Bytes noteTrack(
    const char* name,
    int channel,
    int pitch,
    int velocity,
    std::uint32_t duration) {
    Bytes events;
    addMeta(events, 0, 0x03, ascii(name));
    addEvent(events, 0, channelMessage(0x90 | channel, pitch, velocity));
    addEvent(events, duration, channelMessage(0x80 | channel, pitch, 0));
    addMeta(events, 0, 0x2F, {});
    return events;
}

ImportResult importBytes(const Bytes& file) {
    return importSmf(SmfReader::parse(file));
}

const Clip& firstClip(const Track& track) {
    return track.clips.at(0);
}

}  // namespace

TEST_CASE(importerScalesTicksToProjectPpq) {
    const Bytes file = smf(1, 480, {tempoTrack(600000), noteTrack("Piano", 0, 60, 100, 480)});
    const ImportResult result = importBytes(file);

    CHECK(result.project.ppq == 960);
    CHECK(result.project.tracks.size() == 1U);
    const Track& track = result.project.tracks[0];
    CHECK(track.name == "Piano");
    CHECK(track.id == "t1");
    CHECK(track.clips.size() == 1U);
    const Clip& clip = track.clips[0];
    CHECK(clip.id == "c2");
    CHECK(clip.startTick == 0);
    CHECK(clip.lengthTicks == 960);
    CHECK(clip.notes.size() == 1U);
    CHECK(clip.notes[0].id == "n3");
    CHECK(clip.notes[0].pitch == 60);
    CHECK(clip.notes[0].velocity == 100);
    CHECK(clip.notes[0].channel == 0);
    CHECK(clip.notes[0].startTick == 0);
    CHECK(clip.notes[0].durationTicks == 960);
    CHECK(result.project.nextId == 4U);
    CHECK(result.project.tracks[0].gain == 1.0);
    CHECK(result.project.tracks[0].pan == 0.0);
    CHECK(result.project.tracks[0].route == "master");
    CHECK(result.project.tracks[0].instrument == (Instrument{"builtin.synth", "default"}));

    CHECK(result.report.sourceFormat == 1);
    CHECK(result.report.sourcePpq == 480);
    CHECK(result.report.projectPpq == 960);
    CHECK(result.report.smfTracks == 2);
    CHECK(result.report.dawTracks == 1);
    CHECK(result.report.notes == 1);
    CHECK(result.report.skippedTracks == 1);
}

TEST_CASE(importerConvertsAbsoluteTicksOnNonZeroStart) {
    Bytes events;
    addEvent(events, 96, channelMessage(0x90, 60, 100));
    addEvent(events, 48, channelMessage(0x80, 60, 0));
    addMeta(events, 0, 0x2F, {});
    const ImportResult result = importBytes(smf(0, 480, {events}));
    const Track& track = result.project.tracks[0];
    CHECK(track.clips.size() == 1U);
    const Clip& clip = track.clips[0];
    // The imported clip starts at the earliest event; its note is relative to the clip.
    CHECK(clip.startTick == 192);
    CHECK(clip.lengthTicks == 96);
    const Note& note = clip.notes[0];
    CHECK(note.startTick == 0);
    CHECK(note.durationTicks == 96);
}

TEST_CASE(importerWarnsWhenSourcePpqDoesNotDivideProjectPpq) {
    Bytes events;
    addEvent(events, 0, channelMessage(0x90, 60, 100));
    addEvent(events, 100, channelMessage(0x80, 60, 0));
    addMeta(events, 0, 0x2F, {});

    // 960 divides by 96 exactly: no rounding warning.
    const ImportResult divisible = importBytes(smf(0, 96, {events}));
    CHECK(firstClip(divisible.project.tracks[0]).notes[0].durationTicks == 1000);
    for (const auto& warning : divisible.report.warnings) {
        CHECK(warning.find("PPQ") == std::string::npos);
    }

    // 960 does not divide by 100: scaled tick 100 * 960 / 100 = 960, warned.
    const ImportResult notDivisible = importBytes(smf(0, 100, {events}));
    CHECK(firstClip(notDivisible.project.tracks[0]).notes[0].durationTicks == 960);
    CHECK(!notDivisible.report.warnings.empty());
}

TEST_CASE(importerPairsNotesPerChannelAndPitchWithFifo) {
    Bytes events;
    // Same pitch twice on channel 0, overlapping.
    addEvent(events, 0, channelMessage(0x90, 60, 100));
    addEvent(events, 96, channelMessage(0x90, 60, 80));
    addEvent(events, 96, channelMessage(0x80, 60, 0));
    addEvent(events, 96, channelMessage(0x80, 60, 0));
    // Same pitch on channel 1 at the same time.
    addEvent(events, 0, channelMessage(0x91, 60, 90));
    addEvent(events, 192, channelMessage(0x81, 60, 0));
    addMeta(events, 0, 0x2F, {});

    const ImportResult result = importBytes(smf(0, 480, {events}));
    CHECK(result.project.tracks.size() == 1U);
    const auto& notes = firstClip(result.project.tracks[0]).notes;
    CHECK(notes.size() == 3U);
    // Norm: startTick, pitch, channel, duration, velocity; IDs follow canonical order.
    CHECK((notes[0] == Note{"n3", 60, 100, 0, 0, 384}));
    CHECK((notes[1] == Note{"n4", 60, 80, 0, 192, 384}));
    CHECK((notes[2] == Note{"n5", 60, 90, 1, 576, 384}));
    CHECK(result.project.nextId == 6U);
    CHECK(result.report.unmatchedNoteOffs == 0);
    CHECK(result.report.unmatchedNoteOns == 0);
}

TEST_CASE(importerTreatsNoteOnZeroVelocityAsNoteOff) {
    Bytes events;
    addEvent(events, 0, channelMessage(0x90, 60, 100));
    addEvent(events, 240, channelMessage(0x90, 60, 0));
    addMeta(events, 0, 0x2F, {});
    const ImportResult result = importBytes(smf(0, 480, {events}));
    CHECK(firstClip(result.project.tracks[0]).notes.size() == 1U);
    CHECK(firstClip(result.project.tracks[0]).notes[0].durationTicks == 480);
    CHECK(result.report.unmatchedNoteOffs == 0);
    CHECK(result.report.unmatchedNoteOns == 0);
}

TEST_CASE(importerReportsUnmatchedNoteOff) {
    Bytes events;
    addEvent(events, 0, channelMessage(0x90, 60, 100));
    addEvent(events, 0, channelMessage(0x80, 61, 0));
    addEvent(events, 480, channelMessage(0x80, 60, 0));
    addMeta(events, 0, 0x2F, {});
    const ImportResult result = importBytes(smf(0, 480, {events}));
    CHECK(firstClip(result.project.tracks[0]).notes.size() == 1U);
    CHECK(result.report.unmatchedNoteOffs == 1);
    CHECK(!result.report.warnings.empty());
}

TEST_CASE(importerClosesUnmatchedNoteOnAtTrackEnd) {
    Bytes events;
    addMeta(events, 0, 0x03, ascii("Held"));
    addEvent(events, 0, channelMessage(0x90, 60, 100));
    addMeta(events, 480, 0x2F, {});
    const ImportResult result = importBytes(smf(0, 480, {events}));
    const auto& notes = firstClip(result.project.tracks[0]).notes;
    CHECK(notes.size() == 1U);
    CHECK(notes[0].startTick == 0);
    CHECK(notes[0].durationTicks == 960);
    CHECK(result.report.unmatchedNoteOns == 1);
    CHECK(!result.report.warnings.empty());
}

TEST_CASE(importerMapsAllControlEventTypes) {
    Bytes events;
    addEvent(events, 0, channelMessage(0xB0, 64, 127));
    addEvent(events, 0, channelMessage(0xC2, 5));
    addEvent(events, 0, channelMessage(0xE3, 0x00, 0x40));
    addEvent(events, 0, channelMessage(0xA4, 60, 40));
    addEvent(events, 0, channelMessage(0xD5, 50));
    addEvent(events, 0, channelMessage(0x90, 60, 100));
    addEvent(events, 480, channelMessage(0x80, 60, 0));
    addMeta(events, 0, 0x2F, {});

    const ImportResult result = importBytes(smf(0, 480, {events}));
    const auto& controls = firstClip(result.project.tracks[0]).controlEvents;
    CHECK(controls.size() == 5U);
    // IDs are allocated after the track (t1), clip (c2) and note (n3), in canonical order.
    CHECK((controls[0] == ControlEvent{"e4", 0, ControlEventType::ControlChange, 0, 64, 127, 0}));
    CHECK((controls[1] == ControlEvent{"e5", 0, ControlEventType::ProgramChange, 2, 0, 0, 5}));
    CHECK((controls[2] == ControlEvent{"e6", 0, ControlEventType::PitchBend, 3, 0, 8192, 0}));
    CHECK((controls[3] == ControlEvent{"e7", 0, ControlEventType::PolyPressure, 4, 60, 40, 0}));
    CHECK((controls[4] == ControlEvent{"e8", 0, ControlEventType::ChannelPressure, 5, 0, 50, 0}));
    CHECK(result.report.controlEvents == 5);
    CHECK(result.project.nextId == 9U);
}

TEST_CASE(importerCombinesPitchBendBytes) {
    Bytes events;
    addEvent(events, 0, channelMessage(0xE0, 0x7F, 0x7F));
    addEvent(events, 0, channelMessage(0xE0, 0x00, 0x00));
    addEvent(events, 0, channelMessage(0xE0, 0x01, 0x40));
    addMeta(events, 0, 0x2F, {});
    const ImportResult result = importBytes(smf(0, 480, {events}));
    const auto& controls = firstClip(result.project.tracks[0]).controlEvents;
    CHECK(controls.size() == 3U);
    // Canonical order sorts same-tick pitch bends by value ascending.
    CHECK(controls[0].value == 0);
    CHECK(controls[1].value == 8193);
    CHECK(controls[2].value == 16383);
}

TEST_CASE(importerKeepsChannelsWithinSingleTrack) {
    Bytes events;
    addMeta(events, 0, 0x03, ascii("Band"));
    addEvent(events, 0, channelMessage(0x90, 60, 100));
    addEvent(events, 0, channelMessage(0x91, 48, 90));
    addEvent(events, 96, channelMessage(0x80, 60, 0));
    addEvent(events, 0, channelMessage(0x81, 48, 0));
    addMeta(events, 0, 0x2F, {});

    const ImportResult result = importBytes(smf(1, 480, {events}));
    CHECK(result.project.tracks.size() == 1U);
    const Track& track = result.project.tracks[0];
    CHECK(track.name == "Band");
    const auto& notes = firstClip(track).notes;
    CHECK(notes.size() == 2U);
    // Canonical order sorts by pitch first, so the channel-1 note (48) comes first.
    CHECK(notes[0].pitch == 48);
    CHECK(notes[0].channel == 1);
    CHECK(notes[1].pitch == 60);
    CHECK(notes[1].channel == 0);
    CHECK(result.report.dawTracks == 1);
    CHECK(result.report.skippedTracks == 0);
}

TEST_CASE(importerSkipsEmptyTracksAndDefaultsNames) {
    Bytes emptyTrack;
    addMeta(emptyTrack, 0, 0x03, ascii("Empty"));
    addMeta(emptyTrack, 0, 0x2F, {});

    Bytes unnamed;
    addEvent(unnamed, 0, channelMessage(0x90, 60, 100));
    addEvent(unnamed, 480, channelMessage(0x80, 60, 0));
    addMeta(unnamed, 0, 0x2F, {});

    const ImportResult result = importBytes(smf(1, 480, {emptyTrack, unnamed}));
    CHECK(result.project.tracks.size() == 1U);
    CHECK(result.project.tracks[0].name == "Track 2");
    CHECK(result.report.skippedTracks == 1);
    CHECK(result.report.dawTracks == 1);
}

TEST_CASE(importerMergesTimelineAcrossTracks) {
    // Deltas are cumulative, so events are written in absolute tick order.
    Bytes trackA;
    addMeta(trackA, 0, 0x51, onsetData(500000));
    addMeta(trackA, 0, 0x58, bytes({4, 2, 24, 8}));
    addMeta(trackA, 0, 0x59, bytes({0xFE, 0}));  // -2, major
    addEvent(trackA, 0, channelMessage(0x90, 60, 100));
    addMeta(trackA, 480, 0x51, onsetData(400000));
    addMeta(trackA, 480, 0x58, bytes({3, 2, 24, 8}));
    addEvent(trackA, 960, channelMessage(0x80, 60, 0));
    addMeta(trackA, 0, 0x2F, {});

    Bytes trackB;
    addMeta(trackB, 0, 0x51, onsetData(600000));  // same tick as trackA's tick-0 tempo; later wins
    addMeta(trackB, 0, 0x59, bytes({0x02, 1}));   // +2, minor, same tick as trackA; later wins
    addEvent(trackB, 0, channelMessage(0x90, 62, 100));
    addMeta(trackB, 480, 0x51, onsetData(300000));  // same tick as trackA's 400000; later wins
    addEvent(trackB, 1440, channelMessage(0x80, 62, 0));
    addMeta(trackB, 0, 0x2F, {});

    const ImportResult result = importBytes(smf(1, 480, {trackA, trackB}));
    const auto& project = result.project;

    CHECK(project.tempoMap.size() == 2U);
    CHECK(project.tempoMap[0].tick == 0);
    CHECK(project.tempoMap[0].microsecondsPerQuarter == 600000);
    CHECK(project.tempoMap[1].tick == 960);
    CHECK(project.tempoMap[1].microsecondsPerQuarter == 300000);

    CHECK(project.timeSignatures.size() == 2U);
    CHECK(project.timeSignatures[0].numerator == 4);
    CHECK(project.timeSignatures[1].tick == 1920);
    CHECK(project.timeSignatures[1].numerator == 3);
    CHECK(project.timeSignatures[1].denominator == 4);

    CHECK(project.keySignatures.size() == 1U);
    CHECK(project.keySignatures[0].sharpsFlats == 2);
    CHECK(project.keySignatures[0].minor);

    CHECK(project.tracks.size() == 2U);
    CHECK(project.tracks[0].name == "Track 1");
    CHECK(project.tracks[1].name == "Track 2");
}

TEST_CASE(importerInsertsDefaultTempoAndTimeSignature) {
    Bytes events;
    addEvent(events, 0, channelMessage(0x90, 60, 100));
    addEvent(events, 480, channelMessage(0x80, 60, 0));
    addMeta(events, 0, 0x2F, {});

    const ImportResult result = importBytes(smf(0, 480, {events}));
    CHECK(result.project.tempoMap.size() == 1U);
    CHECK(result.project.tempoMap[0].tick == 0);
    CHECK(result.project.tempoMap[0].microsecondsPerQuarter == 500000);
    CHECK(result.project.timeSignatures.size() == 1U);
    CHECK(result.project.timeSignatures[0].tick == 0);
    CHECK(result.project.timeSignatures[0].numerator == 4);
    CHECK(result.project.timeSignatures[0].denominator == 4);
    CHECK(result.project.keySignatures.empty());
}

TEST_CASE(importerInsertsDefaultWhenFirstEventAfterTickZero) {
    Bytes events;
    addMeta(events, 0, 0x58, bytes({3, 2, 24, 8}));
    addEvent(events, 0, channelMessage(0x90, 60, 100));
    addMeta(events, 480, 0x51, onsetData(600000));
    addEvent(events, 480, channelMessage(0x80, 60, 0));
    addMeta(events, 0, 0x2F, {});

    const ImportResult result = importBytes(smf(0, 480, {events}));
    CHECK(result.project.tempoMap.size() == 2U);
    CHECK(result.project.tempoMap[0].tick == 0);
    CHECK(result.project.tempoMap[0].microsecondsPerQuarter == 500000);
    CHECK(result.project.tempoMap[1].tick == 960);
    CHECK(result.project.tempoMap[1].microsecondsPerQuarter == 600000);
    CHECK(result.project.timeSignatures.size() == 1U);
    CHECK(result.project.timeSignatures[0].numerator == 3);
}

TEST_CASE(importerCountsDroppedSysExAndUnknownMeta) {
    Bytes events;
    addMeta(events, 0, 0x01, ascii("lyric"));
    addMeta(events, 0, 0x05, ascii("copyright"));
    addMeta(events, 0, 0x06, ascii("marker"));
    addMeta(events, 0, 0x7F, bytes({1, 2}));
    events.push_back(0x00);
    events.push_back(0xF0);
    events.push_back(0x02);
    events.push_back(0x7E);
    events.push_back(0xF7);
    addEvent(events, 0, channelMessage(0x90, 60, 100));
    addEvent(events, 480, channelMessage(0x80, 60, 0));
    addMeta(events, 0, 0x2F, {});

    const ImportResult result = importBytes(smf(0, 480, {events}));
    CHECK(result.project.tracks.size() == 1U);
    CHECK(firstClip(result.project.tracks[0]).notes.size() == 1U);
    CHECK(result.report.unknownMetaEvents == 4);
    CHECK(result.report.sysexEvents == 1);
    CHECK(result.report.warnings.size() >= 2U);
}

TEST_CASE(importerProducesCanonicalEventOrder) {
    Bytes events;
    addEvent(events, 0, channelMessage(0xB0, 7, 100));
    addEvent(events, 0, channelMessage(0xC0, 1));
    addEvent(events, 0, channelMessage(0xE0, 0, 0x40));
    addEvent(events, 0, channelMessage(0xA0, 60, 30));
    addEvent(events, 0, channelMessage(0xD0, 20));
    addEvent(events, 0, channelMessage(0x90, 64, 80));
    addEvent(events, 0, channelMessage(0x90, 60, 100));
    addEvent(events, 96, channelMessage(0x80, 64, 0));
    addEvent(events, 0, channelMessage(0x80, 60, 0));
    addMeta(events, 0, 0x2F, {});

    const ImportResult result = importBytes(smf(0, 480, {events}));
    const auto& notes = firstClip(result.project.tracks[0]).notes;
    CHECK(notes.size() == 2U);
    CHECK(notes[0].pitch == 60);
    CHECK(notes[1].pitch == 64);

    const auto& controls = firstClip(result.project.tracks[0]).controlEvents;
    CHECK(controls.size() == 5U);
    CHECK(controls[0].type == ControlEventType::ControlChange);
    CHECK(controls[1].type == ControlEventType::ProgramChange);
    CHECK(controls[2].type == ControlEventType::PitchBend);
    CHECK(controls[3].type == ControlEventType::PolyPressure);
    CHECK(controls[4].type == ControlEventType::ChannelPressure);
}

TEST_CASE(importerCreatesSingleClipStartingAtEarliestEvent) {
    Bytes events;
    addMeta(events, 0, 0x03, ascii("Lead"));
    addEvent(events, 0, channelMessage(0x90, 60, 100));
    addEvent(events, 480, channelMessage(0xB0, 7, 100));
    addEvent(events, 480, channelMessage(0x80, 60, 0));
    addMeta(events, 0, 0x2F, {});
    const ImportResult result = importBytes(smf(0, 480, {events}));
    const Track& track = result.project.tracks[0];
    CHECK(track.id == "t1");
    CHECK(track.clips.size() == 1U);
    const Clip& clip = track.clips[0];
    CHECK(clip.id == "c2");
    CHECK(clip.startTick == 0);
    // Source ticks 0..960 at 480 PPQ become 0..1920 at 960 PPQ.
    CHECK(clip.lengthTicks == 1920);
    CHECK((clip.notes[0] == Note{"n3", 60, 100, 0, 0, 1920}));
    CHECK((clip.controlEvents[0] == ControlEvent{"e4", 960, ControlEventType::ControlChange, 0, 7, 100, 0}));
}

TEST_CASE(importerClipStartsAtEarliestControlEvent) {
    Bytes events;
    addEvent(events, 480, channelMessage(0xB0, 7, 100));
    addEvent(events, 480, channelMessage(0x90, 60, 100));
    addEvent(events, 480, channelMessage(0x80, 60, 0));
    addMeta(events, 0, 0x2F, {});
    const ImportResult result = importBytes(smf(0, 480, {events}));
    const Clip& clip = result.project.tracks[0].clips[0];
    // Source 480..1440 at 480 PPQ becomes 960..2880 at 960 PPQ.
    CHECK(clip.startTick == 960);
    CHECK(clip.lengthTicks == 1920);
    CHECK(clip.controlEvents[0].tick == 0);
    CHECK(clip.notes[0].startTick == 960);
    CHECK(clip.notes[0].durationTicks == 960);
    CHECK(clip.notes[0].id == "n3");
    CHECK(clip.controlEvents[0].id == "e4");
}

TEST_CASE(importerAssignsGlobalIdsAcrossTracks) {
    const Bytes file = smf(1, 480, {
        noteTrack("A", 0, 60, 100, 480),
        noteTrack("B", 1, 62, 100, 480),
    });
    const ImportResult result = importBytes(file);
    CHECK(result.project.tracks.size() == 2U);
    CHECK(result.project.tracks[0].id == "t1");
    CHECK(result.project.tracks[0].clips[0].id == "c2");
    CHECK(result.project.tracks[0].clips[0].notes[0].id == "n3");
    CHECK(result.project.tracks[1].id == "t4");
    CHECK(result.project.tracks[1].clips[0].id == "c5");
    CHECK(result.project.tracks[1].clips[0].notes[0].id == "n6");
    CHECK(result.project.nextId == 7U);
}

TEST_CASE(importerKeepsZeroLengthClipForZeroDurationContent) {
    Bytes events;
    addEvent(events, 480, channelMessage(0x90, 60, 100));
    addEvent(events, 0, channelMessage(0x80, 60, 0));
    addMeta(events, 0, 0x2F, {});
    const ImportResult result = importBytes(smf(0, 480, {events}));
    const Clip& clip = result.project.tracks[0].clips[0];
    CHECK(clip.startTick == 960);
    // v2 allows a zero-length clip; the importer reports the content length as-is.
    CHECK(clip.lengthTicks == 0);
    CHECK(clip.notes[0].durationTicks == 0);
    CHECK(result.project.tracks[0].clips.size() == 1U);
    CHECK(validateProject(result.project).empty());
}

namespace {

// Project with one midi clip c2 and one note-bearing track; used for SMF export skip tests.
// Track t1 "Piano" has clip c2 (start 0, length 480) with note n3 (60, 100, tick 0, 240)
// and CC e4 (tick 0, number 7, value 100); nextId 5.
Project exportProject() {
    Project project;
    project.tempoMap = {TempoEvent{0, 500000}};
    project.timeSignatures = {TimeSignatureEvent{0, 4, 4}};
    Track track;
    track.id = "t1";
    track.name = "Piano";
    Clip clip;
    clip.id = "c2";
    clip.startTick = 0;
    clip.lengthTicks = 480;
    clip.notes = {Note{"n3", 60, 100, 0, 0, 240}};
    clip.controlEvents = {ControlEvent{"e4", 0, ControlEventType::ControlChange, 0, 7, 100, 0}};
    track.clips = {clip};
    project.tracks = {track};
    project.nextId = 5;
    return project;
}

}  // namespace

TEST_CASE(exporterSkipsAudioClipsAndCountsThem) {
    const Project base = exportProject();

    // Baseline: no audio clips, skippedAudioClips is 0 and bytes are unchanged.
    ExportReport plainReport;
    const std::vector<std::uint8_t> plainBytes = exportSmf(base, plainReport);
    CHECK(plainReport.tracks == 1);
    CHECK(plainReport.notes == 1);
    CHECK(plainReport.controlEvents == 1);
    CHECK(plainReport.skippedAudioClips == 0);

    // Add a source and an audio clip on the same track (start 480) with no notes in the
    // SMF, and an audio-only track with its own source and an audio clip.
    Project withAudio = base;
    withAudio.audioSources = {AudioSource{"s6", "kick.wav", 48000, 2, 4800},
                              AudioSource{"s5", "pad.wav", 48000, 2, 9600}};
    Clip audio;
    audio.id = "c7";
    audio.startTick = 480;
    audio.lengthTicks = 480;
    audio.kind = ClipKind::Audio;
    audio.sourceId = "s6";
    withAudio.tracks[0].clips.push_back(audio);
    Track audioTrack;
    audioTrack.id = "t8";
    audioTrack.name = "Audio";
    Clip audioOnly;
    audioOnly.id = "c9";
    audioOnly.startTick = 0;
    audioOnly.lengthTicks = 960;
    audioOnly.kind = ClipKind::Audio;
    audioOnly.sourceId = "s5";
    audioTrack.clips = {audioOnly};
    withAudio.tracks.push_back(audioTrack);
    withAudio.nextId = 10;
    CHECK(validateProject(withAudio).empty());

    ExportReport mixedReport;
    const std::vector<std::uint8_t> mixedBytes = exportSmf(withAudio, mixedReport);
    CHECK(mixedReport.tracks == 2);
    CHECK(mixedReport.notes == 1);
    CHECK(mixedReport.controlEvents == 1);
    CHECK(mixedReport.skippedAudioClips == 2);

    // The bytes differ only in the second track's name (it has no events); the first track
    // keeps exactly the midi clip's events, so no audio content leaks into the SMF.
    const SmfFile parsed = SmfReader::parse(mixedBytes);
    CHECK(parsed.format == 1);
    CHECK(parsed.tracks.size() == 2U);  // one SMF track per project track
    int noteOns = 0;
    int controlChanges = 0;
    for (const auto& track : parsed.tracks) {
        for (const auto& event : track.channelEvents) {
            if (event.kind == ChannelEventKind::NoteOn && event.data2 > 0) ++noteOns;
            if (event.kind == ChannelEventKind::ControlChange) ++controlChanges;
        }
    }
    CHECK(noteOns == 1);
    CHECK(controlChanges == 1);

    // Re-importing the exported file yields only the midi clip's content, no audio source
    // or audio clip.
    const ImportResult reimported = importSmf(parsed);
    CHECK(reimported.project.audioSources.empty());
    CHECK(reimported.project.tracks.size() == 1U);
    CHECK(reimported.project.tracks[0].clips.size() == 1U);
    CHECK(reimported.project.tracks[0].clips[0].kind == ClipKind::Midi);
    CHECK(reimported.project.tracks[0].clips[0].notes.size() == 1U);
    CHECK(reimported.project.tracks[0].clips[0].controlEvents.size() == 1U);
    CHECK(reimported.report.notes == 1);
    CHECK(reimported.report.controlEvents == 1);
    for (const auto& track : reimported.project.tracks) {
        for (const auto& clip : track.clips) {
            CHECK(clip.kind == ClipKind::Midi);
            CHECK(clip.notes.size() == (clip.id == "c2" ? 1U : 0U));
        }
    }

    // exportSmf resets the report on each call: a second export of a plain project reports 0.
    ExportReport resetReport;
    resetReport.skippedAudioClips = 7;
    (void)exportSmf(base, resetReport);
    CHECK(resetReport.skippedAudioClips == 0);
    CHECK(resetReport.notes == 1);
    CHECK(resetReport.controlEvents == 1);

    // Project with only audio clips exports a valid SMF with no notes or control events.
    Project audioOnlyProject = base;
    audioOnlyProject.tracks[0].clips.clear();
    audioOnlyProject.audioSources = {AudioSource{"s5", "kick.wav", 48000, 2, 4800}};
    Clip audioClip;
    audioClip.id = "c2";
    audioClip.lengthTicks = 480;
    audioClip.kind = ClipKind::Audio;
    audioClip.sourceId = "s5";
    audioOnlyProject.tracks[0].clips.push_back(audioClip);
    ExportReport audioReport;
    const std::vector<std::uint8_t> audioBytes = exportSmf(audioOnlyProject, audioReport);
    CHECK(audioReport.tracks == 1);
    CHECK(audioReport.notes == 0);
    CHECK(audioReport.controlEvents == 0);
    CHECK(audioReport.skippedAudioClips == 1);
    const SmfFile audioSmf = SmfReader::parse(audioBytes);
    CHECK(audioSmf.tracks.size() == 1U);
    for (const auto& track : audioSmf.tracks) CHECK(track.channelEvents.empty());
}

namespace {

// Single-track SMF with the given raw FF 03 track name bytes and one note.
Bytes namedNoteTrack(const Bytes& nameBytes) {
    Bytes events;
    addMeta(events, 0, 0x03, nameBytes);
    addEvent(events, 0, channelMessage(0x90, 60, 100));
    addEvent(events, 480, channelMessage(0x80, 60, 0));
    addMeta(events, 0, 0x2F, {});
    return events;
}

}  // namespace

TEST_CASE(importerKeepsValidUtf8TrackNames) {
    // 3-byte U+97F3 U+8272, 2-byte U+00E9, 3-byte U+20AC, 4-byte U+1F600,
    // boundary code points U+0080 and U+10FFFF, plain ASCII, ASCII mixed with UTF-8.
    const Bytes names[] = {
        bytes({0xE9, 0x9F, 0xB3, 0xE8, 0x89, 0xB2}),
        bytes({0xC3, 0xA9}),
        bytes({0xE2, 0x82, 0xAC}),
        bytes({0xF0, 0x9F, 0x98, 0x80}),
        bytes({0xC2, 0x80}),
        bytes({0xF4, 0x8F, 0xBF, 0xBF}),
        ascii("Piano"),
        bytes({0x41, 0xC3, 0xA9, 0x42}),
    };
    const std::string expected[] = {
        std::string("\xE9\x9F\xB3\xE8\x89\xB2", 6),
        std::string("\xC3\xA9", 2),
        std::string("\xE2\x82\xAC", 3),
        std::string("\xF0\x9F\x98\x80", 4),
        std::string("\xC2\x80", 2),
        std::string("\xF4\x8F\xBF\xBF", 4),
        "Piano",
        std::string("A\xC3\xA9" "B", 4),
    };
    for (std::size_t i = 0; i < 8; ++i) {
        const ImportResult result = importBytes(smf(0, 480, {namedNoteTrack(names[i])}));
        CHECK(result.project.tracks.size() == 1U);
        CHECK(result.project.tracks[0].name == expected[i]);
        CHECK(result.report.warnings.empty());
        CHECK(ProjectJson::read(ProjectJson::serialize(result.project)).project == result.project);
    }
}

TEST_CASE(importerReplacesNonUtf8TrackNamesWithDefaultAndWarning) {
    struct Case {
        const char* label;
        Bytes nameBytes;
    };
    const Case cases[] = {
        {"GBK", bytes({0xD2, 0xF4, 0xC9, 0xAB})},
        {"Shift-JIS", bytes({0x82, 0xA0, 0x82, 0xA2})},
        {"truncated 3-byte", bytes({0xE9, 0x9F})},
        {"truncated 2-byte", bytes({0xC2})},
        {"lone continuation", bytes({0x80})},
        {"lone continuation after ASCII", bytes({0x41, 0x80})},
        {"overlong 2-byte", bytes({0xC0, 0xAF})},
        {"overlong 3-byte", bytes({0xE0, 0x80, 0xAF})},
        {"overlong 4-byte", bytes({0xF0, 0x80, 0x80, 0xAF})},
        {"surrogate U+D800", bytes({0xED, 0xA0, 0x80})},
        {"above U+10FFFF", bytes({0xF4, 0x90, 0x80, 0x80})},
        {"5-byte lead", bytes({0xF8, 0x88, 0x80, 0x80, 0x80})},
        {"0xFF byte", bytes({0xFF})},
        {"0xFE byte", bytes({0xC3, 0xFE})},
    };
    for (const Case& testCase : cases) {
        const ImportResult result = importBytes(smf(0, 480, {namedNoteTrack(testCase.nameBytes)}));
        CHECK(result.project.tracks.size() == 1U);
        CHECK(result.project.tracks[0].name == "Track 1");
        CHECK(result.report.warnings.size() == 1U);
        CHECK(result.report.warnings[0] ==
              std::string("SMF track 1: non-UTF-8 track name replaced with \"Track 1\""));
        // The serialized project is valid UTF-8 JSON and round-trips through ProjectJson.
        const std::string text = ProjectJson::serialize(result.project);
        CHECK(text.find("\"name\": \"Track 1\"") != std::string::npos);
        const LoadResult loaded = ProjectJson::read(text);
        CHECK(loaded.project == result.project);
        CHECK(ProjectJson::serialize(loaded.project) == text);
    }
}

TEST_CASE(importerEmptyTrackNameUsesDefaultWithoutWarning) {
    // No FF 03 meta event at all.
    Bytes noName;
    addEvent(noName, 0, channelMessage(0x90, 60, 100));
    addEvent(noName, 480, channelMessage(0x80, 60, 0));
    addMeta(noName, 0, 0x2F, {});
    const ImportResult withoutName = importBytes(smf(0, 480, {noName}));
    CHECK(withoutName.project.tracks[0].name == "Track 1");
    CHECK(withoutName.report.warnings.empty());

    // Zero-length FF 03 name meta event.
    const ImportResult emptyName = importBytes(smf(0, 480, {namedNoteTrack({})}));
    CHECK(emptyName.project.tracks[0].name == "Track 1");
    CHECK(emptyName.report.warnings.empty());
}

TEST_CASE(importerUsesSourceTrackNumberForReplacedNames) {
    // Format 1: [conductor, invalid-named track, valid-named track].
    // Track 1 (conductor) is skipped; the invalid name is on source track index 1, so N = 2.
    const Bytes conductor = tempoTrack(500000);
    const ImportResult withConductor = importBytes(smf(1, 480, {
        conductor,
        namedNoteTrack(bytes({0xD2, 0xF4, 0xC9, 0xAB})),
        namedNoteTrack(bytes({0xE9, 0x9F, 0xB3, 0xE8, 0x89, 0xB2})),
    }));
    CHECK(withConductor.project.tracks.size() == 2U);
    CHECK(withConductor.report.skippedTracks == 1);
    CHECK(withConductor.project.tracks[0].name == "Track 2");
    CHECK(withConductor.project.tracks[1].name == std::string("\xE9\x9F\xB3\xE8\x89\xB2", 6));
    CHECK(withConductor.report.warnings.size() == 1U);
    CHECK(withConductor.report.warnings[0] ==
          std::string("SMF track 2: non-UTF-8 track name replaced with \"Track 2\""));
    CHECK(ProjectJson::read(ProjectJson::serialize(withConductor.project)).project ==
          withConductor.project);

    // Three content tracks: the middle and last are replaced; N and default name use source index.
    const ImportResult threeTracks = importBytes(smf(1, 480, {
        namedNoteTrack(ascii("Lead")),
        namedNoteTrack(bytes({0x82, 0xA0, 0x82, 0xA2})),
        namedNoteTrack(bytes({0xC0, 0xAF})),
    }));
    CHECK(threeTracks.project.tracks.size() == 3U);
    CHECK(threeTracks.project.tracks[0].name == "Lead");
    CHECK(threeTracks.project.tracks[1].name == "Track 2");
    CHECK(threeTracks.project.tracks[2].name == "Track 3");
    CHECK(threeTracks.report.warnings.size() == 2U);
    CHECK(threeTracks.report.warnings[0] ==
          std::string("SMF track 2: non-UTF-8 track name replaced with \"Track 2\""));
    CHECK(threeTracks.report.warnings[1] ==
          std::string("SMF track 3: non-UTF-8 track name replaced with \"Track 3\""));
}

namespace {

// issue #128 item 8: format 0, 960 PPQ, 120 BPM; tick 0 CC64=127 + NoteOn 60, tick 240
// NoteOff 60, tick 960 CC64=0. The trailing pedal release sits on the old clip end point.
Bytes pedalMidi() {
    return bytes({
        0x4D, 0x54, 0x68, 0x64, 0x00, 0x00, 0x00, 0x06, 0x00, 0x00, 0x00, 0x01, 0x03, 0xC0,
        0x4D, 0x54, 0x72, 0x6B, 0x00, 0x00, 0x00, 0x16,
        0x00, 0xB0, 0x40, 0x7F,
        0x00, 0x90, 0x3C, 0x64,
        0x81, 0x70, 0x80, 0x3C, 0x00,
        0x85, 0x50, 0xB0, 0x40, 0x00,
        0x00, 0xFF, 0x2F, 0x00,
    });
}

}  // namespace

TEST_CASE(importerClipLengthCoversTrailingControlEvent) {
    const ImportResult result = importBytes(pedalMidi());
    CHECK(result.project.tracks.size() == 1U);
    const Track& track = result.project.tracks[0];
    CHECK(track.clips.size() == 1U);
    const Clip& clip = firstClip(track);
    CHECK(clip.startTick == 0);
    // Control events occupy [tick, tick + 1): max(note end 240, 960 + 1) = 961.
    CHECK(clip.lengthTicks == 961);
    CHECK(clip.controlEvents.size() == 2U);
    CHECK(clip.controlEvents[0].tick == 0);
    CHECK(clip.controlEvents[0].number == 64);
    CHECK(clip.controlEvents[0].value == 127);
    CHECK(clip.controlEvents[1].tick == 960);
    CHECK(clip.controlEvents[1].number == 64);
    CHECK(clip.controlEvents[1].value == 0);

    // The pedal release at tick 960 is inside the half-open window [0, 961).
    const daw::engine::RenderSnapshot snapshot = daw::engine::buildRenderSnapshot(result.project);
    CHECK(snapshot.events.size() == 4U);
    CHECK(std::any_of(snapshot.events.begin(), snapshot.events.end(),
                      [](const daw::engine::RenderEvent& event) {
                          return event.kind == daw::engine::RenderEventKind::ControlChange &&
                                 event.controller == 64 && event.value == 0 && event.tick == 960;
                      }));

    // 960 ticks x 25 frames (120 BPM, 48 kHz) sustain the NoteOff at 240 until the pedal
    // lifts, then the default preset release tail adds 0.05 s = 2400 frames.
    const daw::engine::OfflineRenderResult rendered =
        daw::engine::renderOffline(snapshot, daw::engine::RenderConfig{48000, 512});
    CHECK(rendered.frameCount == 960U * 25U + 2400U);

    // MIDI -> JSON -> MIDI -> JSON keeps the same lengthTicks.
    const Project loaded = ProjectJson::deserialize(ProjectJson::serialize(result.project));
    CHECK(loaded == result.project);
    ExportReport report;
    const Bytes exported = exportSmf(loaded, report);
    const ImportResult second = importSmf(SmfReader::parse(exported));
    CHECK(second.project == result.project);
    CHECK(second.project.tracks[0].clips[0].lengthTicks == 961);
}

TEST_CASE(importerClipLengthForControlOnlyAndMixedContent) {
    {
        // Single on/off pair at tick 0: the control event occupies [0, 1).
        Bytes events;
        addEvent(events, 0, channelMessage(0xB0, 7, 100));
        addMeta(events, 0, 0x2F, {});
        const ImportResult result = importBytes(smf(0, 960, {events}));
        const Clip& clip = firstClip(result.project.tracks[0]);
        CHECK(clip.startTick == 0);
        CHECK(clip.lengthTicks == 1);
        CHECK(clip.controlEvents.size() == 1U);
    }
    {
        // Control-only track with events at 0 and 100: start 0, length 100 + 1 = 101.
        Bytes events;
        addEvent(events, 0, channelMessage(0xB0, 7, 100));
        addEvent(events, 100, channelMessage(0xB0, 7, 0));
        addMeta(events, 0, 0x2F, {});
        const ImportResult result = importBytes(smf(0, 960, {events}));
        const Clip& clip = firstClip(result.project.tracks[0]);
        CHECK(clip.startTick == 0);
        CHECK(clip.lengthTicks == 101);
        CHECK(clip.controlEvents[0].tick == 0);
        CHECK(clip.controlEvents[1].tick == 100);
    }
    {
        // Single control event at tick 100 becomes relative tick 0: 0 + 1 - 0 = 1.
        Bytes events;
        addEvent(events, 100, channelMessage(0xB0, 7, 100));
        addMeta(events, 0, 0x2F, {});
        const ImportResult result = importBytes(smf(0, 960, {events}));
        const Clip& clip = firstClip(result.project.tracks[0]);
        CHECK(clip.startTick == 100);
        CHECK(clip.lengthTicks == 1);
        CHECK(clip.controlEvents[0].tick == 0);
    }
    {
        // Note end (960) dominates the control event at 480: length stays 960.
        Bytes events;
        addEvent(events, 0, channelMessage(0xB0, 7, 100));
        addEvent(events, 480, channelMessage(0x90, 60, 100));
        addEvent(events, 480, channelMessage(0x80, 60, 0));
        addMeta(events, 0, 0x2F, {});
        const ImportResult result = importBytes(smf(0, 960, {events}));
        const Clip& clip = firstClip(result.project.tracks[0]);
        CHECK(clip.startTick == 0);
        CHECK(clip.controlEvents[0].tick == 0);
        CHECK(clip.notes[0].startTick == 480);
        CHECK(clip.notes[0].durationTicks == 480);
        CHECK(clip.lengthTicks == 960);
    }
    {
        // Zero-duration note without control events keeps the zero span length of 0.
        Bytes events;
        addEvent(events, 480, channelMessage(0x90, 60, 100));
        addEvent(events, 0, channelMessage(0x80, 60, 0));
        addMeta(events, 0, 0x2F, {});
        const ImportResult result = importBytes(smf(0, 480, {events}));
        const Clip& clip = firstClip(result.project.tracks[0]);
        CHECK(clip.startTick == 960);
        CHECK(clip.lengthTicks == 0);
    }
}
