#include "test_framework.hpp"
#include "smf_builder.hpp"

#include "daw/io/midi_importer.hpp"
#include "daw/io/smf_reader.hpp"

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
