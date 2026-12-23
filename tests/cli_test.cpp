#include "cli_app.hpp"
#include "smf_builder.hpp"
#include "test_framework.hpp"

#include "daw/io/project_json.hpp"
#include "daw/io/smf_reader.hpp"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <string>
#include <vector>

using namespace daw::test;

namespace {

std::filesystem::path tempDir() {
    const auto dir = std::filesystem::temp_directory_path() / "daw_cli_test";
    std::filesystem::create_directories(dir);
    return dir;
}

std::string readText(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    return std::string(
        std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
}

int runCli(std::vector<std::string> args) {
    std::vector<char*> argv;
    argv.reserve(args.size());
    for (auto& arg : args) argv.push_back(arg.data());
    return daw::cli::run(static_cast<int>(argv.size()), argv.data());
}

struct CapturedRun {
    int exitCode = 0;
    std::string stderrText;
};

// Redirects std::cerr for the duration of the call so diagnostics can be asserted.
CapturedRun runCliCapturingStderr(std::vector<std::string> args) {
    std::ostringstream captured;
    std::streambuf* original = std::cerr.rdbuf(captured.rdbuf());
    int exitCode = 0;
    try {
        exitCode = runCli(std::move(args));
    } catch (...) {
        std::cerr.rdbuf(original);
        throw;
    }
    std::cerr.rdbuf(original);
    return CapturedRun{exitCode, captured.str()};
}

Bytes simpleMidi() {
    Bytes events;
    addMeta(events, 0, 0x03, ascii("Piano"));
    addMeta(events, 0, 0x51, bytes({0x07, 0xA1, 0x20}));
    addMeta(events, 0, 0x58, bytes({4, 2, 24, 8}));
    addEvent(events, 0, channelMessage(0x90, 60, 100));
    addEvent(events, 480, channelMessage(0x80, 60, 0));
    addMeta(events, 0, 0x2F, {});
    return smf(0, 480, {events});
}

void writeBytes(const std::filesystem::path& path, const Bytes& data) {
    std::ofstream output(path, std::ios::binary);
    output.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
}

}  // namespace

TEST_CASE(cliRejectsWrongArguments) {
    CHECK(runCli({"daw_cli"}) != 0);
    CHECK(runCli({"daw_cli", "midi2json"}) != 0);
    CHECK(runCli({"daw_cli", "midi2json", "only_one_arg"}) != 0);
    CHECK(runCli({"daw_cli", "json2midi", "only_one_arg"}) != 0);
    CHECK(runCli({"daw_cli", "bogus", "a", "b"}) != 0);
}

TEST_CASE(cliMidiToJsonToMidiRoundTrips) {
    const auto dir = tempDir();
    const auto midiPath = dir / "in.mid";
    const auto jsonPath = dir / "out.json";
    const auto backPath = dir / "back.mid";
    const auto jsonPath2 = dir / "out2.json";
    std::filesystem::remove(jsonPath);
    std::filesystem::remove(backPath);
    std::filesystem::remove(jsonPath2);
    writeBytes(midiPath, simpleMidi());

    CHECK(runCli({"daw_cli", "midi2json", midiPath.string(), jsonPath.string()}) == 0);
    CHECK(std::filesystem::exists(jsonPath));

    const auto parsed = daw::io::ProjectJson::load(jsonPath);
    CHECK(parsed.tracks.size() == 1U);
    CHECK(parsed.tracks[0].id == "t1");
    CHECK(parsed.tracks[0].name == "Piano");
    CHECK(parsed.tracks[0].clips.size() == 1U);
    CHECK(parsed.tracks[0].clips[0].id == "c2");
    CHECK(parsed.tracks[0].clips[0].notes.size() == 1U);
    CHECK(parsed.tracks[0].clips[0].notes[0].id == "n3");
    CHECK(parsed.tracks[0].clips[0].notes[0].pitch == 60);
    CHECK(parsed.tracks[0].clips[0].notes[0].durationTicks == 960);
    CHECK(parsed.nextId == 4U);
    // midi2json writes version 2.
    const std::string jsonText = readText(jsonPath);
    CHECK(jsonText.find("\"version\": 2,") != std::string::npos);
    CHECK(jsonText.find("\"nextId\": 4,") != std::string::npos);

    CHECK(runCli({"daw_cli", "json2midi", jsonPath.string(), backPath.string()}) == 0);
    CHECK(std::filesystem::exists(backPath));
    const auto backSmf = daw::io::SmfReader::readFile(backPath);
    CHECK(backSmf.ppq == 960);
    CHECK(backSmf.tracks.size() == 1U);
    CHECK(backSmf.tracks[0].name == "Piano");

    CHECK(runCli({"daw_cli", "midi2json", backPath.string(), jsonPath2.string()}) == 0);
    CHECK(readText(jsonPath) == readText(jsonPath2));
}

TEST_CASE(cliReportsErrorsAndLeavesNoPartialOutput) {
    const auto dir = tempDir();
    const auto badMidi = dir / "bad.mid";
    const auto badJson = dir / "bad.json";
    const auto outPath = dir / "should_not_exist.out";
    std::filesystem::remove(outPath);

    writeBytes(badMidi, bytes({'M', 'T', 'h', 'd', 0, 0}));
    CHECK(runCli({"daw_cli", "midi2json", badMidi.string(), outPath.string()}) != 0);
    CHECK(!std::filesystem::exists(outPath));

    {
        std::ofstream out(badJson);
        out << "{ not valid json";
    }
    CHECK(runCli({"daw_cli", "json2midi", badJson.string(), outPath.string()}) != 0);
    CHECK(!std::filesystem::exists(outPath));

    const auto missing = dir / "missing.mid";
    std::filesystem::remove(missing);
    CHECK(runCli({"daw_cli", "midi2json", missing.string(), outPath.string()}) != 0);
    CHECK(!std::filesystem::exists(outPath));
}

TEST_CASE(cliJsonToMidiMigratesV1Input) {
    const auto dir = tempDir();
    const auto v1Path = dir / "v1.json";
    const auto v2Path = dir / "v1_migrated.json";
    const auto midiPath = dir / "v1_back.mid";
    std::filesystem::remove(v2Path);
    std::filesystem::remove(midiPath);
    {
        std::ofstream out(v1Path, std::ios::binary);
        out << "{\"format\":\"daw.project\",\"version\":1,\"ppq\":960,"
               "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
               "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],"
               "\"tracks\":[{\"name\":\"Old\",\"notes\":["
               "{\"pitch\":60,\"velocity\":100,\"channel\":0,\"startTick\":480,\"durationTicks\":480}"
               "],\"controlEvents\":[]}]}";
    }
    const CapturedRun migratedRun = runCliCapturingStderr({"daw_cli", "json2midi", v1Path.string(), midiPath.string()});
    CHECK(migratedRun.exitCode == 0);
    CHECK(migratedRun.stderrText.find("note: migrated project from version 1 to version 2") != std::string::npos);
    CHECK(std::filesystem::exists(midiPath));
    // Save that migrated project and check it is written as v2.
    const daw::io::LoadResult migrated = daw::io::ProjectJson::loadFile(v1Path);
    CHECK(migrated.migratedFromV1);
    daw::io::ProjectJson::save(migrated.project, v2Path);
    const std::string v2Text = readText(v2Path);
    CHECK(v2Text.find("\"version\": 2,") != std::string::npos);
    CHECK(v2Text.find("\"startTick\": 480,") != std::string::npos);
    CHECK(v2Text.find("\"startTick\": 0,") != std::string::npos);

    const auto v2MidiPath = dir / "v2_back.mid";
    std::filesystem::remove(v2MidiPath);
    const CapturedRun v2Run = runCliCapturingStderr({"daw_cli", "json2midi", v2Path.string(), v2MidiPath.string()});
    CHECK(v2Run.exitCode == 0);
    CHECK(v2Run.stderrText.find("migrated") == std::string::npos);
}
