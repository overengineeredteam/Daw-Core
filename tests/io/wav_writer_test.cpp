#include "test_framework.hpp"

#include "daw/io/wav_writer.hpp"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using namespace daw::io;
using namespace daw::test;

namespace {

constexpr WavFormat kFormat{48000, 2, 16};

std::uint16_t u16At(const std::vector<std::uint8_t>& bytes, std::size_t offset) {
    return static_cast<std::uint16_t>(
        static_cast<std::uint16_t>(bytes[offset]) |
        static_cast<std::uint16_t>(static_cast<std::uint16_t>(bytes[offset + 1]) << 8));
}

std::uint32_t u32At(const std::vector<std::uint8_t>& bytes, std::size_t offset) {
    return static_cast<std::uint32_t>(bytes[offset]) |
           (static_cast<std::uint32_t>(bytes[offset + 1]) << 8) |
           (static_cast<std::uint32_t>(bytes[offset + 2]) << 16) |
           (static_cast<std::uint32_t>(bytes[offset + 3]) << 24);
}

std::int16_t i16At(const std::vector<std::uint8_t>& bytes, std::size_t offset) {
    return static_cast<std::int16_t>(u16At(bytes, offset));
}

std::string asciiAt(const std::vector<std::uint8_t>& bytes, std::size_t offset, std::size_t count) {
    std::string text;
    text.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        text.push_back(static_cast<char>(bytes[offset + i]));
    }
    return text;
}

std::vector<std::uint8_t> readFileBytes(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    return std::vector<std::uint8_t>(
        std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
}

void writeText(const std::filesystem::path& path, const std::string& text) {
    std::ofstream output(path, std::ios::binary);
    output << text;
}

std::filesystem::path tempDir(const char* name) {
    const auto dir = std::filesystem::temp_directory_path() / name;
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
    std::filesystem::create_directories(dir);
    return dir;
}

template <typename Fn>
std::string invalidArgumentMessage(Fn&& fn) {
    try {
        fn();
    } catch (const std::invalid_argument& error) {
        return error.what();
    }
    return {};
}

template <typename Fn>
bool throwsRuntimeError(Fn&& fn) {
    try {
        fn();
    } catch (const std::runtime_error&) {
        return true;
    }
    return false;
}

// Parses the fixed 44-byte header into its named fields so field values can be asserted.
struct ParsedHeader {
    std::string riff;
    std::uint32_t riffChunkSize = 0;
    std::string wave;
    std::string fmt;
    std::uint32_t fmtChunkSize = 0;
    std::uint16_t audioFormat = 0;
    std::uint16_t channels = 0;
    std::uint32_t sampleRate = 0;
    std::uint32_t byteRate = 0;
    std::uint16_t blockAlign = 0;
    std::uint16_t bitsPerSample = 0;
    std::string data;
    std::uint32_t dataLength = 0;
};

ParsedHeader parseHeader(const std::vector<std::uint8_t>& bytes) {
    ParsedHeader header;
    header.riff = asciiAt(bytes, 0, 4);
    header.riffChunkSize = u32At(bytes, 4);
    header.wave = asciiAt(bytes, 8, 4);
    header.fmt = asciiAt(bytes, 12, 4);
    header.fmtChunkSize = u32At(bytes, 16);
    header.audioFormat = u16At(bytes, 20);
    header.channels = u16At(bytes, 22);
    header.sampleRate = u32At(bytes, 24);
    header.byteRate = u32At(bytes, 28);
    header.blockAlign = u16At(bytes, 32);
    header.bitsPerSample = u16At(bytes, 34);
    header.data = asciiAt(bytes, 36, 4);
    header.dataLength = u32At(bytes, 40);
    return header;
}

}  // namespace

