#include "daw/io/smf_reader.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <optional>
#include <span>
#include <string>
#include <system_error>
#include <vector>

namespace daw::io {
namespace {

[[noreturn]] void fail(const std::string& message) {
    throw SmfParseError("SMF: " + message);
}

std::uint32_t readU32At(std::span<const std::uint8_t> bytes, std::size_t offset) {
    return (static_cast<std::uint32_t>(bytes[offset]) << 24) |
           (static_cast<std::uint32_t>(bytes[offset + 1]) << 16) |
           (static_cast<std::uint32_t>(bytes[offset + 2]) << 8) |
           static_cast<std::uint32_t>(bytes[offset + 3]);
}

std::uint16_t readU16At(std::span<const std::uint8_t> bytes, std::size_t offset) {
    return static_cast<std::uint16_t>(
        (static_cast<std::uint16_t>(bytes[offset]) << 8) |
        static_cast<std::uint16_t>(bytes[offset + 1]));
}

std::string decodeText(const std::vector<std::uint8_t>& data) {
    return std::string(data.begin(), data.end());
}

std::string hexByte(std::uint8_t value) {
    constexpr char kDigits[] = "0123456789abcdef";
    std::string text = "0x";
    text.push_back(kDigits[(value >> 4) & 0x0F]);
    text.push_back(kDigits[value & 0x0F]);
    return text;
}

class Reader {
public:
    explicit Reader(std::span<const std::uint8_t> data) : data_(data) {}

    std::size_t pos() const noexcept { return pos_; }

    std::uint8_t peek(std::size_t end) const {
        if (pos_ >= end) fail("unexpected end of track");
        return data_[pos_];
    }

    void advance() {
        if (pos_ >= data_.size()) fail("unexpected end of track");
        ++pos_;
    }

    std::uint8_t u8(std::size_t end) {
        if (pos_ >= end) fail("unexpected end of track");
        return data_[pos_++];
    }

    // Channel-message data bytes must have bit 7 clear (MIDI data bytes are 0..127).
    // Meta/SysEx payloads and skipped system messages keep using u8/skip unchecked.
    std::uint8_t readDataByte(std::size_t end) {
        const std::uint8_t byte = u8(end);
        if (byte >= 0x80) fail("data byte out of range: " + hexByte(byte));
        return byte;
    }

    void skip(std::uint32_t count, std::size_t end) {
        if (count > end - pos_) fail("event data exceeds track");
        pos_ += count;
    }

