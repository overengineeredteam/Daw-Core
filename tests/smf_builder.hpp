#pragma once

#include <cstdint>
#include <initializer_list>
#include <string>
#include <vector>

namespace daw::test {

using Bytes = std::vector<std::uint8_t>;

inline Bytes bytes(std::initializer_list<int> values) {
    Bytes out;
    out.reserve(values.size());
    for (const int value : values) {
        out.push_back(static_cast<std::uint8_t>(value));
    }
    return out;
}

inline void appendU16(Bytes& out, std::uint16_t value) {
    out.push_back(static_cast<std::uint8_t>(value >> 8));
    out.push_back(static_cast<std::uint8_t>(value & 0xFF));
}

inline void appendU32(Bytes& out, std::uint32_t value) {
    out.push_back(static_cast<std::uint8_t>(value >> 24));
    out.push_back(static_cast<std::uint8_t>((value >> 16) & 0xFF));
    out.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFF));
    out.push_back(static_cast<std::uint8_t>(value & 0xFF));
}

inline void appendVlq(Bytes& out, std::uint32_t value) {
    std::uint8_t buffer[4] = {0, 0, 0, 0};
    int count = 0;
    do {
        buffer[count++] = static_cast<std::uint8_t>(value & 0x7F);
        value >>= 7;
    } while (value != 0);

    while (count > 0) {
        --count;
        std::uint8_t byte = buffer[count];
        if (count > 0) byte |= 0x80;
        out.push_back(byte);
    }
}

inline void appendTag(Bytes& out, const char* tag) {
    for (int i = 0; i < 4; ++i) {
        out.push_back(static_cast<std::uint8_t>(tag[i]));
    }
}

inline Bytes ascii(const char* text) {
    Bytes out;
    while (*text != '\0') {
        out.push_back(static_cast<std::uint8_t>(*text));
        ++text;
    }
    return out;
}

inline Bytes chunk(const char* id, const Bytes& data) {
    Bytes out;
    appendTag(out, id);
    appendU32(out, static_cast<std::uint32_t>(data.size()));
    out.insert(out.end(), data.begin(), data.end());
    return out;
}

inline Bytes header(int format, int tracks, int division) {
    Bytes out;
    appendTag(out, "MThd");
    appendU32(out, 6);
    appendU16(out, static_cast<std::uint16_t>(format));
    appendU16(out, static_cast<std::uint16_t>(tracks));
    appendU16(out, static_cast<std::uint16_t>(division));
    return out;
}

inline Bytes smf(int format, int division, const std::vector<Bytes>& tracks) {
    Bytes out = header(format, static_cast<int>(tracks.size()), division);
    for (const auto& trackData : tracks) {
        const Bytes chunkData = chunk("MTrk", trackData);
        out.insert(out.end(), chunkData.begin(), chunkData.end());
    }
    return out;
}

inline Bytes channelMessage(int status, int data1, int data2 = -1) {
    Bytes out;
    out.push_back(static_cast<std::uint8_t>(status));
    out.push_back(static_cast<std::uint8_t>(data1));
    if (data2 >= 0) {
        out.push_back(static_cast<std::uint8_t>(data2));
    }
    return out;
}

inline void addEvent(Bytes& out, std::uint32_t delta, const Bytes& event) {
    appendVlq(out, delta);
    out.insert(out.end(), event.begin(), event.end());
}

inline void addMeta(Bytes& out, std::uint32_t delta, int type, const Bytes& data) {
    appendVlq(out, delta);
    out.push_back(0xFF);
    out.push_back(static_cast<std::uint8_t>(type));
    appendVlq(out, static_cast<std::uint32_t>(data.size()));
    out.insert(out.end(), data.begin(), data.end());
}

}  // namespace daw::test
