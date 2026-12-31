#include "test_framework.hpp"
#include "smf_builder.hpp"

#include "daw/io/smf_reader.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>

using namespace daw::test;
using namespace daw::io;

namespace {

bool parseThrows(const Bytes& file) {
    try {
        (void)SmfReader::parse(file);
    } catch (const SmfParseError&) {
        return true;
    }
    return false;
}

}  // namespace

TEST_CASE(smfReaderParsesFormat1HeaderAndTrackName) {
    Bytes conductor;
    addMeta(conductor, 0, 0x03, ascii("Conductor"));
    addMeta(conductor, 0, 0x51, bytes({0x07, 0xA1, 0x20}));
    addMeta(conductor, 0, 0x58, bytes({4, 2, 24, 8}));
    addMeta(conductor, 0, 0x59, bytes({0, 0}));

    Bytes piano;
    addMeta(piano, 0, 0x03, ascii("Piano"));
    addEvent(piano, 0, channelMessage(0x90, 60, 100));
    addEvent(piano, 48, channelMessage(0x80, 60, 64));

    const Bytes file = smf(1, 480, {conductor, piano});
    const SmfFile parsed = SmfReader::parse(file);

    CHECK(parsed.format == 1);
    CHECK(parsed.division == 480);
    CHECK(parsed.ppq == 480);
    CHECK(parsed.tracks.size() == 2U);
    CHECK(parsed.warnings.empty());

    const SmfTrack& track0 = parsed.tracks[0];
    CHECK(track0.name == "Conductor");
    CHECK(track0.channelEvents.empty());
    CHECK(track0.metaEvents.size() == 4U);
    CHECK(track0.metaEvents[0].tick == 0);
    CHECK(track0.metaEvents[0].type == 0x03);
    CHECK(track0.metaEvents[1].type == 0x51);
    CHECK(track0.metaEvents[1].data == bytes({0x07, 0xA1, 0x20}));
    CHECK(track0.metaEvents[2].type == 0x58);
    CHECK(track0.metaEvents[2].data == bytes({4, 2, 24, 8}));
    CHECK(track0.metaEvents[3].type == 0x59);
    CHECK(track0.metaEvents[3].data == bytes({0, 0}));
    CHECK(track0.lastTick == 0);

    const SmfTrack& track1 = parsed.tracks[1];
    CHECK(track1.name == "Piano");
    CHECK(track1.channelEvents.size() == 2U);
    CHECK(track1.channelEvents[0].tick == 0);
    CHECK(track1.channelEvents[0].kind == ChannelEventKind::NoteOn);
    CHECK(track1.channelEvents[0].channel == 0);
    CHECK(track1.channelEvents[0].data1 == 60);
    CHECK(track1.channelEvents[0].data2 == 100);
    CHECK(track1.channelEvents[1].tick == 48);
    CHECK(track1.channelEvents[1].kind == ChannelEventKind::NoteOff);
    CHECK(track1.channelEvents[1].data2 == 64);
    CHECK(track1.metaEvents.size() == 1U);
    CHECK(track1.lastTick == 48);
}

TEST_CASE(smfReaderParsesFormat0) {
    Bytes events;
    addMeta(events, 0, 0x2F, {});
    const Bytes file = smf(0, 96, {events});
    const SmfFile parsed = SmfReader::parse(file);
    CHECK(parsed.format == 0);
    CHECK(parsed.ppq == 96);
    CHECK(parsed.tracks.size() == 1U);
}

TEST_CASE(smfReaderEndOfTrackStopsParsingTrack) {
    Bytes events;
    addEvent(events, 0, channelMessage(0x90, 60, 100));
    addMeta(events, 0, 0x2F, {});
    // Bytes after the end-of-track meta must not be parsed as events.
    addEvent(events, 0, channelMessage(0x90, 64, 100));
    addEvent(events, 10, channelMessage(0x80, 64, 0));

    const Bytes file = smf(0, 480, {events});
    const SmfFile parsed = SmfReader::parse(file);
    CHECK(parsed.tracks[0].channelEvents.size() == 1U);
    CHECK(parsed.tracks[0].lastTick == 0);
}

