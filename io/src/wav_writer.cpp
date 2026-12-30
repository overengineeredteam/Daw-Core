#include "daw/io/wav_writer.hpp"

#include <cmath>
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

    std::filesystem::path tempPath = path;
    tempPath += ".tmp";
    {
        std::ofstream output(tempPath, std::ios::binary | std::ios::trunc);
        if (!output) {
            throw std::runtime_error("WavWriter: cannot open output file: " +
                                     pathToUtf8(tempPath));
        }
        output.write(reinterpret_cast<const char*>(bytes.data()),
                     static_cast<std::streamsize>(bytes.size()));
        output.flush();
        if (!output) {
            output.close();
            std::error_code ignored;
            std::filesystem::remove(tempPath, ignored);
            throw std::runtime_error("WavWriter: failed to write output file: " +
                                     pathToUtf8(tempPath));
        }
    }

    std::error_code error;
    std::filesystem::rename(tempPath, path, error);
    if (error) {
        // Windows rename does not replace an existing file. Never remove a directory
        // target: replacing a user's directory with a WAV would be destructive.
        std::error_code typeError;
        if (std::filesystem::is_directory(path, typeError)) {
            std::error_code ignored;
            std::filesystem::remove(tempPath, ignored);
            throw std::runtime_error("WavWriter: output path is a directory: " +
                                     pathToUtf8(path));
        }
        std::error_code removeError;
        std::filesystem::remove(path, removeError);
        error.clear();
        std::filesystem::rename(tempPath, path, error);
        if (error) {
            std::error_code ignored;
            std::filesystem::remove(tempPath, ignored);
            throw std::runtime_error("WavWriter: failed to replace output file: " +
                                     pathToUtf8(path));
        }
    }
}

}  // namespace daw::io
