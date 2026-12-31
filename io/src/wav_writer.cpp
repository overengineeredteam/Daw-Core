#include "daw/io/wav_writer.hpp"

#include <cmath>
#include <cstdio>
#include <fstream>
#include <stdexcept>
#include <string>
#include <system_error>

namespace daw::io {
namespace {

constexpr std::size_t kHeaderBytes = 44;
constexpr std::uint32_t kRiffSizeFieldOffset = 36;  // bytes of header after the size field

std::string pathToUtf8(const std::filesystem::path& path) {
    const std::u8string utf8 = path.u8string();
    return std::string(reinterpret_cast<const char*>(utf8.data()), utf8.size());
}

void appendU16(std::vector<std::uint8_t>& out, std::uint16_t value) {
    out.push_back(static_cast<std::uint8_t>(value & 0xFFU));
    out.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFFU));
}

void appendU32(std::vector<std::uint8_t>& out, std::uint32_t value) {
    out.push_back(static_cast<std::uint8_t>(value & 0xFFU));
    out.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFFU));
    out.push_back(static_cast<std::uint8_t>((value >> 16) & 0xFFU));
    out.push_back(static_cast<std::uint8_t>((value >> 24) & 0xFFU));
}

void appendAscii(std::vector<std::uint8_t>& out, const char* text) {
    for (std::size_t i = 0; i < 4; ++i) out.push_back(static_cast<std::uint8_t>(text[i]));
}

// Clamp before scaling so out-of-range mix sums saturate instead of wrapping; NaN maps to
// silence because comparisons against NaN are false.
std::int16_t toPcm16(float sample) {
    if (std::isnan(sample)) return 0;
    double clamped = static_cast<double>(sample);
    if (sample >= 1.0f) {
        clamped = 1.0;
    } else if (sample <= -1.0f) {
        clamped = -1.0;
    }
    return static_cast<std::int16_t>(std::llround(clamped * 32767.0));
}

std::uint32_t dataLengthFor(std::size_t frameCount, const WavFormat& format) {
    return static_cast<std::uint32_t>(frameCount * static_cast<std::size_t>(format.channels) * 2U);
}

void validate(std::size_t frameCount, const WavFormat& format) {
    if (format.bitsPerSample != 16) {
        throw std::invalid_argument("WavWriter: bitsPerSample must be 16");
    }
    if (format.channels != 2) {
        throw std::invalid_argument("WavWriter: channels must be 2");
    }
    if (format.sampleRate <= 0) {
        throw std::invalid_argument("WavWriter: sampleRate must be positive");
    }
    // byteRate is a 32-bit field: sampleRate * 2 channels * 2 bytes must not wrap.
    if (format.sampleRate > 0x3FFFFFFF) {
        throw std::invalid_argument("WavWriter: sampleRate exceeds 32-bit byteRate limit");
    }
    // Compare against the max representable frame count instead of computing
    // 36 + frameCount * bytesPerFrame, which would overflow uint32/size_t at the limit.
    const std::size_t bytesPerFrame = static_cast<std::size_t>(format.channels) * 2U;
    const std::size_t maxFrames = (0xFFFFFFFFu - kRiffSizeFieldOffset) / bytesPerFrame;
    if (frameCount > maxFrames) {
        throw std::invalid_argument("WavWriter: frameCount exceeds 32-bit RIFF size limit");
    }
}

}  // namespace

std::vector<std::uint8_t> WavWriter::serialize(
    const float* interleaved, std::size_t frameCount, const WavFormat& format) {
    validate(frameCount, format);

    const std::uint32_t dataLength = dataLengthFor(frameCount, format);
    const std::uint32_t byteRate =
        static_cast<std::uint32_t>(format.sampleRate) *
        static_cast<std::uint32_t>(format.channels) * 2U;
    const std::uint16_t blockAlign = static_cast<std::uint16_t>(format.channels * 2);

    std::vector<std::uint8_t> out;
    out.reserve(kHeaderBytes + static_cast<std::size_t>(dataLength));
    appendAscii(out, "RIFF");
    appendU32(out, kRiffSizeFieldOffset + dataLength);
    appendAscii(out, "WAVE");
    appendAscii(out, "fmt ");
    appendU32(out, 16);
    appendU16(out, 1);  // PCM
    appendU16(out, static_cast<std::uint16_t>(format.channels));
    appendU32(out, static_cast<std::uint32_t>(format.sampleRate));
    appendU32(out, byteRate);
    appendU16(out, blockAlign);
    appendU16(out, 16);
    appendAscii(out, "data");
    appendU32(out, dataLength);

    if (frameCount == 0) return out;
    if (interleaved == nullptr) {
        throw std::invalid_argument("WavWriter: interleaved buffer must not be null");
    }

    const std::size_t sampleCount = frameCount * static_cast<std::size_t>(format.channels);
    for (std::size_t i = 0; i < sampleCount; ++i) {
        appendU16(out, static_cast<std::uint16_t>(toPcm16(interleaved[i])));
    }
    return out;
}

void WavWriter::save(const std::filesystem::path& path, const float* interleaved,
                     std::size_t frameCount, const WavFormat& format) {
    const std::vector<std::uint8_t> bytes = serialize(interleaved, frameCount, format);

    // Check the target before creating a temp file: a directory target must stay untouched,
    // and the replace step must never delete the old target.
    std::error_code ec;
    if (std::filesystem::is_directory(path, ec)) {
        throw std::runtime_error("WavWriter: output path is a directory: " + pathToUtf8(path));
    }

    // Exclusive-create a unique sibling temp file so a user's own <target>.tmp is never
    // truncated and concurrent writers do not share a name (docs/data-models.md 17.1).
    std::filesystem::path tempPath;
    std::FILE* file = nullptr;
    for (int attempt = 1; attempt <= 32; ++attempt) {
        std::filesystem::path tempName = path.filename();
        tempName += ".";
        tempName += std::to_string(attempt);
        tempName += ".tmp";
        tempPath = path.parent_path() / tempName;
#ifdef _WIN32
        file = _wfopen(tempPath.c_str(), L"wbx");
#else
        file = std::fopen(tempPath.c_str(), "wbx");
#endif
        if (file != nullptr) break;
    }
    if (file == nullptr) {
        throw std::runtime_error("WavWriter: cannot open output file: " + pathToUtf8(tempPath));
    }

    bool wrote = std::fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size();
    if (wrote && std::fflush(file) != 0) wrote = false;
    if (std::fclose(file) != 0) wrote = false;
    if (!wrote) {
        std::error_code ignored;
        std::filesystem::remove(tempPath, ignored);
        throw std::runtime_error("WavWriter: failed to write output file: " +
                                 pathToUtf8(tempPath));
    }

    std::error_code error;
    std::filesystem::rename(tempPath, path, error);
    if (error) {
        // Remove only this call's temp file; the previous target stays in place.
        std::error_code ignored;
        std::filesystem::remove(tempPath, ignored);
        std::error_code typeError;
        if (std::filesystem::is_directory(path, typeError)) {
            throw std::runtime_error("WavWriter: output path is a directory: " +
                                     pathToUtf8(path));
        }
        throw std::runtime_error("WavWriter: failed to replace output file: " +
                                 pathToUtf8(path));
    }
}

}  // namespace daw::io