TEST_CASE(wavWriterSerializesWorkedExampleHeader) {
    // docs/data-models.md 9.6: 14400 frames -> 57600 data bytes + 44 header = 57644.
    const std::vector<float> samples(14400 * 2, 0.0f);
    const std::vector<std::uint8_t> bytes = WavWriter::serialize(samples.data(), 14400, kFormat);
    CHECK(bytes.size() == 57644U);

    const ParsedHeader header = parseHeader(bytes);
    CHECK(header.riff == "RIFF");
    CHECK(header.riffChunkSize == 57636U);
    CHECK(header.wave == "WAVE");
    CHECK(header.fmt == "fmt ");
    CHECK(header.fmtChunkSize == 16U);
    CHECK(header.audioFormat == 1U);
    CHECK(header.channels == 2U);
    CHECK(header.sampleRate == 48000U);
    CHECK(header.byteRate == 192000U);
    CHECK(header.blockAlign == 4U);
    CHECK(header.bitsPerSample == 16U);
    CHECK(header.data == "data");
    CHECK(header.dataLength == 57600U);
    // RIFF chunk size covers the 36 header bytes after the size field plus the data.
    CHECK(header.riffChunkSize == bytes.size() - 8U);
}

TEST_CASE(wavWriterHeaderUsesProvidedFormatAndFrameCount) {
    const float samples[] = {0.0f, 0.0f};
    const std::vector<std::uint8_t> bytes =
        WavWriter::serialize(samples, 1, WavFormat{22050, 2, 16});
    CHECK(bytes.size() == 48U);

    const ParsedHeader header = parseHeader(bytes);
    CHECK(header.riff == "RIFF");
    CHECK(header.riffChunkSize == 40U);
    CHECK(header.wave == "WAVE");
    CHECK(header.fmt == "fmt ");
    CHECK(header.fmtChunkSize == 16U);
    CHECK(header.audioFormat == 1U);
    CHECK(header.channels == 2U);
    CHECK(header.sampleRate == 22050U);
    CHECK(header.byteRate == 88200U);
    CHECK(header.blockAlign == 4U);
    CHECK(header.bitsPerSample == 16U);
    CHECK(header.data == "data");
    CHECK(header.dataLength == 4U);

    // WavFormat default bitsPerSample is 16 so a two-field aggregate works.
    const WavFormat twoFields{22050, 2};
    CHECK(twoFields.bitsPerSample == 16);
}

TEST_CASE(wavWriterConvertsFloatSamplesToInt16Boundaries) {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    // 4 frames: (-1,0), (1,-2), (2,NaN), (0.5,-0.5).
    const float samples[] = {-1.0f, 0.0f, 1.0f, -2.0f, 2.0f, nan, 0.5f, -0.5f};
    const std::vector<std::uint8_t> bytes = WavWriter::serialize(samples, 4, kFormat);
    CHECK(bytes.size() == 44U + 16U);

    const std::int16_t expected[] = {-32767, 0, 32767, -32767, 32767, 0, 16384, -16384};
    for (std::size_t i = 0; i < 8; ++i) {
        if (i16At(bytes, 44 + i * 2) != expected[i]) {
            throw Failure("int16 sample mismatch at " + std::to_string(i));
        }
    }

    // Little-endian byte order: -32767 is 0x8001 -> 0x01 0x80; 32767 is 0x7FFF -> 0xFF 0x7F.
    CHECK(bytes[44] == 0x01U);
    CHECK(bytes[45] == 0x80U);
    CHECK(bytes[48] == 0xFFU);
    CHECK(bytes[49] == 0x7FU);
}

TEST_CASE(wavWriterEmptyResultIsHeaderOnlyAndIgnoresNullBuffer) {
    const std::vector<std::uint8_t> bytes = WavWriter::serialize(nullptr, 0, kFormat);
    CHECK(bytes.size() == 44U);
    const ParsedHeader header = parseHeader(bytes);
    CHECK(header.riff == "RIFF");
    CHECK(header.riffChunkSize == 36U);
    CHECK(header.wave == "WAVE");
    CHECK(header.fmt == "fmt ");
    CHECK(header.fmtChunkSize == 16U);
    CHECK(header.audioFormat == 1U);
    CHECK(header.channels == 2U);
    CHECK(header.sampleRate == 48000U);
    CHECK(header.byteRate == 192000U);
    CHECK(header.blockAlign == 4U);
    CHECK(header.bitsPerSample == 16U);
    CHECK(header.data == "data");
    CHECK(header.dataLength == 0U);
}

