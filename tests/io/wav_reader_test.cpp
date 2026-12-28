#include "test_framework.hpp"

#include "daw/io/wav_reader.hpp"
#include "daw/io/wav_writer.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

using namespace daw::io;
using namespace daw::test;

namespace {

constexpr WavFormat kFormat{48000, 2, 16};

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

std::uint16_t u16At(const std::vector<std::uint8_t>& bytes, std::size_t offset) {
    return static_cast<std::uint16_t>(
        static_cast<std::uint16_t>(bytes[offset]) |
        static_cast<std::uint16_t>(static_cast<std::uint16_t>(bytes[offset + 1]) << 8));
}

std::int16_t i16At(const std::vector<std::uint8_t>& bytes, std::size_t offset) {
    return static_cast<std::int16_t>(u16At(bytes, offset));
}

std::vector<std::uint8_t> riffHeader() {
    std::vector<std::uint8_t> out;
    appendAscii(out, "RIFF");
    appendU32(out, 4);
    appendAscii(out, "WAVE");
    return out;
}

std::vector<std::uint8_t> builtChunk(const char* id, const std::vector<std::uint8_t>& body) {
    std::vector<std::uint8_t> out;
    appendAscii(out, id);
    appendU32(out, static_cast<std::uint32_t>(body.size()));
    out.insert(out.end(), body.begin(), body.end());
    if (body.size() % 2 != 0) out.push_back(0);
    return out;
}

std::vector<std::uint8_t> wavFromChunks(const std::vector<std::vector<std::uint8_t>>& chunks) {
    std::vector<std::uint8_t> body;
    for (const auto& item : chunks) body.insert(body.end(), item.begin(), item.end());
    std::vector<std::uint8_t> out = riffHeader();
    out[4] = static_cast<std::uint8_t>((4U + body.size()) & 0xFFU);
    out[5] = static_cast<std::uint8_t>(((4U + body.size()) >> 8) & 0xFFU);
    out[6] = static_cast<std::uint8_t>(((4U + body.size()) >> 16) & 0xFFU);
    out[7] = static_cast<std::uint8_t>(((4U + body.size()) >> 24) & 0xFFU);
    out.insert(out.end(), body.begin(), body.end());
    return out;
}

struct FmtFields {
    std::uint16_t format = 1;
    std::uint16_t channels = 2;
    std::uint32_t sampleRate = 48000;
    std::uint16_t bitsPerSample = 16;
};

std::vector<std::uint8_t> fmtBody(const FmtFields& fields = FmtFields{}) {
    std::vector<std::uint8_t> body;
    appendU16(body, fields.format);
    appendU16(body, fields.channels);
    appendU32(body, fields.sampleRate);
    appendU32(body, fields.sampleRate * 4U);
    appendU16(body, 4);
    appendU16(body, fields.bitsPerSample);
    return body;
}

std::vector<std::uint8_t> fmtChunk(const FmtFields& fields = FmtFields{}) {
    return builtChunk("fmt ", fmtBody(fields));
}

std::vector<std::uint8_t> dataChunk(const std::vector<std::uint8_t>& pcm) {
    return builtChunk("data", pcm);
}

std::vector<std::uint8_t> pcmBytes(std::initializer_list<std::int16_t> samples) {
    std::vector<std::uint8_t> out;
    for (const std::int16_t sample : samples) {
        appendU16(out, static_cast<std::uint16_t>(sample));
    }
    return out;
}

void expectParseError(const std::vector<std::uint8_t>& bytes, const std::string& message) {
    try {
        (void)WavReader::parse(bytes);
    } catch (const WavParseError& error) {
        const std::string actual = error.what();
        if (actual != "WAV: " + message) {
            throw Failure("expected 'WAV: " + message + "', got '" + actual + "'");
        }
        return;
    } catch (const std::exception& error) {
        throw Failure(std::string("expected WavParseError, got: ") + error.what());
    }
    throw Failure("expected WavParseError 'WAV: " + message + "' but parse succeeded");
}

std::string utf8Path(const std::filesystem::path& path) {
    const std::u8string utf8 = path.u8string();
    return std::string(reinterpret_cast<const char*>(utf8.data()), utf8.size());
}

std::filesystem::path tempDir(const char* name) {
    const auto dir = std::filesystem::temp_directory_path() / name;
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
    std::filesystem::create_directories(dir);
    return dir;
}

void writeBytes(const std::filesystem::path& path, const std::vector<std::uint8_t>& bytes) {
    std::ofstream output(path, std::ios::binary);
    output.write(reinterpret_cast<const char*>(bytes.data()),
                 static_cast<std::streamsize>(bytes.size()));
}

std::string readFileErrorMessage(const std::filesystem::path& path) {
    try {
        (void)WavReader::readFile(path);
    } catch (const WavParseError& error) {
        return error.what();
    }
    return {};
}

}  // namespace