TEST_CASE(smfReaderRepeatedTrackNameUsesLast) {
    Bytes events;
    addMeta(events, 0, 0x03, ascii("First"));
    addMeta(events, 10, 0x03, ascii("Second"));
    addMeta(events, 0, 0x2F, {});
    const SmfFile parsed = SmfReader::parse(smf(0, 480, {events}));
    CHECK(parsed.tracks[0].name == "Second");
}

TEST_CASE(smfReaderDecodesVlqDeltaTimes) {
    Bytes events;
    addEvent(events, 0, channelMessage(0x90, 60, 100));
    addEvent(events, 0x7F, channelMessage(0x80, 60, 0));
    addEvent(events, 0x80, channelMessage(0x90, 62, 100));
    addEvent(events, 0x3FFF, channelMessage(0x80, 62, 0));
    addMeta(events, 0, 0x2F, {});

    const SmfFile parsed = SmfReader::parse(smf(0, 480, {events}));
    const auto& ce = parsed.tracks[0].channelEvents;
    CHECK(ce.size() == 4U);
    CHECK(ce[0].tick == 0);
    CHECK(ce[1].tick == 0x7F);
    CHECK(ce[2].tick == 0x7F + 0x80);
    CHECK(ce[3].tick == 0x7F + 0x80 + 0x3FFF);
}

TEST_CASE(smfReaderHandlesRunningStatus) {
    Bytes events;
    addEvent(events, 0, channelMessage(0x90, 60, 100));
    addEvent(events, 0, bytes({0x3E, 100}));   // running status NoteOn 62
    addEvent(events, 96, bytes({0x3C, 0}));    // running status NoteOn 60 vel 0
    addEvent(events, 0, bytes({0x3E, 0}));     // running status NoteOn 62 vel 0
    addMeta(events, 0, 0x2F, {});

    const SmfFile parsed = SmfReader::parse(smf(0, 96, {events}));
    const auto& ce = parsed.tracks[0].channelEvents;
    CHECK(ce.size() == 4U);
    CHECK(ce[1].kind == ChannelEventKind::NoteOn);
    CHECK(ce[1].data1 == 62);
    CHECK(ce[1].data2 == 100);
    CHECK(ce[2].kind == ChannelEventKind::NoteOn);
    CHECK(ce[2].data1 == 60);
    CHECK(ce[2].data2 == 0);
    CHECK(ce[2].tick == 96);
    CHECK(ce[3].kind == ChannelEventKind::NoteOn);
    CHECK(ce[3].data1 == 62);
    CHECK(ce[3].data2 == 0);
    CHECK(ce[3].tick == 96);
}

TEST_CASE(smfReaderRunningStatusResetByMeta) {
    Bytes events;
    addEvent(events, 0, channelMessage(0x90, 60, 100));
    addMeta(events, 0, 0x01, ascii("text"));
    // After a meta event, a data byte without a status byte is invalid.
    addEvent(events, 0, bytes({0x3E, 100}));
    addMeta(events, 0, 0x2F, {});
    CHECK(parseThrows(smf(0, 480, {events})));
}