TEST_CASE(wavWriterRejectsInvalidFormatBeforeOverflowAndBuffer) {
    const float samples[] = {0.0f, 0.0f};
    const std::size_t hugeFrames = std::numeric_limits<std::size_t>::max();

    const std::string bitsMessage = invalidArgumentMessage(
        [&] { (void)WavWriter::serialize(samples, 1, WavFormat{48000, 2, 8}); });
    CHECK(!bitsMessage.empty());
    CHECK(bitsMessage.find("bitsPerSample") != std::string::npos);
    CHECK(!invalidArgumentMessage(
               [&] { (void)WavWriter::serialize(samples, 1, WavFormat{48000, 2, 24}); })
               .empty());
    CHECK(!invalidArgumentMessage(
               [&] { (void)WavWriter::serialize(samples, 1, WavFormat{48000, 2, 0}); })
               .empty());

    CHECK(!invalidArgumentMessage(
               [&] { (void)WavWriter::serialize(samples, 1, WavFormat{48000, 1, 16}); })
               .empty());
    CHECK(!invalidArgumentMessage(
               [&] { (void)WavWriter::serialize(samples, 1, WavFormat{48000, 3, 16}); })
               .empty());

    CHECK(!invalidArgumentMessage(
               [&] { (void)WavWriter::serialize(samples, 1, WavFormat{0, 2, 16}); })
               .empty());
    CHECK(!invalidArgumentMessage(
               [&] { (void)WavWriter::serialize(samples, 1, WavFormat{-48000, 2, 16}); })
               .empty());

    // channels = 0 is rejected as a format error before the overflow division runs, so
    // the huge frameCount plus null buffer never reach overflow or buffer reads.
    const std::string channelsMessage = invalidArgumentMessage(
        [&] { (void)WavWriter::serialize(nullptr, hugeFrames, WavFormat{48000, 0, 16}); });
    CHECK(!channelsMessage.empty());
    CHECK(channelsMessage.find("channels") != std::string::npos);

    const auto dir = tempDir("daw_wav_writer_invalid_format");
    const auto outPath = dir / "should_not_exist.wav";
    std::filesystem::remove(outPath);
    CHECK(!invalidArgumentMessage([&] {
              WavWriter::save(outPath, nullptr, hugeFrames, WavFormat{48000, 0, 16});
          }).empty());
    CHECK(!std::filesystem::exists(outPath));
    CHECK(!std::filesystem::exists(std::filesystem::path(outPath.string() + ".tmp")));
}

TEST_CASE(wavWriterRejectsRiffChunkSizeOverflow) {
    // 36 + frameCount * 4 must fit in uint32: frameCount <= (0xFFFFFFFF - 36) / 4.
    const std::size_t maxFrames = (0xFFFFFFFFu - 36u) / 4u;
    CHECK(maxFrames == 1073741814U);

    const std::string message = invalidArgumentMessage(
        [&] { (void)WavWriter::serialize(nullptr, maxFrames + 1, kFormat); });
    CHECK(!message.empty());
    CHECK(message.find("frameCount") != std::string::npos);

    CHECK(!invalidArgumentMessage(
               [&] { (void)WavWriter::serialize(nullptr, std::numeric_limits<std::size_t>::max(), kFormat); })
               .empty());

    // Overflow is checked before interleaved is read, so a null buffer is never touched.
    const auto dir = tempDir("daw_wav_writer_overflow");
    const auto outPath = dir / "overflow.wav";
    std::filesystem::remove(outPath);
    CHECK(!invalidArgumentMessage(
               [&] { WavWriter::save(outPath, nullptr, maxFrames + 1, kFormat); })
               .empty());
    CHECK(!std::filesystem::exists(outPath));
}