TEST_CASE(wavReaderParsesEmptyPcmFromWriter) {
    const std::vector<std::uint8_t> bytes = WavWriter::serialize(nullptr, 0, kFormat);
    const WavData data = WavReader::parse(bytes);
    CHECK(data.sampleRate == 48000);
    CHECK(data.channels == 2);
    CHECK(data.frameCount == 0U);
    CHECK(data.interleaved.empty());

    const WavFormat parsedFormat{data.sampleRate, data.channels, 16};
    const std::vector<std::uint8_t> rewritten =
        WavWriter::serialize(data.interleaved.data(), data.frameCount, parsedFormat);
    CHECK(rewritten == bytes);
}

TEST_CASE(wavReaderParsesSingleFrameFromWriter) {
    const float samples[] = {1.0f, -1.0f};
    const std::vector<std::uint8_t> bytes = WavWriter::serialize(samples, 1, kFormat);
    const WavData data = WavReader::parse(bytes);
    CHECK(data.sampleRate == 48000);
    CHECK(data.channels == 2);
    CHECK(data.frameCount == 1U);
    CHECK(data.interleaved.size() == 2U);
    CHECK(data.interleaved[0] == 1.0f);
    CHECK(data.interleaved[1] == -1.0f);

    const WavFormat parsedFormat{data.sampleRate, data.channels, 16};
    const std::vector<std::uint8_t> rewritten =
        WavWriter::serialize(data.interleaved.data(), data.frameCount, parsedFormat);
    CHECK(rewritten == bytes);
}

TEST_CASE(wavReaderParsesMultiFramePcmAndDecodesFormula) {
    // Each input is chosen to sit exactly on a WavWriter PCM code.
    const float unit = 1.0f / 32767.0f;
    const float samples[] = {
        8312.0f * unit, -8312.0f * unit,  // 8312, -8312
        0.0f, 0.0f,                        // 0, 0
        0.5f, -0.5f,                      // rounds to 16384, -16384
        0.25f, -0.25f,                    // rounds to 8192, -8192
        1.0f, -1.0f,                      // 32767, -32767
    };
    const std::vector<std::uint8_t> bytes = WavWriter::serialize(samples, 5, kFormat);
    const WavData data = WavReader::parse(bytes);
    CHECK(data.sampleRate == 48000);
    CHECK(data.channels == 2);
    CHECK(data.frameCount == 5U);
    CHECK(data.interleaved.size() == 10U);
    CHECK(data.interleaved[0] == 8312.0f / 32767.0f);
    CHECK(data.interleaved[1] == -8312.0f / 32767.0f);
    CHECK(data.interleaved[2] == 0.0f);
    CHECK(data.interleaved[3] == 0.0f);
    CHECK(data.interleaved[4] == 16384.0f / 32767.0f);
    CHECK(data.interleaved[5] == -16384.0f / 32767.0f);
    CHECK(data.interleaved[6] == 8192.0f / 32767.0f);
    CHECK(data.interleaved[7] == -8192.0f / 32767.0f);
    CHECK(data.interleaved[8] == 1.0f);
    CHECK(data.interleaved[9] == -1.0f);

    const WavFormat parsedFormat{data.sampleRate, data.channels, 16};
    const std::vector<std::uint8_t> rewritten =
        WavWriter::serialize(data.interleaved.data(), data.frameCount, parsedFormat);
    CHECK(rewritten == bytes);

    // sampleRate comes from the fmt chunk, not from a fixed default.
    const std::vector<std::uint8_t> otherRateBytes =
        WavWriter::serialize(samples, 5, WavFormat{22050, 2, 16});
    const WavData otherRate = WavReader::parse(otherRateBytes);
    CHECK(otherRate.sampleRate == 22050);
    CHECK(otherRate.channels == 2);
    CHECK(otherRate.frameCount == 5U);
    CHECK(otherRate.interleaved == data.interleaved);
}

