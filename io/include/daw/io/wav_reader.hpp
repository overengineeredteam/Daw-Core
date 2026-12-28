#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace daw::io {

struct WavData {
    int sampleRate = 0;
    int channels = 2;
    std::size_t frameCount = 0;
    std::vector<float> interleaved;
};

class WavParseError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

class WavReader {
public:
    static WavData parse(std::span<const std::uint8_t> bytes);
    static WavData readFile(const std::filesystem::path& path);
};

}  // namespace daw::io