TEST_CASE(wavWriterSaveWritesParsableFile) {
    const auto dir = tempDir("daw_wav_writer_save");
    const auto path = dir / "saved.wav";
    std::filesystem::remove(path);
    std::filesystem::remove(std::filesystem::path(path.string() + ".tmp"));

    const float samples[] = {-1.0f, 0.5f, 0.0f, 2.0f, 0.25f, -0.25f};
    WavWriter::save(path, samples, 3, kFormat);
    CHECK(std::filesystem::exists(path));
    CHECK(!std::filesystem::exists(std::filesystem::path(path.string() + ".tmp")));

    const std::vector<std::uint8_t> bytes = readFileBytes(path);
    CHECK(bytes.size() == 44U + 3U * 2U * 2U);
    CHECK(bytes == WavWriter::serialize(samples, 3, kFormat));

    const ParsedHeader header = parseHeader(bytes);
    CHECK(header.riff == "RIFF");
    CHECK(header.riffChunkSize == 36U + 12U);
    CHECK(header.wave == "WAVE");
    CHECK(header.fmt == "fmt ");
    CHECK(header.fmtChunkSize == 16U);
    CHECK(header.audioFormat == 1U);
    CHECK(header.channels == 2U);
    CHECK(header.sampleRate == 48000U);
    CHECK(header.byteRate == 192000U);
    CHECK(header.blockAlign == 4U);
    CHECK(header.bitsPerSample == 16U);
    CHECK(header.data == "data");
    CHECK(header.dataLength == 12U);
    CHECK(i16At(bytes, 44) == -32767);
    CHECK(i16At(bytes, 50) == 32767);

    // Saving an empty result through the same path replaces it with a 44-byte header.
    WavWriter::save(path, nullptr, 0, kFormat);
    const std::vector<std::uint8_t> empty = readFileBytes(path);
    CHECK(empty.size() == 44U);
    CHECK(parseHeader(empty).riffChunkSize == 36U);
    CHECK(parseHeader(empty).dataLength == 0U);

    // Saving over an existing file works (Windows rename cannot replace directly).
    const float replacement[] = {0.5f, 0.5f};
    WavWriter::save(path, replacement, 1, kFormat);
    CHECK(readFileBytes(path) == WavWriter::serialize(replacement, 1, kFormat));
    CHECK(!std::filesystem::exists(std::filesystem::path(path.string() + ".tmp")));
}

TEST_CASE(wavWriterSaveFailureLeavesNoPartialFile) {
    const auto dir = tempDir("daw_wav_writer_failure");
    const float samples[] = {0.0f, 0.0f};

    // Nonexistent parent directory.
    const auto missingParent = dir / "no_such_wav_dir";
    const auto missingOut = missingParent / "out.wav";
    CHECK(!std::filesystem::exists(missingParent));
    CHECK(throwsRuntimeError([&] { WavWriter::save(missingOut, samples, 1, kFormat); }));
    CHECK(!std::filesystem::exists(missingOut));
    CHECK(!std::filesystem::exists(missingParent));

    // Output path is an existing non-empty directory, so the final replace fails.
    const auto occupied = dir / "occupied.wav";
    std::filesystem::create_directories(occupied);
    writeText(occupied / "keep.txt", "keep");
    const auto siblingTemp = std::filesystem::path(occupied.string() + ".tmp");
    std::filesystem::remove(siblingTemp);
    CHECK(throwsRuntimeError([&] { WavWriter::save(occupied, samples, 1, kFormat); }));
    CHECK(std::filesystem::is_directory(occupied));
    CHECK(std::filesystem::exists(occupied / "keep.txt"));
    CHECK(!std::filesystem::exists(siblingTemp));

    // Output path is an existing empty directory: must fail and keep the directory.
    const auto emptyDir = dir / "empty_dir.wav";
    std::filesystem::create_directories(emptyDir);
    CHECK(throwsRuntimeError([&] { WavWriter::save(emptyDir, samples, 1, kFormat); }));
    CHECK(std::filesystem::is_directory(emptyDir));
    CHECK(!std::filesystem::exists(std::filesystem::path(emptyDir.string() + ".tmp")));

    // Parent path is a regular file, so the temp file cannot be opened.
    const auto parentFile = dir / "parent_file";
    writeText(parentFile, "x");
    const auto nestedOut = parentFile / "out.wav";
    CHECK(throwsRuntimeError([&] { WavWriter::save(nestedOut, samples, 1, kFormat); }));
    CHECK(!std::filesystem::exists(nestedOut));
    CHECK(!std::filesystem::exists(std::filesystem::path(nestedOut.string() + ".tmp")));
}