TEST_CASE(wavReaderSkipsUnknownChunksWithPadding) {
    const std::vector<std::uint8_t> pcm = pcmBytes({16384, -16384, 32767, -32767});
    // Odd-sized unknown chunks carry a pad byte; the even one does not.
    const std::vector<std::uint8_t> oddBefore = builtChunk("JUNK", {1, 2, 3});
    const std::vector<std::uint8_t> evenBefore = builtChunk("LIST", {9, 8, 7, 6});
    const std::vector<std::uint8_t> oddAfter = builtChunk("tail", {4, 5, 6, 7, 8});
    const std::vector<std::uint8_t> oddLead = builtChunk("lead", {1, 2, 3, 4, 5});
    const std::vector<std::uint8_t> bytes =
        wavFromChunks({oddLead, fmtChunk(), oddBefore, evenBefore, dataChunk(pcm), oddAfter});

    // Odd chunks occupy 8 + body + 1 bytes, so the next chunk header is aligned:
    // 12-byte header + 14-byte odd "lead" = offset 26; 26 + 24-byte fmt + 12-byte odd JUNK = 62.
    CHECK(bytes[26] == static_cast<std::uint8_t>('f'));
    CHECK(bytes[62] == static_cast<std::uint8_t>('L'));

    const WavData data = WavReader::parse(bytes);
    CHECK(data.sampleRate == 48000);
    CHECK(data.channels == 2);
    CHECK(data.frameCount == 2U);
    CHECK(data.interleaved[0] == 16384.0f / 32767.0f);
    CHECK(data.interleaved[1] == -16384.0f / 32767.0f);
    CHECK(data.interleaved[2] == 1.0f);
    CHECK(data.interleaved[3] == -1.0f);
}

TEST_CASE(wavReaderAcceptsFmtChunkLargerThan16) {
    std::vector<std::uint8_t> body = fmtBody();
    body.push_back(0);
    body.push_back(0);
    const std::vector<std::uint8_t> bytes =
        wavFromChunks({builtChunk("fmt ", body), dataChunk(pcmBytes({0, 0}))});
    const WavData data = WavReader::parse(bytes);
    CHECK(data.frameCount == 1U);
    CHECK(data.interleaved[0] == 0.0f);
    CHECK(data.interleaved[1] == 0.0f);
}

TEST_CASE(wavReaderIgnoresRiffSizeField) {
    const float samples[] = {0.5f, -0.5f, 0.0f, 1.0f};
    const std::vector<std::uint8_t> original = WavWriter::serialize(samples, 2, kFormat);

    for (const std::uint32_t riffSize : {0U, 4U, 36U, 0xFFFFFFF0U}) {
        std::vector<std::uint8_t> bytes = original;
        bytes[4] = static_cast<std::uint8_t>(riffSize & 0xFFU);
        bytes[5] = static_cast<std::uint8_t>((riffSize >> 8) & 0xFFU);
        bytes[6] = static_cast<std::uint8_t>((riffSize >> 16) & 0xFFU);
        bytes[7] = static_cast<std::uint8_t>((riffSize >> 24) & 0xFFU);

        const WavData data = WavReader::parse(bytes);
        CHECK(data.frameCount == 2U);
        CHECK(data.interleaved[0] == 16384.0f / 32767.0f);
        CHECK(data.interleaved[1] == -16384.0f / 32767.0f);
        CHECK(data.interleaved[2] == 0.0f);
        CHECK(data.interleaved[3] == 1.0f);
    }
}

TEST_CASE(wavReaderRejectsInvalidRiffHeader) {
    expectParseError({}, "not a RIFF/WAVE file");
    expectParseError(std::vector<std::uint8_t>(11, 0), "not a RIFF/WAVE file");

    std::vector<std::uint8_t> mislabeled = riffHeader();
    mislabeled[3] = static_cast<std::uint8_t>('X');  // RIFX
    expectParseError(mislabeled, "not a RIFF/WAVE file");

    std::vector<std::uint8_t> notWave = riffHeader();
    notWave[8] = static_cast<std::uint8_t>('A');
    notWave[9] = static_cast<std::uint8_t>('V');
    notWave[10] = static_cast<std::uint8_t>('I');
    notWave[11] = static_cast<std::uint8_t>(' ');
    expectParseError(notWave, "not a RIFF/WAVE file");

    std::vector<std::uint8_t> swapped = riffHeader();
    swapped[0] = static_cast<std::uint8_t>('W');
    swapped[8] = static_cast<std::uint8_t>('R');
    expectParseError(swapped, "not a RIFF/WAVE file");

    // A valid header followed by a valid chunk is still rejected when the
    // first four bytes are wrong.
    std::vector<std::uint8_t> prefixed(4, 0);
    const std::vector<std::uint8_t> valid =
        wavFromChunks({fmtChunk(), dataChunk(pcmBytes({0, 0}))});
    prefixed.insert(prefixed.end(), valid.begin(), valid.end());
    expectParseError(prefixed, "not a RIFF/WAVE file");
}

