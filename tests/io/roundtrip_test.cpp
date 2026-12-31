#include "test_framework.hpp"
#include "smf_builder.hpp"

#include "daw/core/document.hpp"
#include "daw/io/midi_importer.hpp"
#include "daw/io/project_json.hpp"
#include "daw/io/smf_reader.hpp"

#include <cstdint>
#include <string>
#include <vector>

using namespace daw::test;
using namespace daw::io;
using namespace daw::core;

namespace {

Bytes tempoBytes(int microseconds) {
    return bytes({
        (microseconds >> 16) & 0xFF,
        (microseconds >> 8) & 0xFF,
        microseconds & 0xFF,
    });
}

// A richer MIDI sample: two tracks, mixed channels, all control types, several
// timeline events, and a note that starts at a non-zero tick.
Bytes makeRichMidi() {
    Bytes conductor;
    addMeta(conductor, 0, 0x03, ascii("Conductor"));
    addMeta(conductor, 0, 0x51, tempoBytes(500000));
    addMeta(conductor, 0, 0x58, bytes({4, 2, 24, 8}));
    addMeta(conductor, 0, 0x59, bytes({0, 0}));
    addMeta(conductor, 960, 0x51, tempoBytes(400000));
    addMeta(conductor, 1920, 0x58, bytes({3, 2, 24, 8}));
    addMeta(conductor, 0, 0x2F, {});

    Bytes piano;
    addMeta(piano, 0, 0x03, ascii("Piano"));
    addEvent(piano, 0, channelMessage(0xC0, 1));
    addEvent(piano, 0, channelMessage(0xB0, 7, 100));
    addEvent(piano, 0, channelMessage(0xB0, 64, 127));
    addEvent(piano, 0, channelMessage(0xE0, 0x00, 0x40));
    addEvent(piano, 0, channelMessage(0xA0, 60, 30));
    addEvent(piano, 0, channelMessage(0xD0, 20));
    // Overlapping same-pitch notes on channel 0.
    addEvent(piano, 96, channelMessage(0x90, 60, 100));
    addEvent(piano, 96, channelMessage(0x90, 60, 70));
    addEvent(piano, 96, channelMessage(0x80, 60, 0));
    addEvent(piano, 96, channelMessage(0x80, 60, 0));
    // Second channel in the same SMF track.
    addEvent(piano, 0, channelMessage(0x91, 48, 80));
    addEvent(piano, 192, channelMessage(0x81, 48, 0));
    // Some event types the importer drops.
    addMeta(piano, 0, 0x01, ascii("a lyric"));
    addMeta(piano, 0, 0x05, ascii("copyright"));
    addMeta(piano, 0, 0x2F, {});

    Bytes bass;
    addMeta(bass, 0, 0x03, ascii("Bass"));
    addEvent(bass, 0, channelMessage(0x92, 36, 90));
    addEvent(bass, 480, channelMessage(0x82, 36, 0));
    addEvent(bass, 0, channelMessage(0xE2, 0x7F, 0x7F));
    addEvent(bass, 0, channelMessage(0xB2, 64, 0));
    addMeta(bass, 0, 0x2F, {});

    return smf(1, 480, {conductor, piano, bass});
}

Project makeRichProject() {
    Project project;
    project.nextId = 16;
    project.tempoMap = {
        TempoEvent{0, 500000},
        TempoEvent{960, 400000},
    };
    project.timeSignatures = {
        TimeSignatureEvent{0, 4, 4},
        TimeSignatureEvent{1920, 3, 4},
    };
    project.keySignatures = {
        KeySignatureEvent{0, -2, false},
        KeySignatureEvent{7680, 3, true},
    };

    Track piano;
    piano.id = "t1";
    piano.name = "Piano";
    Clip pianoClip;
    pianoClip.id = "c2";
    pianoClip.startTick = 0;
    // Control event e12 sits at relative tick 960 and occupies [960, 961), so the clip
    // length that covers it is 961 (docs/data-models.md 17.8).
    pianoClip.lengthTicks = 961;
    pianoClip.notes = {
        Note{"n3", 60, 100, 0, 192, 384},
        Note{"n4", 48, 80, 1, 480, 384},
        Note{"n5", 64, 70, 2, 960, 0},  // zero-duration note must survive as a pair
    };
    pianoClip.controlEvents = {
        // Canonical order: tick, type, channel, number, value, program.
        ControlEvent{"e6", 0, ControlEventType::ControlChange, 0, 7, 100, 0},
        ControlEvent{"e7", 0, ControlEventType::ControlChange, 0, 64, 127, 0},
        ControlEvent{"e8", 0, ControlEventType::ProgramChange, 0, 0, 0, 1},
        ControlEvent{"e9", 0, ControlEventType::PitchBend, 0, 0, 8192, 0},
        ControlEvent{"e10", 0, ControlEventType::PolyPressure, 0, 60, 30, 0},
        ControlEvent{"e11", 0, ControlEventType::ChannelPressure, 0, 0, 20, 0},
        ControlEvent{"e12", 960, ControlEventType::PitchBend, 2, 0, 16383, 0},
    };
    piano.clips = {pianoClip};

    Track bass;
    bass.id = "t13";
    bass.name = "Bass";
    Clip bassClip;
    bassClip.id = "c14";
    bassClip.startTick = 0;
    bassClip.lengthTicks = 960;
    bassClip.notes = {
        Note{"n15", 36, 90, 2, 0, 960},
    };
    bass.clips = {bassClip};

    project.tracks = {piano, bass};
    return project;
}

}  // namespace