TEST_CASE(smfReaderParsesAllChannelMessageKinds) {
    Bytes events;
    addEvent(events, 0, channelMessage(0x90, 60, 100));
    addEvent(events, 0, channelMessage(0x80, 60, 64));
    addEvent(events, 0, channelMessage(0xA3, 61, 40));
    addEvent(events, 0, channelMessage(0xB7, 64, 127));
    addEvent(events, 0, channelMessage(0xC5, 12));
    addEvent(events, 0, channelMessage(0xD2, 70));
    addEvent(events, 0, channelMessage(0xE4, 0x00, 0x40));
    addMeta(events, 0, 0x2F, {});

    const SmfFile parsed = SmfReader::parse(smf(0, 480, {events}));
    const auto& ce = parsed.tracks[0].channelEvents;
    CHECK(ce.size() == 7U);

    CHECK(ce[0].kind == ChannelEventKind::NoteOn);
    CHECK(ce[0].channel == 0);
    CHECK(ce[0].data1 == 60);
    CHECK(ce[0].data2 == 100);

    CHECK(ce[1].kind == ChannelEventKind::NoteOff);
    CHECK(ce[1].data2 == 64);

    CHECK(ce[2].kind == ChannelEventKind::PolyPressure);
    CHECK(ce[2].channel == 3);
    CHECK(ce[2].data1 == 61);
    CHECK(ce[2].data2 == 40);

    CHECK(ce[3].kind == ChannelEventKind::ControlChange);
    CHECK(ce[3].channel == 7);
    CHECK(ce[3].data1 == 64);
    CHECK(ce[3].data2 == 127);

    CHECK(ce[4].kind == ChannelEventKind::ProgramChange);
    CHECK(ce[4].channel == 5);
    CHECK(ce[4].data1 == 12);
    CHECK(ce[4].data2 == 0);

    CHECK(ce[5].kind == ChannelEventKind::ChannelPressure);
    CHECK(ce[5].channel == 2);
    CHECK(ce[5].data1 == 70);
    CHECK(ce[5].data2 == 0);

    CHECK(ce[6].kind == ChannelEventKind::PitchBend);
    CHECK(ce[6].channel == 4);
    CHECK(ce[6].data1 == 0x00);
    CHECK(ce[6].data2 == 0x40);
}

TEST_CASE(smfReaderSkipsSysexAndCountsIt) {
    Bytes events;
    addEvent(events, 0, channelMessage(0x90, 60, 100));
    // F0 <len=3> 7E 00 F7
    events.push_back(0x00);
    events.push_back(0xF0);
    events.push_back(0x03);
    events.push_back(0x7E);
    events.push_back(0x00);
    events.push_back(0xF7);
    // F7 <len=2> 01 02
    events.push_back(0x00);
    events.push_back(0xF7);
    events.push_back(0x02);
    events.push_back(0x01);
    events.push_back(0x02);
    addEvent(events, 0, channelMessage(0x80, 60, 0));
    addMeta(events, 0, 0x2F, {});

    const SmfFile parsed = SmfReader::parse(smf(0, 480, {events}));
    CHECK(parsed.tracks[0].sysexCount == 2);
    CHECK(parsed.tracks[0].channelEvents.size() == 2U);
}

TEST_CASE(smfReaderSkipsUnknownChunksWithWarning) {
    Bytes file = header(0, 1, 480);
    const Bytes unknownChunk = chunk("XFIH", bytes({1, 2, 3, 4}));
    file.insert(file.end(), unknownChunk.begin(), unknownChunk.end());
    Bytes events;
    addMeta(events, 0, 0x2F, {});
    const Bytes trackChunk = chunk("MTrk", events);
    file.insert(file.end(), trackChunk.begin(), trackChunk.end());

    const SmfFile parsed = SmfReader::parse(file);
    CHECK(parsed.tracks.size() == 1U);
    CHECK(parsed.warnings.size() == 1U);
}

TEST_CASE(smfReaderWarnsOnTrackCountMismatch) {
    Bytes events;
    addMeta(events, 0, 0x2F, {});
    Bytes file = header(0, 2, 480);
    const Bytes trackChunk = chunk("MTrk", events);
    file.insert(file.end(), trackChunk.begin(), trackChunk.end());

    const SmfFile parsed = SmfReader::parse(file);
    CHECK(parsed.tracks.size() == 1U);
    CHECK(parsed.warnings.size() == 1U);
}

TEST_CASE(smfReaderWarnsOnTrailingBytes) {
    Bytes events;
    addMeta(events, 0, 0x2F, {});
    Bytes file = smf(0, 480, {events});
    file.push_back(0x00);
    file.push_back(0x01);

    const SmfFile parsed = SmfReader::parse(file);
    CHECK(parsed.tracks.size() == 1U);
    CHECK(parsed.warnings.size() == 1U);
}