TEST_CASE(wavReaderRejectsMissingChunks) {
    expectParseError(riffHeader(), "missing fmt chunk");

    const std::vector<std::uint8_t> onlyUnknown =
        wavFromChunks({builtChunk("JUNK", {1, 2, 3, 4})});
    expectParseError(onlyUnknown, "missing fmt chunk");

    const std::vector<std::uint8_t> onlyFmt = wavFromChunks({fmtChunk()});
    expectParseError(onlyFmt, "missing data chunk");

    const std::vector<std::uint8_t> fmtAndUnknown =
        wavFromChunks({fmtChunk(), builtChunk("JUNK", {1, 2, 3})});
    expectParseError(fmtAndUnknown, "missing data chunk");
}

TEST_CASE(wavReaderRejectsDataBeforeFmt) {
    const std::vector<std::uint8_t> dataFirst =
        wavFromChunks({dataChunk(pcmBytes({0, 0})), fmtChunk()});
    expectParseError(dataFirst, "data chunk before fmt chunk");

    // The fmt-order check precedes the frame-size check.
    const std::vector<std::uint8_t> badSizeFirst =
        wavFromChunks({dataChunk({1, 2, 3, 4, 5, 6}), fmtChunk()});
    expectParseError(badSizeFirst, "data chunk before fmt chunk");

    // A data chunk before fmt fails immediately, even though fmt is valid later.
    const std::vector<std::uint8_t> dataFmtData = wavFromChunks(
        {dataChunk(pcmBytes({0, 0})), fmtChunk(), dataChunk(pcmBytes({0, 0}))});
    expectParseError(dataFmtData, "data chunk before fmt chunk");
}

TEST_CASE(wavReaderRejectsInvalidFmtFields) {
    // fmt chunk too small: size 12 and size 0, before any field checks.
    std::vector<std::uint8_t> smallBody = fmtBody();
    smallBody.resize(12);
    expectParseError(wavFromChunks({builtChunk("fmt ", smallBody), dataChunk(pcmBytes({0, 0}))}),
                     "fmt chunk too small");
    expectParseError(wavFromChunks({builtChunk("fmt ", {}), dataChunk(pcmBytes({0, 0}))}),
                     "fmt chunk too small");
    // A small fmt chunk is reported as too small even if its fields are invalid.
    std::vector<std::uint8_t> smallBad = fmtBody(FmtFields{2, 1, 0, 8});
    smallBad.resize(12);
    expectParseError(wavFromChunks({builtChunk("fmt ", smallBad), dataChunk(pcmBytes({0, 0}))}),
                     "fmt chunk too small");

    for (const std::uint16_t format : {0U, 2U, 3U, 0xFFFEU}) {
        expectParseError(
            wavFromChunks(
                {fmtChunk(FmtFields{format, 2, 48000, 16}), dataChunk(pcmBytes({0, 0}))}),
            "unsupported audio format");
    }
    // Format is checked before bitsPerSample.
    expectParseError(
        wavFromChunks({fmtChunk(FmtFields{3, 2, 48000, 8}), dataChunk(pcmBytes({0, 0}))}),
        "unsupported audio format");

    for (const std::uint16_t bits : {8U, 24U, 0U, 32U}) {
        expectParseError(
            wavFromChunks(
                {fmtChunk(FmtFields{1, 2, 48000, bits}), dataChunk(pcmBytes({0, 0}))}),
            "bitsPerSample must be 16");
    }
    // bitsPerSample is checked before channels.
    expectParseError(
        wavFromChunks({fmtChunk(FmtFields{1, 1, 48000, 24}), dataChunk(pcmBytes({0, 0}))}),
        "bitsPerSample must be 16");

    for (const std::uint16_t channels : {0U, 1U, 3U}) {
        expectParseError(
            wavFromChunks(
                {fmtChunk(FmtFields{1, channels, 48000, 16}), dataChunk(pcmBytes({0, 0}))}),
            "channels must be 2");
    }
    expectParseError(
        wavFromChunks({fmtChunk(FmtFields{1, 1, 0, 16}), dataChunk(pcmBytes({0, 0}))}),
        "channels must be 2");

    expectParseError(
        wavFromChunks({fmtChunk(FmtFields{1, 2, 0, 16}), dataChunk(pcmBytes({0, 0}))}),
        "sampleRate must be positive");
}

