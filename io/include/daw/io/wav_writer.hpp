#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <vector>

namespace daw::io {

struct WavFormat {
    int sampleRate = 48000;
    int channels = 2;
    int bitsPerSample = 16;
};

// Writes 16-bit PCM stereo RIFF/WAVE files (docs/data-models.md 9.4). Takes plain
// float data instead of engine types so io stays independent of engine.
class WavWriter {
public:
    // Throws std::invalid_argument on unsupported format, RIFF size overflow or a null
    // buffer with frameCount > 0. Validation order: format, overflow, buffer.
    static std::vector<std::uint8_t> serialize(
        const float* interleaved, std::size_t frameCount, const WavFormat& format);

    // Writes via a sibling temporary file and renames it into place, so a failure leaves
    // neither a partial target nor a .tmp file (docs/requirements.md v0.3.0 NFR-6).
    static void save(const std::filesystem::path& path, const float* interleaved,
                     std::size_t frameCount, const WavFormat& format);
};

}  // namespace daw::io