TEST_CASE(smfReaderRejectsInvalidFiles) {
    // Too small
    CHECK(parseThrows(bytes({'M', 'T', 'h', 'd', 0, 0})));
    // Bad magic
    CHECK(parseThrows(bytes({'M', 'T', 'h', 'x', 0, 0, 0, 6, 0, 0, 0, 1, 0, 96})));
    // Header length shorter than 6
    CHECK(parseThrows(bytes({'M', 'T', 'h', 'd', 0, 0, 0, 4, 0, 0, 0, 1, 0, 96})));
    // Header length exceeds file
    CHECK(parseThrows(bytes({'M', 'T', 'h', 'd', 0, 0, 0, 20, 0, 0, 0, 1, 0, 96})));

    Bytes endTrack;
    addMeta(endTrack, 0, 0x2F, {});
    // Format 2 not supported
    CHECK(parseThrows(smf(2, 480, {endTrack})));
    // Invalid format 3
    CHECK(parseThrows(smf(3, 480, {endTrack})));
    // SMPTE division (bit 15 set)
    CHECK(parseThrows(smf(0, 0xE728, {endTrack})));
    // Division zero
    CHECK(parseThrows(smf(0, 0, {endTrack})));
}

TEST_CASE(smfReaderRejectsMalformedTrackData) {
    Bytes endTrack;
    addMeta(endTrack, 0, 0x2F, {});

    // Chunk length beyond file
    Bytes truncated = header(0, 1, 480);
    appendTag(truncated, "MTrk");
    appendU32(truncated, 100);
    truncated.push_back(0x00);

    CHECK(parseThrows(truncated));

    // Data byte without running status at track start
    Bytes dataWithoutStatus;
    appendVlq(dataWithoutStatus, 0);
    dataWithoutStatus.push_back(0x3C);
    dataWithoutStatus.push_back(0x64);
    CHECK(parseThrows(smf(0, 480, {dataWithoutStatus})));

    // Meta length exceeds remaining track bytes
    Bytes badMeta;
    appendVlq(badMeta, 0);
    badMeta.push_back(0xFF);
    badMeta.push_back(0x51);
    appendVlq(badMeta, 5);
    badMeta.push_back(0x07);
    CHECK(parseThrows(smf(0, 480, {badMeta})));
}

TEST_CASE(smfReaderReadFileRejectsDirectory) {
    const auto dir = std::filesystem::temp_directory_path() / "daw_smf_read_dir";
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
    std::filesystem::create_directories(dir);
    std::string message = "<no error>";
    try {
        (void)SmfReader::readFile(dir);
    } catch (const SmfParseError& error) {
        message = error.what();
    }
    CHECK(message == "SMF: cannot open file: " + dir.string());
    CHECK(std::filesystem::is_directory(dir));
}

namespace {

std::string parseErrorMessage(const Bytes& file) {
    try {
        (void)SmfReader::parse(file);
    } catch (const SmfParseError& error) {
        return error.what();
    }
    return "<no error>";
}

Bytes eventTrack(const Bytes& eventBytes) {
    Bytes events;
    addEvent(events, 0, eventBytes);
    addMeta(events, 0, 0x2F, {});
    return events;
}

}  // namespace