TEST_CASE(wavReaderRejectsInvalidDataChunk) {
    for (const std::size_t size : {std::size_t{1}, std::size_t{2}, std::size_t{3},
                                   std::size_t{5}, std::size_t{6}, std::size_t{7}}) {
        const std::vector<std::uint8_t> pcm(size, 0);
        expectParseError(wavFromChunks({fmtChunk(), dataChunk(pcm)}),
                         "data chunk length is not a multiple of the frame size");
    }

    // fmt validation precedes data validation even when data comes later.
    expectParseError(
        wavFromChunks({fmtChunk(FmtFields{2, 2, 48000, 16}), dataChunk({1, 2, 3, 4, 5, 6})}),
        "unsupported audio format");
}

TEST_CASE(wavReaderRejectsTruncatedChunks) {
    // Partial chunk header after the file header.
    {
        std::vector<std::uint8_t> bytes = riffHeader();
        appendAscii(bytes, "fmt ");
        expectParseError(bytes, "truncated chunk");

        std::vector<std::uint8_t> oneByte = riffHeader();
        oneByte.push_back(0);
        expectParseError(oneByte, "truncated chunk");
    }

    // Chunk header declares fmt size 16 but fewer bytes follow.
    {
        std::vector<std::uint8_t> bytes = riffHeader();
        appendAscii(bytes, "fmt ");
        appendU32(bytes, 16);
        for (int i = 0; i < 8; ++i) bytes.push_back(0);
        expectParseError(bytes, "truncated chunk");
    }

    // Truncated fmt data is reported as truncated even though the fmt fields
    // would also be invalid if read as a smaller chunk.
    {
        std::vector<std::uint8_t> bytes = riffHeader();
        appendAscii(bytes, "fmt ");
        appendU32(bytes, 16);
        std::vector<std::uint8_t> body = fmtBody(FmtFields{2, 1, 0, 8});
        body.resize(10);
        bytes.insert(bytes.end(), body.begin(), body.end());
        expectParseError(bytes, "truncated chunk");
    }

    // Chunk header declares data size 8 but only 4 bytes follow.
    {
        std::vector<std::uint8_t> bytes = riffHeader();
        const std::vector<std::uint8_t> fmt = fmtChunk();
        bytes.insert(bytes.end(), fmt.begin(), fmt.end());
        appendAscii(bytes, "data");
        appendU32(bytes, 8);
        appendU32(bytes, 0);
        expectParseError(bytes, "truncated chunk");
    }

    // Chunk data truncated in the middle of a writer-produced file.
    {
        const float samples[] = {0.5f, -0.5f, 0.25f, -0.25f};
        std::vector<std::uint8_t> bytes = WavWriter::serialize(samples, 2, kFormat);
        bytes.pop_back();
        expectParseError(bytes, "truncated chunk");
    }

    // Unknown chunk with declared size past EOF.
    {
        std::vector<std::uint8_t> bytes = riffHeader();
        appendAscii(bytes, "JUNK");
        appendU32(bytes, 100);
        bytes.push_back(1);
        expectParseError(bytes, "truncated chunk");
    }
}

TEST_CASE(wavReaderDecodesFullScaleNegativeSample) {
    const std::vector<std::uint8_t> bytes = wavFromChunks(
        {fmtChunk(), dataChunk(pcmBytes({0, 16384, -32768, 32767, -16384, -32767}))});
    const WavData data = WavReader::parse(bytes);
    CHECK(data.frameCount == 3U);
    CHECK(data.interleaved.size() == 6U);
    CHECK(data.interleaved[0] == 0.0f);
    CHECK(data.interleaved[1] == 16384.0f / 32767.0f);
    CHECK(data.interleaved[2] == -1.0f);
    CHECK(data.interleaved[3] == 1.0f);
    CHECK(data.interleaved[4] == -16384.0f / 32767.0f);
    CHECK(data.interleaved[5] == -1.0f);

    const WavFormat parsedFormat{data.sampleRate, data.channels, 16};
    const std::vector<std::uint8_t> rewritten =
        WavWriter::serialize(data.interleaved.data(), data.frameCount, parsedFormat);
    CHECK(rewritten.size() == bytes.size());
    // External -32768 decodes to -1.0 and re-encodes as -32767.
    CHECK(i16At(rewritten, 44 + 4) == -32767);
    CHECK(i16At(rewritten, 44) == 0);
    CHECK(i16At(rewritten, 44 + 2) == 16384);
    CHECK(i16At(rewritten, 44 + 6) == 32767);
    CHECK(i16At(rewritten, 44 + 8) == -16384);
    CHECK(i16At(rewritten, 44 + 10) == -32767);
    CHECK(rewritten != bytes);

    // Re-parsing the rewritten bytes yields the same float frames.
    const WavData again = WavReader::parse(rewritten);
    CHECK(again.interleaved == data.interleaved);
}