TEST_CASE(exportWritesFormat1WithTimelineAndTracks) {
    const Project project = makeRichProject();
    ExportReport report;
    const Bytes bytes = exportSmf(project, report);

    CHECK(report.tracks == 2);
    CHECK(report.notes == 4);
    CHECK(report.controlEvents == 7);

    const SmfFile smfFile = SmfReader::parse(bytes);
    CHECK(smfFile.format == 1);
    CHECK(smfFile.ppq == 960);
    CHECK(smfFile.tracks.size() == 2U);
    CHECK(smfFile.tracks[0].name == "Piano");
    CHECK(smfFile.tracks[1].name == "Bass");

    // Timeline meta lives in the first track.
    int tempos = 0;
    int sigs = 0;
    int keys = 0;
    for (const auto& meta : smfFile.tracks[0].metaEvents) {
        if (meta.type == 0x51) ++tempos;
        if (meta.type == 0x58) ++sigs;
        if (meta.type == 0x59) ++keys;
    }
    CHECK(tempos == 2);
    CHECK(sigs == 2);
    CHECK(keys == 2);
    // No timeline meta in the second track.
    for (const auto& meta : smfFile.tracks[1].metaEvents) {
        CHECK(meta.type != 0x51);
        CHECK(meta.type != 0x58);
        CHECK(meta.type != 0x59);
    }

    // Every track ends with an end-of-track meta.
    for (const auto& track : smfFile.tracks) {
        CHECK(!track.metaEvents.empty());
        CHECK(track.metaEvents.back().type == 0x2F);
    }
}

TEST_CASE(exportWritesEmptyProjectAsTimelineOnlyTrack) {
    Project project;
    project.tempoMap = {TempoEvent{0, 500000}};
    project.timeSignatures = {TimeSignatureEvent{0, 4, 4}};
    ExportReport report;
    const Bytes bytes = exportSmf(project, report);

    CHECK(report.tracks == 0);
    const SmfFile smfFile = SmfReader::parse(bytes);
    CHECK(smfFile.format == 1);
    CHECK(smfFile.ppq == 960);
    CHECK(smfFile.tracks.size() == 1U);
    CHECK(smfFile.tracks[0].channelEvents.empty());
    CHECK(smfFile.tracks[0].metaEvents.back().type == 0x2F);

    const ImportResult imported = importSmf(smfFile);
    CHECK(imported.project.tracks.empty());
    CHECK(imported.project.tempoMap == project.tempoMap);
    CHECK(imported.project.timeSignatures == project.timeSignatures);
}

TEST_CASE(exportWritesMetaValuesCorrectly) {
    Project project;
    project.tempoMap = {TempoEvent{0, 0x074120}};
    project.timeSignatures = {TimeSignatureEvent{0, 6, 8}};
    project.keySignatures = {KeySignatureEvent{0, -3, true}};
    ExportReport report;
    const SmfFile smfFile = SmfReader::parse(exportSmf(project, report));

    bool foundTempo = false;
    bool foundSig = false;
    bool foundKey = false;
    for (const auto& meta : smfFile.tracks[0].metaEvents) {
        if (meta.type == 0x51) {
            foundTempo = true;
            CHECK(meta.tick == 0);
            CHECK(meta.data == bytes({0x07, 0x41, 0x20}));
        }
        if (meta.type == 0x58) {
            foundSig = true;
            // 8 = 2^3, clocks per click and 32nds per quarter follow the SMF defaults.
            CHECK(meta.data == bytes({6, 3, 24, 8}));
        }
        if (meta.type == 0x59) {
            foundKey = true;
            CHECK(meta.data == bytes({0xFD, 1}));
        }
    }
    CHECK(foundTempo);
    CHECK(foundSig);
    CHECK(foundKey);
}