TEST_CASE(smfReaderRejectsOutOfRangeChannelDataBytes) {
    // Pitch bend low (data1) byte out of range.
    CHECK(parseErrorMessage(smf(0, 480, {eventTrack(bytes({0xE0, 0x80, 0x00}))})) ==
          "SMF: data byte out of range: 0x80");
    // Pitch bend high (data2) byte out of range.
    CHECK(parseErrorMessage(smf(0, 480, {eventTrack(bytes({0xE0, 0x00, 0x80}))})) ==
          "SMF: data byte out of range: 0x80");
    // NoteOn, NoteOff, ProgramChange (one-byte) and ChannelPressure (one-byte).
    CHECK(parseErrorMessage(smf(0, 480, {eventTrack(bytes({0x90, 0x80, 0x64}))})) ==
          "SMF: data byte out of range: 0x80");
    CHECK(parseErrorMessage(smf(0, 480, {eventTrack(bytes({0x80, 0x3C, 0x80}))})) ==
          "SMF: data byte out of range: 0x80");
    CHECK(parseErrorMessage(smf(0, 480, {eventTrack(bytes({0xC0, 0x80}))})) ==
          "SMF: data byte out of range: 0x80");
    CHECK(parseErrorMessage(smf(0, 480, {eventTrack(bytes({0xD0, 0x80}))})) ==
          "SMF: data byte out of range: 0x80");
    // PolyPressure, ControlChange and other out-of-range values: two lowercase hex digits.
    CHECK(parseErrorMessage(smf(0, 480, {eventTrack(bytes({0xA0, 0x3C, 0xFF}))})) ==
          "SMF: data byte out of range: 0xff");
    CHECK(parseErrorMessage(smf(0, 480, {eventTrack(bytes({0xB0, 0xFF, 0x00}))})) ==
          "SMF: data byte out of range: 0xff");
    CHECK(parseErrorMessage(smf(0, 480, {eventTrack(bytes({0xE5, 0xFF, 0x00}))})) ==
          "SMF: data byte out of range: 0xff");
    CHECK(parseErrorMessage(smf(0, 480, {eventTrack(bytes({0xE5, 0x00, 0x81}))})) ==
          "SMF: data byte out of range: 0x81");
    // Status-like byte in place of data1 after a valid data byte is still rejected.
    CHECK(parseErrorMessage(smf(0, 480, {eventTrack(bytes({0x90, 0x3C, 0xF0}))})) ==
          "SMF: data byte out of range: 0xf0");
}

TEST_CASE(smfReaderRejectsOutOfRangeDataBytesWithRunningStatus) {
    // Running-status two-byte message (NoteOn): second data byte invalid. The first data
    // byte is valid, so the parser stays in the running-status branch with status 0x90.
    Bytes twoByteSecond;
    addEvent(twoByteSecond, 0, channelMessage(0x90, 0x3C, 0x64));
    addEvent(twoByteSecond, 10, bytes({0x3E, 0xFF}));
    addMeta(twoByteSecond, 0, 0x2F, {});
    CHECK(parseErrorMessage(smf(0, 480, {twoByteSecond})) ==
          "SMF: data byte out of range: 0xff");

    // Running-status PolyPressure and ControlChange (second data byte invalid).
    Bytes poly;
    addEvent(poly, 0, channelMessage(0xA0, 60, 30));
    addEvent(poly, 10, bytes({0x3C, 0x80}));
    addMeta(poly, 0, 0x2F, {});
    CHECK(parseErrorMessage(smf(0, 480, {poly})) ==
          "SMF: data byte out of range: 0x80");

    Bytes control;
    addEvent(control, 0, channelMessage(0xB0, 7, 100));
    addEvent(control, 10, bytes({0x40, 0x90}));
    addMeta(control, 0, 0x2F, {});
    CHECK(parseErrorMessage(smf(0, 480, {control})) ==
          "SMF: data byte out of range: 0x90");

    // Running-status one-byte message (ProgramChange) followed by 0x80 0x3C 0x00: 0x80 is
    // a status byte so it starts an explicit NoteOff (existing dispatch); the parser fails
    // because the event's own data bytes are out of range, not as a running-status data byte.
    Bytes oneByte;
    addEvent(oneByte, 0, channelMessage(0xC0, 0x01));
    addEvent(oneByte, 10, bytes({0x80, 0x3C, 0x80}));
    addMeta(oneByte, 0, 0x2F, {});
    CHECK(parseErrorMessage(smf(0, 480, {oneByte})) ==
          "SMF: data byte out of range: 0x80");

    // Running-status one-byte ProgramChange followed by a lone 0x80: 0x80 is taken as
    // the new status (NoteOff) and the event still fails to parse (the following bytes
    // are consumed as NoteOff data), so the malformed stream is never accepted.
    Bytes loneStatus;
    addEvent(loneStatus, 0, channelMessage(0xC0, 0x01));
    addEvent(loneStatus, 10, bytes({0x80}));
    addMeta(loneStatus, 0, 0x2F, {});
    CHECK(parseThrows(smf(0, 480, {loneStatus})));

    // Running-status one-byte ChannelPressure followed by 0xC0 0x81: 0xC0 is the new
    // status (ProgramChange), and its single data byte 0x81 is checked and rejected.
    Bytes pressure;
    addEvent(pressure, 0, channelMessage(0xD0, 0x01));
    addEvent(pressure, 10, bytes({0xC0, 0x81}));
    addMeta(pressure, 0, 0x2F, {});
    CHECK(parseErrorMessage(smf(0, 480, {pressure})) ==
          "SMF: data byte out of range: 0x81");
}

