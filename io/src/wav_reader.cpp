#include "daw/io/wav_reader.hpp"

#include <algorithm>
#include <fstream>
#include <string>

namespace daw::io {
namespace {

constexpr std::size_t kHeaderBytes = 12;
constexpr std::size_t kChunkHeaderBytes = 8;
constexpr std::size_t kFmtMinBytes = 16;
constexpr std::size_t kBytesPerFrame = 4;  // 2 channels * 16-bit

[[noreturn]] void fail(const std::string& message) {
    // docs/data-models.md 14.4: every error carries the WAV: prefix.
    throw WavParseError("WAV: " + message);
}

std::string pathToUtf8(const std::filesystem::path& path) {
    const std::u8string utf8 = path.u8string();
    return std::string(reinterpret_cast<const char*>(utf8.data()), utf8.size());
}

bool matchesAscii(std::span<const std::uint8_t> bytes, std::size_t offset, const char* text) {
    for (std::size_t i = 0; i < 4; ++i) {
        if (bytes[offset + i] != static_cast<std::uint8_t>(text[i])) return false;
    }
    return true;
}

std::uint16_t readU16(std::span<const std::uint8_t> bytes, std::size_t offset) {
    return static_cast<std::uint16_t>(
        static_cast<std::uint16_t>(bytes[offset]) |
        static_cast<std::uint16_t>(static_cast<std::uint16_t>(bytes[offset + 1]) << 8));
}

std::uint32_t readU32(std::span<const std::uint8_t> bytes, std::size_t offset) {
    return static_cast<std::uint32_t>(bytes[offset]) |
           (static_cast<std::uint32_t>(bytes[offset + 1]) << 8) |
           (static_cast<std::uint32_t>(bytes[offset + 2]) << 16) |
           (static_cast<std::uint32_t>(bytes[offset + 3]) << 24);
}

// docs/data-models.md 14.4: check order is format -> bitsPerSample -> channels ->
// sampleRate, which differs from the on-disk field order.
WavData parseFmt(std::span<const std::uint8_t> chunk) {
    if (chunk.size() < kFmtMinBytes) fail("fmt chunk too small");

    const std::uint16_t audioFormat = readU16(chunk, 0);
    const std::uint16_t channels = readU16(chunk, 2);
    // External WAVs can encode a uint32 sampleRate above INT_MAX; converting to int makes it
    // negative, which the positive check below rejects.
    const int sampleRate = static_cast<int>(readU32(chunk, 4));
    const std::uint16_t bitsPerSample = readU16(chunk, 14);

    if (audioFormat != 1) fail("unsupported audio format");
    if (bitsPerSample != 16) fail("bitsPerSample must be 16");
    if (channels != 2) fail("channels must be 2");
    if (sampleRate <= 0) fail("sampleRate must be positive");

    WavData data;
    data.sampleRate = sampleRate;
    data.channels = 2;
    return data;
}

void decodePcm(std::span<const std::uint8_t> chunk, WavData& data) {
    if (chunk.size() % kBytesPerFrame != 0) {
        fail("data chunk length is not a multiple of the frame size");
    }

    data.frameCount = chunk.size() / kBytesPerFrame;
    data.interleaved.resize(data.frameCount * 2U);
    for (std::size_t i = 0; i < data.interleaved.size(); ++i) {
        const std::int16_t sample = static_cast<std::int16_t>(readU16(chunk, i * 2U));
        data.interleaved[i] = std::max(-1.0f, static_cast<float>(sample) / 32767.0f);
    }
}

}  // namespace

WavData WavReader::parse(std::span<const std::uint8_t> bytes) {
    if (bytes.size() < kHeaderBytes || !matchesAscii(bytes, 0, "RIFF") ||
        !matchesAscii(bytes, 8, "WAVE")) {
        fail("not a RIFF/WAVE file");
    }

    // docs/data-models.md 14.4: the RIFF size field is ignored; actual readable bytes
    // bound every chunk.
    WavData data;
    bool haveFmt = false;
    bool haveData = false;
    std::size_t pos = kHeaderBytes;
    while (pos < bytes.size()) {
        if (bytes.size() - pos < kChunkHeaderBytes) fail("truncated chunk");
        const std::uint32_t chunkSize = readU32(bytes, pos + 4);
        const std::size_t payloadStart = pos + kChunkHeaderBytes;
        if (chunkSize > bytes.size() - payloadStart) fail("truncated chunk");
        const std::span<const std::uint8_t> payload =
            bytes.subspan(payloadStart, static_cast<std::size_t>(chunkSize));

        if (matchesAscii(bytes, pos, "fmt ")) {
            // Duplicate fmt chunks: the first one wins.
            if (!haveFmt) {
                data = parseFmt(payload);
                haveFmt = true;
            }
        } else if (matchesAscii(bytes, pos, "data")) {
            if (!haveFmt) fail("data chunk before fmt chunk");
            // Duplicate data chunks: the first one wins.
            if (!haveData) {
                decodePcm(payload, data);
                haveData = true;
            }
        }

        pos = payloadStart + chunkSize;
        // Odd-sized chunks are followed by a pad byte. A pad byte missing at EOF is
        // tolerated because the spec only flags truncated chunk headers/data.
        if (chunkSize % 2U != 0 && pos < bytes.size()) ++pos;
    }

    if (!haveFmt) fail("missing fmt chunk");
    if (!haveData) fail("missing data chunk");
    return data;
}

WavData WavReader::readFile(const std::filesystem::path& path) {
    // Linux ifstream opens a directory successfully and only fails on read, so reject
    // directories up front to report the same "cannot open file" error on every platform.
    std::error_code typeError;
    if (std::filesystem::is_directory(path, typeError)) {
        fail("cannot open file: " + pathToUtf8(path));
    }
    std::ifstream input(path, std::ios::binary);
    if (!input) fail("cannot open file: " + pathToUtf8(path));

    std::vector<std::uint8_t> bytes;
    char byte = 0;
    while (input.get(byte)) bytes.push_back(static_cast<std::uint8_t>(byte));
    if (input.bad()) fail("cannot open file: " + pathToUtf8(path));
    return parse(bytes);
}

}  // namespace daw::io