TEST_CASE(wavWriterAcceptsMaximumSampleRate) {
    // byteRate is a 32-bit field; sampleRate == 0x3FFFFFFF is the largest value that fits.
    const WavFormat maxRate{0x3FFFFFFF, 2, 16};
    const std::vector<std::uint8_t> empty = WavWriter::serialize(nullptr, 0, maxRate);
    const ParsedHeader emptyHeader = parseHeader(empty);
    CHECK(empty.size() == 44U);
    CHECK(emptyHeader.sampleRate == 0x3FFFFFFFU);
    CHECK(emptyHeader.byteRate == 0xFFFFFFFCU);

    const std::vector<float> samples = {0.25f, -0.25f, 0.5f, -0.5f};
    const std::vector<std::uint8_t> body = WavWriter::serialize(samples.data(), 2, maxRate);
    const ParsedHeader bodyHeader = parseHeader(body);
    CHECK(bodyHeader.sampleRate == 0x3FFFFFFFU);
    CHECK(bodyHeader.byteRate == 0xFFFFFFFCU);
    CHECK(bodyHeader.dataLength == 8U);
}

TEST_CASE(wavWriterRejectsSampleRateAboveByteRateLimit) {
    const float samples[] = {0.0f, 0.0f};
    CHECK(invalidArgumentMessage(
              [&] { (void)WavWriter::serialize(samples, 1, WavFormat{0x40000000, 2, 16}); }) ==
          "WavWriter: sampleRate exceeds 32-bit byteRate limit");
    CHECK(invalidArgumentMessage(
              [&] { (void)WavWriter::serialize(samples, 1, WavFormat{0x7FFFFFFF, 2, 16}); }) ==
          "WavWriter: sampleRate exceeds 32-bit byteRate limit");
    // Validation order: channels and non-positive sampleRate are reported first.
    CHECK(invalidArgumentMessage(
              [&] { (void)WavWriter::serialize(samples, 1, WavFormat{0x40000000, 1, 16}); }) ==
          "WavWriter: channels must be 2");
    CHECK(invalidArgumentMessage(
              [&] { (void)WavWriter::serialize(samples, 1, WavFormat{-1, 2, 16}); }) ==
          "WavWriter: sampleRate must be positive");

    const auto dir = tempDir("daw_wav_writer_sample_rate_limit");
    const auto outPath = dir / "too_fast.wav";
    std::filesystem::remove(outPath);
    std::filesystem::remove(std::filesystem::path(outPath.string() + ".tmp"));
    CHECK(invalidArgumentMessage(
              [&] { WavWriter::save(outPath, samples, 1, WavFormat{0x40000000, 2, 16}); }) ==
          "WavWriter: sampleRate exceeds 32-bit byteRate limit");
    CHECK(!std::filesystem::exists(outPath));
    CHECK(!std::filesystem::exists(std::filesystem::path(outPath.string() + ".tmp")));
}

namespace {

template <typename Fn>
std::string wavRuntimeError(Fn&& fn) {
    try {
        fn();
    } catch (const std::runtime_error& error) {
        return error.what();
    }
    return "<no error>";
}

std::vector<std::string> wavDirectoryEntries(const std::filesystem::path& dir) {
    std::vector<std::string> names;
    for (const auto& entry : std::filesystem::directory_iterator(dir)) {
        names.push_back(entry.path().filename().string());
    }
    return names;
}

std::string wavFileText(const std::filesystem::path& path) {
    const std::vector<std::uint8_t> bytes = readFileBytes(path);
    return std::string(bytes.begin(), bytes.end());
}

}  // namespace