TEST_CASE(exportSplitsPitchBendIntoTwoSevenBitBytes) {
    Project project;
    project.tempoMap = {TempoEvent{0, 500000}};
    project.timeSignatures = {TimeSignatureEvent{0, 4, 4}};
    Track track;
    track.id = "t1";
    track.name = "T";
    Clip clip;
    clip.id = "c2";
    clip.startTick = 0;
    clip.lengthTicks = 40;
    clip.controlEvents = {
        ControlEvent{"e3", 0, ControlEventType::PitchBend, 3, 0, 0, 0},
        ControlEvent{"e4", 10, ControlEventType::PitchBend, 3, 0, 8192, 0},
        ControlEvent{"e5", 20, ControlEventType::PitchBend, 3, 0, 16383, 0},
        ControlEvent{"e6", 30, ControlEventType::ChannelPressure, 4, 0, 77, 0},
        ControlEvent{"e7", 40, ControlEventType::ProgramChange, 5, 0, 0, 99},
    };
    track.clips = {clip};
    project.tracks = {track};

    ExportReport report;
    const SmfFile smfFile = SmfReader::parse(exportSmf(project, report));
    const auto& ce = smfFile.tracks[0].channelEvents;
    CHECK(ce.size() == 5U);

    CHECK(ce[0].kind == ChannelEventKind::PitchBend);
    CHECK(ce[0].channel == 3);
    CHECK(ce[0].data1 == 0);
    CHECK(ce[0].data2 == 0);
    CHECK(ce[0].tick == 0);

    CHECK(ce[1].kind == ChannelEventKind::PitchBend);
    CHECK(ce[1].data1 == 0);
    CHECK(ce[1].data2 == 64);
    CHECK(ce[1].tick == 10);

    CHECK(ce[2].kind == ChannelEventKind::PitchBend);
    CHECK(ce[2].data1 == 0x7F);
    CHECK(ce[2].data2 == 0x7F);
    CHECK(ce[2].tick == 20);

    CHECK(ce[3].kind == ChannelEventKind::ChannelPressure);
    CHECK(ce[3].channel == 4);
    CHECK(ce[3].data1 == 77);
    CHECK(ce[3].data2 == 0);

    CHECK(ce[4].kind == ChannelEventKind::ProgramChange);
    CHECK(ce[4].channel == 5);
    CHECK(ce[4].data1 == 99);
    CHECK(ce[4].data2 == 0);
}

TEST_CASE(exportOrdersSameTickEventsForCorrectPairing) {
    Project project;
    project.tempoMap = {TempoEvent{0, 500000}};
    project.timeSignatures = {TimeSignatureEvent{0, 4, 4}};
    Track track;
    track.id = "t1";
    track.name = "T";
    Clip clip;
    clip.id = "c2";
    clip.startTick = 0;
    clip.lengthTicks = 200;
    // A zero-duration note and a second note at the same tick: NoteOff for the
    // first must not swallow the NoteOn of the second.
    clip.notes = {
        Note{"n3", 60, 100, 0, 100, 0},
        Note{"n4", 60, 90, 0, 100, 100},
    };
    clip.controlEvents = {
        ControlEvent{"e5", 100, ControlEventType::ControlChange, 0, 7, 100, 0},
    };
    track.clips = {clip};
    project.tracks = {track};

    ExportReport report;
    const SmfFile smfFile = SmfReader::parse(exportSmf(project, report));
    const auto& ce = smfFile.tracks[0].channelEvents;

    // Filter to events at tick 100, in file order: CC, all NoteOns, then NoteOff.
    std::vector<ChannelEvent> atTick;
    for (const auto& event : ce) {
        if (event.tick == 100) atTick.push_back(event);
    }
    CHECK(atTick.size() == 4U);
    CHECK(atTick[0].kind == ChannelEventKind::ControlChange);
    CHECK(atTick[1].kind == ChannelEventKind::NoteOn);
    CHECK(atTick[1].data2 == 100);
    CHECK(atTick[2].kind == ChannelEventKind::NoteOn);
    CHECK(atTick[2].data2 == 90);
    CHECK(atTick[3].kind == ChannelEventKind::NoteOff);

    const ImportResult imported = importSmf(smfFile);
    CHECK(imported.report.unmatchedNoteOns == 0);
    CHECK(imported.report.unmatchedNoteOffs == 0);
    CHECK(imported.project.tracks[0].clips.size() == 1U);
    CHECK(imported.project.tracks[0].clips[0].notes.size() == 2U);
}