TEST_CASE(wavReaderReadFileMatchesParse) {
    const auto dir = tempDir("daw_wav_reader_read_file");
    const auto path = dir / "saved.wav";
    const float samples[] = {1.0f, -1.0f, 0.5f, -0.25f, 0.0f, 8312.0f / 32767.0f};
    WavWriter::save(path, samples, 3, WavFormat{44100, 2, 16});

    const std::vector<std::uint8_t> bytes = WavWriter::serialize(samples, 3, WavFormat{44100, 2, 16});
    const WavData fromFile = WavReader::readFile(path);
    const WavData fromParse = WavReader::parse(bytes);
    CHECK(fromFile.sampleRate == 44100);
    CHECK(fromFile.channels == 2);
    CHECK(fromFile.frameCount == 3U);
    CHECK(fromFile.interleaved == fromParse.interleaved);
    CHECK(fromFile.interleaved.size() == 6U);
    CHECK(fromFile.interleaved[0] == 1.0f);
    CHECK(fromFile.interleaved[1] == -1.0f);

    const auto missing = dir / "does_not_exist.wav";
    CHECK(readFileErrorMessage(missing) == "WAV: cannot open file: " + utf8Path(missing));

    // Non-ASCII path survives the UTF-8 conversion in the error message.
    const auto missingUtf8 = dir / std::filesystem::path(u8"缺失.wav");
    CHECK(readFileErrorMessage(missingUtf8) == "WAV: cannot open file: " + utf8Path(missingUtf8));

    // A directory cannot be opened as a file, even when it exists.
    CHECK(readFileErrorMessage(dir) == "WAV: cannot open file: " + utf8Path(dir));

    // A readable file with an invalid header reports a parse error.
    const auto badPath = dir / "bad.wav";
    writeBytes(badPath, std::vector<std::uint8_t>(16, 0));
    CHECK(readFileErrorMessage(badPath) == "WAV: not a RIFF/WAVE file");

    const auto tooShortPath = dir / "short.wav";
    writeBytes(tooShortPath, std::vector<std::uint8_t>(3, 0));
    CHECK(readFileErrorMessage(tooShortPath) == "WAV: not a RIFF/WAVE file");

    // readFile uses the WavParseError type, which derives from std::runtime_error.
    bool caughtRuntime = false;
    try {
        (void)WavReader::readFile(missing);
    } catch (const std::runtime_error&) {
        caughtRuntime = true;
    }
    CHECK(caughtRuntime);
}

TEST_CASE(wavReaderParsesOneSecondWithinTimeLimit) {
    std::vector<float> samples(48000U * 2U);
    for (std::size_t i = 0; i < samples.size(); ++i) {
        samples[i] = static_cast<float>(static_cast<int>(i % 2001U) - 1000) / 1000.0f;
    }
    const std::vector<std::uint8_t> bytes =
        WavWriter::serialize(samples.data(), 48000, kFormat);
    CHECK(bytes.size() == 44U + 192000U);

    const auto start = std::chrono::steady_clock::now();
    const WavData data = WavReader::parse(bytes);
    const auto finish = std::chrono::steady_clock::now();
    const double elapsedMs = std::chrono::duration<double, std::milli>(finish - start).count();
    std::cout << "wav_reader: parsed 48000 frames in " << elapsedMs << " ms\n";

    CHECK(data.sampleRate == 48000);
    CHECK(data.channels == 2);
    CHECK(data.frameCount == 48000U);
    CHECK(data.interleaved.size() == 96000U);
    // frames[0] = (-1.0, -0.999) -> PCM (-32767, -32734) -> (-1.0, -32734/32767).
    CHECK(data.interleaved[0] == -1.0f);
    CHECK(data.interleaved[1] == -32734.0f / 32767.0f);
    // frames[1000] = (1.0, -1.0) -> PCM (32767, -32767) -> (1.0, -1.0).
    CHECK(data.interleaved[2000] == 1.0f);
    CHECK(data.interleaved[2001] == -1.0f);
    CHECK(elapsedMs < 50.0);
}