TEST_CASE(smfReaderAllowsHighBytesInNonChannelData) {
    Bytes events;
    // Meta track name with UTF-8 bytes >= 0x80 is kept as raw bytes.
    addMeta(events, 0, 0x03, bytes({0xE9, 0x9F, 0xB3, 0xE8, 0x89, 0xB2}));
    // Meta payload longer than 127 bytes: payload and VLQ length both unchecked.
    addMeta(events, 0, 0x01, Bytes(200, 0x80));
    // SysEx F0/F7 payload with high-bit bytes.
    events.push_back(0x00);
    events.push_back(0xF0);
    events.push_back(0x03);
    events.push_back(0x80);
    events.push_back(0x81);
    events.push_back(0xF7);
    events.push_back(0x00);
    events.push_back(0xF7);
    events.push_back(0x02);
    events.push_back(0x80);
    events.push_back(0xFF);
    // System messages skipped without checking their data bytes.
    events.push_back(0x00);
    events.push_back(0xF2);
    events.push_back(0x80);
    events.push_back(0x81);
    events.push_back(0x00);
    events.push_back(0xF1);
    events.push_back(0x80);
    events.push_back(0x00);
    events.push_back(0xF3);
    events.push_back(0xFF);
    events.push_back(0x00);
    events.push_back(0xF6);
    // VLQ delta time whose byte has bit 7 set (delta 128) is not a data byte.
    addEvent(events, 0x80, channelMessage(0x90, 0x00, 0x7F));
    // Boundary data bytes 0x00 and 0x7F are valid for every message kind.
    addEvent(events, 0, channelMessage(0x80, 0x7F, 0x00));
    addEvent(events, 0, channelMessage(0xE0, 0x00, 0x7F));
    addEvent(events, 0, channelMessage(0xC0, 0x7F));
    addEvent(events, 0, channelMessage(0xD0, 0x00));
    addMeta(events, 0, 0x2F, {});

    const SmfFile parsed = SmfReader::parse(smf(0, 480, {events}));
    const SmfTrack& track = parsed.tracks[0];
    CHECK(track.name == std::string("\xE9\x9F\xB3\xE8\x89\xB2", 6));
    CHECK(track.sysexCount == 2);
    CHECK(track.channelEvents.size() == 5U);
    CHECK(track.channelEvents[0].kind == ChannelEventKind::NoteOn);
    CHECK(track.channelEvents[0].tick == 0x80);
    CHECK(track.channelEvents[0].data1 == 0x00);
    CHECK(track.channelEvents[0].data2 == 0x7F);
    CHECK(track.channelEvents[1].kind == ChannelEventKind::NoteOff);
    CHECK(track.channelEvents[1].data1 == 0x7F);
    CHECK(track.channelEvents[1].data2 == 0x00);
    CHECK(track.channelEvents[2].kind == ChannelEventKind::PitchBend);
    CHECK(track.channelEvents[2].data1 == 0x00);
    CHECK(track.channelEvents[2].data2 == 0x7F);
    CHECK(track.channelEvents[3].kind == ChannelEventKind::ProgramChange);
    CHECK(track.channelEvents[3].data1 == 0x7F);
    CHECK(track.channelEvents[4].kind == ChannelEventKind::ChannelPressure);
    CHECK(track.channelEvents[4].data1 == 0x00);
}