TEST_CASE(roundTripMidiToJsonToMidiToJsonIsStable) {
    const Bytes source = makeRichMidi();
    const ImportResult first = importSmf(SmfReader::parse(source));
    const std::string firstJson = ProjectJson::serialize(first.project);

    const Project loaded = ProjectJson::deserialize(firstJson);
    CHECK(loaded == first.project);

    ExportReport exportReport;
    const Bytes exported = exportSmf(loaded, exportReport);
    const ImportResult second = importSmf(SmfReader::parse(exported));
    const std::string secondJson = ProjectJson::serialize(second.project);

    CHECK(second.project == first.project);
    CHECK(secondJson == firstJson);

    // A second export from the re-imported project is byte-identical.
    ExportReport exportReport2;
    const Bytes exported2 = exportSmf(second.project, exportReport2);
    CHECK(exported2 == exported);
    CHECK(exportReport2.tracks == exportReport.tracks);
    CHECK(exportReport2.notes == exportReport.notes);
    CHECK(exportReport2.controlEvents == exportReport.controlEvents);
}

TEST_CASE(roundTripJsonToMidiToJsonIsStable) {
    const Project project = makeRichProject();
    const std::string firstJson = ProjectJson::serialize(project);

    ExportReport report;
    const Bytes midi = exportSmf(project, report);
    const ImportResult imported = importSmf(SmfReader::parse(midi));
    const std::string secondJson = ProjectJson::serialize(imported.project);

    CHECK(imported.project == project);
    CHECK(secondJson == firstJson);
}

TEST_CASE(roundTripRichProjectKeepsV2Fields) {
    const Project project = makeRichProject();
    const std::string firstJson = ProjectJson::serialize(project);
    CHECK(firstJson.find("\"version\": 5,") != std::string::npos);
    CHECK(firstJson.find("\"nextId\": 16,") != std::string::npos);
    CHECK(firstJson.find("\"id\": \"t1\"") != std::string::npos);
    CHECK(firstJson.find("\"id\": \"t13\"") != std::string::npos);
    CHECK(firstJson.find("\"id\": \"n15\"") != std::string::npos);

    ExportReport report;
    const Bytes midi = exportSmf(project, report);
    CHECK(report.tracks == 2);
    CHECK(report.notes == 4);
    CHECK(report.controlEvents == 7);

    const ImportResult imported = importSmf(SmfReader::parse(midi));
    CHECK(imported.project == project);
    const std::string secondJson = ProjectJson::serialize(imported.project);
    CHECK(secondJson == firstJson);
    // Export uses clip-relative coordinates plus clip.startTick; import restores them.
    CHECK(imported.project.tracks[0].clips[0].notes[0].startTick == 192);
    CHECK(imported.project.tracks[0].clips[0].notes[2].startTick == 960);
}

TEST_CASE(exportConvertsClipRelativeTicksToAbsolute) {
    Project project;
    project.nextId = 6;
    project.tempoMap = {TempoEvent{0, 500000}};
    project.timeSignatures = {TimeSignatureEvent{0, 4, 4}};
    Track track;
    track.id = "t1";
    track.name = "T";
    Clip clip;
    clip.id = "c2";
    clip.startTick = 1000;
    clip.lengthTicks = 500;
    clip.notes = {Note{"n3", 60, 100, 0, 100, 200}};  // absolute 1100..1300
    clip.controlEvents = {ControlEvent{"e5", 150, ControlEventType::ControlChange, 0, 7, 100, 0}};  // absolute 1150
    track.clips = {clip};
    project.tracks = {track};

    ExportReport report;
    const SmfFile smfFile = SmfReader::parse(exportSmf(project, report));
    const auto& events = smfFile.tracks[0].channelEvents;
    CHECK(events.size() == 3U);
    CHECK(events[0].kind == ChannelEventKind::NoteOn);
    CHECK(events[0].tick == 1100);
    CHECK(events[1].kind == ChannelEventKind::ControlChange);
    CHECK(events[1].tick == 1150);
    CHECK(events[2].kind == ChannelEventKind::NoteOff);
    CHECK(events[2].tick == 1300);
}
