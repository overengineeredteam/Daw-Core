#pragma once

#include "daw/core/document.hpp"

#include <cstdint>
#include <filesystem>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace daw::io {

enum class ChannelEventKind {
    NoteOff,
    NoteOn,
    PolyPressure,
    ControlChange,
    ProgramChange,
    ChannelPressure,
    PitchBend,
};

struct ChannelEvent {
    core::Tick tick = 0;  // absolute source tick
    ChannelEventKind kind = ChannelEventKind::NoteOn;
    int channel = 0;      // 0..15
    int data1 = 0;        // 0..127
    int data2 = 0;        // 0..127; single-byte messages use 0
};

struct MetaEvent {
    core::Tick tick = 0;  // absolute source tick
    int type = 0;
    std::vector<std::uint8_t> data;
};

struct SmfTrack {
    std::string name;
    std::vector<ChannelEvent> channelEvents;
    std::vector<MetaEvent> metaEvents;
    core::Tick lastTick = 0;
    int sysexCount = 0;
};

struct SmfFile {
    int format = 0;
    int division = 0;
    int ppq = 0;
    std::vector<SmfTrack> tracks;
    std::vector<std::string> warnings;
};

class SmfParseError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

class SmfReader {
public:
    static SmfFile parse(std::span<const std::uint8_t> bytes);
    static SmfFile readFile(const std::filesystem::path& path);
};

}  // namespace daw::io