    std::uint32_t vlq(std::size_t end) {
        std::uint32_t value = 0;
        for (int i = 0; i < 4; ++i) {
            const std::uint8_t byte = u8(end);
            value = (value << 7) | static_cast<std::uint32_t>(byte & 0x7F);
            if ((byte & 0x80) == 0) return value;
        }
        fail("VLQ longer than 4 bytes");
    }

private:
    std::span<const std::uint8_t> data_;
    std::size_t pos_ = 0;
};

SmfTrack parseTrack(std::span<const std::uint8_t> data) {
    SmfTrack track;
    Reader reader(data);
    const std::size_t end = data.size();
    core::Tick absoluteTick = 0;
    std::optional<std::uint8_t> runningStatus;

    while (reader.pos() < end) {
        const std::uint32_t delta = reader.vlq(end);
        absoluteTick += static_cast<core::Tick>(delta);
        track.lastTick = absoluteTick;

        const std::uint8_t first = reader.peek(end);
        std::uint8_t status = 0;
        if (first < 0x80) {
            if (!runningStatus) fail("data byte without running status");
            status = *runningStatus;
        } else {
            reader.advance();
            status = first;
        }

        // System and meta messages cancel running status per the SMF spec.
        if (status < 0xF0) {
            runningStatus = status;
        } else {
            runningStatus.reset();
        }

        if (status == 0xFF) {
            const int type = reader.u8(end);
            const std::uint32_t length = reader.vlq(end);
            if (static_cast<std::size_t>(length) > end - reader.pos()) {
                fail("meta event length exceeds track");
            }
            std::vector<std::uint8_t> payload(length);
            for (std::uint32_t i = 0; i < length; ++i) {
                payload[i] = reader.u8(end);
            }
            if (type == 0x03) {
                track.name = decodeText(payload);
            }
            track.metaEvents.push_back(MetaEvent{absoluteTick, type, std::move(payload)});
            if (type == 0x2F) break;  // end of track
        } else if (status == 0xF0 || status == 0xF7) {
            const std::uint32_t length = reader.vlq(end);
            reader.skip(length, end);
            ++track.sysexCount;
        } else if (status >= 0x80 && status <= 0xEF) {
            ChannelEvent event;
            event.tick = absoluteTick;
            event.channel = status & 0x0F;

            switch (status & 0xF0) {
                case 0x80:
                    event.kind = ChannelEventKind::NoteOff;
                    event.data1 = reader.readDataByte(end);
                    event.data2 = reader.readDataByte(end);
                    break;
                case 0x90:
                    event.kind = ChannelEventKind::NoteOn;
                    event.data1 = reader.readDataByte(end);
                    event.data2 = reader.readDataByte(end);
                    break;
                case 0xA0:
                    event.kind = ChannelEventKind::PolyPressure;
                    event.data1 = reader.readDataByte(end);
                    event.data2 = reader.readDataByte(end);
                    break;
                case 0xB0:
                    event.kind = ChannelEventKind::ControlChange;
                    event.data1 = reader.readDataByte(end);
                    event.data2 = reader.readDataByte(end);
                    break;
                case 0xC0:
                    event.kind = ChannelEventKind::ProgramChange;
                    event.data1 = reader.readDataByte(end);
                    event.data2 = 0;
                    break;
                case 0xD0:
                    event.kind = ChannelEventKind::ChannelPressure;
                    event.data1 = reader.readDataByte(end);
                    event.data2 = 0;
                    break;
                case 0xE0:
                    event.kind = ChannelEventKind::PitchBend;
                    event.data1 = reader.readDataByte(end);
                    event.data2 = reader.readDataByte(end);
                    break;
                default:
                    fail("unsupported channel status");
            }
            track.channelEvents.push_back(event);
        } else {
            // System common/realtime messages are tolerated and skipped.
            switch (status) {
                case 0xF1:
                case 0xF3:
                    reader.skip(1, end);
                    break;
                case 0xF2:
                    reader.skip(2, end);
                    break;
                case 0xF6:
                case 0xF8:
                case 0xFA:
                case 0xFB:
                case 0xFC:
                case 0xFE:
                    break;
                default:
                    fail("unsupported system status");
            }
        }
    }

    return track;
}

}  // namespace

SmfFile SmfReader::parse(std::span<const std::uint8_t> bytes) {
    if (bytes.size() < 14) fail("file is too small to contain a header");
    if (std::memcmp(bytes.data(), "MThd", 4) != 0) fail("missing MThd header");

    const std::uint32_t headerLength = readU32At(bytes, 4);
    if (headerLength < 6) fail("header is shorter than 6 bytes");
    if (static_cast<std::size_t>(headerLength) + 8 > bytes.size()) {
        fail("header length exceeds file");
    }

    SmfFile file;
    file.format = readU16At(bytes, 8);
    const std::uint16_t declaredTracks = readU16At(bytes, 10);
    file.division = readU16At(bytes, 12);

    if (file.format > 2) fail("invalid format");
    if (file.format == 2) fail("format 2 is not supported");
    if ((file.division & 0x8000U) != 0) fail("SMPTE division is not supported");
    if (file.division == 0) fail("division is zero");
    file.ppq = file.division;

    std::size_t pos = 8 + headerLength;
    while (pos < bytes.size()) {
        if (bytes.size() - pos < 8) {
            file.warnings.push_back("ignored trailing bytes at end of file");
            break;
        }

        const std::string chunkId(reinterpret_cast<const char*>(bytes.data() + pos), 4);
        const std::uint32_t chunkLength = readU32At(bytes, pos + 4);
        const std::size_t dataStart = pos + 8;
        if (static_cast<std::size_t>(chunkLength) > bytes.size() - dataStart) {
            fail("chunk length exceeds file");
        }

        if (chunkId == "MTrk") {
            file.tracks.push_back(parseTrack(bytes.subspan(dataStart, chunkLength)));
        } else {
            file.warnings.push_back(
                "skipped unknown chunk '" + chunkId + "' (" + std::to_string(chunkLength) + " bytes)");
        }
        pos = dataStart + chunkLength;
    }

    if (file.tracks.size() != declaredTracks) {
        file.warnings.push_back(
            "header declares " + std::to_string(declaredTracks) +
            " track(s), file contains " + std::to_string(file.tracks.size()));
    }

    return file;
}

SmfFile SmfReader::readFile(const std::filesystem::path& path) {
    // Linux ifstream opens a directory and reads empty content; report it like a missing file.
    std::error_code ec;
    const bool isDirectory = std::filesystem::is_directory(path, ec);
    std::ifstream input(path, std::ios::binary);
    if (isDirectory || !input) {
        const std::u8string utf8 = path.u8string();
        const std::string display(reinterpret_cast<const char*>(utf8.data()), utf8.size());
        throw SmfParseError("SMF: cannot open file: " + display);
    }

    std::vector<std::uint8_t> bytes;
    char byte = 0;
    while (input.get(byte)) {
        bytes.push_back(static_cast<std::uint8_t>(byte));
    }
    return parse(std::span<const std::uint8_t>(bytes.data(), bytes.size()));
}

}  // namespace daw::io