TEST_CASE(wavWriterSaveUsesUniqueTempAndKeepsUserTmpFiles) {
    const auto root = tempDir("daw_wav_writer_unique_temp");
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
    std::filesystem::create_directories(root);
    const float samples[] = {0.25f, -0.25f, 0.5f, -0.5f};
    const WavFormat format{48000, 2, 16};

    // Success path: pre-existing <target>.tmp and <target>.1.tmp keep their content,
    // an existing target is replaced, and no numbered temp file is left behind.
    const auto successDir = root / "success";
    std::filesystem::create_directories(successDir);
    const auto target = successDir / "out.wav";
    writeText(target, "old wav");
    const auto userTmp = std::filesystem::path(target.string() + ".tmp");
    const auto userTmp1 = std::filesystem::path(target.string() + ".1.tmp");
    writeText(userTmp, "keep me");
    writeText(userTmp1, "keep me 1");

    WavWriter::save(target, samples, 2, format);
    CHECK(readFileBytes(target) == WavWriter::serialize(samples, 2, format));
    CHECK(wavFileText(userTmp) == "keep me");
    CHECK(wavFileText(userTmp1) == "keep me 1");
    CHECK(!std::filesystem::exists(std::filesystem::path(target.string() + ".2.tmp")));
    CHECK(wavDirectoryEntries(successDir).size() == 3U);

    // Directory target: fails before any temp file is created; preset temp files stay
    // and no numbered temp file appears next to the directory.
    const auto dirCase = root / "dir_case";
    std::filesystem::create_directories(dirCase);
    const auto dirTarget = dirCase / "out.wav";
    std::filesystem::create_directories(dirTarget);
    const auto dirTmp = std::filesystem::path(dirTarget.string() + ".tmp");
    const auto dirTmp1 = std::filesystem::path(dirTarget.string() + ".1.tmp");
    writeText(dirTmp, "keep me");
    writeText(dirTmp1, "keep me 1");
    CHECK(wavRuntimeError([&] { WavWriter::save(dirTarget, samples, 2, format); }) ==
          "WavWriter: output path is a directory: " + dirTarget.string());
    CHECK(std::filesystem::is_directory(dirTarget));
    CHECK(std::filesystem::is_empty(dirTarget));
    CHECK(wavFileText(dirTmp) == "keep me");
    CHECK(wavFileText(dirTmp1) == "keep me 1");
    CHECK(wavDirectoryEntries(dirCase).size() == 3U);

    // Missing parent directory: all 32 exclusive-open attempts fail, the reported path is
    // the last attempt, and nothing is created.
    const auto missingParent = root / "missing_parent";
    const auto missingTarget = missingParent / "out.wav";
    CHECK(wavRuntimeError([&] { WavWriter::save(missingTarget, samples, 2, format); }) ==
          "WavWriter: cannot open output file: " + missingTarget.string() + ".32.tmp");
    CHECK(!std::filesystem::exists(missingParent));
}

TEST_CASE(wavWriterSaveToNonAsciiPath) {
    const auto root = tempDir("daw_wav_writer_non_ascii");
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
    std::filesystem::create_directories(root);
    const std::filesystem::path target =
        root / std::filesystem::path(std::u8string(u8"鸟之诗.wav"));
    const float samples[] = {0.5f, -0.5f};
    WavWriter::save(target, samples, 1, kFormat);
    CHECK(readFileBytes(target) == WavWriter::serialize(samples, 1, kFormat));

    // A pre-existing <target>.tmp next to the non-ASCII target is skipped and kept.
    const std::filesystem::path userTmp =
        root / std::filesystem::path(std::u8string(u8"鸟之诗.wav.tmp"));
    writeText(userTmp, "keep me");
    WavWriter::save(target, samples, 1, kFormat);
    CHECK(wavFileText(userTmp) == "keep me");
    const std::filesystem::path numbered =
        root / std::filesystem::path(std::u8string(u8"鸟之诗.wav.1.tmp"));
    CHECK(!std::filesystem::exists(numbered));
}
