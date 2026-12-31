#include "cli_app.hpp"
#include "smf_builder.hpp"
#include "test_framework.hpp"

#include "platform/fake_audio_device.hpp"

#include "daw/core/document.hpp"
#include "daw/core/editor.hpp"
#include "daw/core/query.hpp"
#include "daw/io/autosave.hpp"
#include "daw/io/project_json.hpp"
#include "daw/io/query_json.hpp"
#include "daw/io/smf_reader.hpp"
#include "daw/io/wav_writer.hpp"
#include "daw/platform/audio_device.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <memory>
#include <sstream>
#include <stdexcept>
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

std::vector<std::uint8_t> readBytes(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    return std::vector<std::uint8_t>(
        std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
}

std::uint32_t leU32At(const std::vector<std::uint8_t>& bytes, std::size_t offset) {
    return static_cast<std::uint32_t>(bytes[offset]) |
           (static_cast<std::uint32_t>(bytes[offset + 1]) << 8) |
           (static_cast<std::uint32_t>(bytes[offset + 2]) << 16) |
           (static_cast<std::uint32_t>(bytes[offset + 3]) << 24);
}

std::string asciiAt(const std::vector<std::uint8_t>& bytes, std::size_t offset, std::size_t count) {
    return std::string(bytes.begin() + static_cast<std::ptrdiff_t>(offset),
                       bytes.begin() + static_cast<std::ptrdiff_t>(offset + count));
}

void checkWavHeader(const std::filesystem::path& path, std::size_t expectedFrames) {
    const std::vector<std::uint8_t> bytes = readBytes(path);
    const std::size_t dataLength = expectedFrames * 2U * 2U;
    CHECK(bytes.size() == 44U + dataLength);
    CHECK(asciiAt(bytes, 0, 4) == "RIFF");
    CHECK(leU32At(bytes, 4) == 36U + dataLength);
    CHECK(asciiAt(bytes, 8, 4) == "WAVE");
    CHECK(asciiAt(bytes, 12, 4) == "fmt ");
    CHECK(leU32At(bytes, 16) == 16U);
    CHECK(leU32At(bytes, 24) == 48000U);
    CHECK(leU32At(bytes, 28) == 192000U);
    CHECK(asciiAt(bytes, 36, 4) == "data");
    CHECK(leU32At(bytes, 40) == dataLength);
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

struct CapturedOutput {
    int exitCode = 0;
    std::string stdoutText;
    std::string stderrText;
};

CapturedOutput runCliCapturingBoth(std::vector<std::string> args) {
    std::ostringstream out;
    std::ostringstream err;
    std::streambuf* originalOut = std::cout.rdbuf(out.rdbuf());
    std::streambuf* originalErr = std::cerr.rdbuf(err.rdbuf());
    int exitCode = 0;
    try {
        exitCode = runCli(std::move(args));
    } catch (...) {
        std::cout.rdbuf(originalOut);
        std::cerr.rdbuf(originalErr);
        throw;
    }
    std::cout.rdbuf(originalOut);
    std::cerr.rdbuf(originalErr);
    return CapturedOutput{exitCode, out.str(), err.str()};
}

void writeText(const std::filesystem::path& path, const std::string& text) {
    std::ofstream out(path, std::ios::binary);
    out << text;
}

// docs/data-models.md 9.6 example: 120 BPM, track t1 (builtin.synth/default, unity gain,
// centered pan) with clip c2 (length 960) holding note n3 (60, velocity 100, tick 0,
// duration 480). Renders to 14400 frames = 0.3 s at 48000 Hz.
daw::core::Project makeRenderExampleProject() {
    daw::core::Project project;
    project.tempoMap = {daw::core::TempoEvent{0, 500000}};
    project.timeSignatures = {daw::core::TimeSignatureEvent{0, 4, 4}};
    daw::core::Track track;
    track.id = "t1";
    track.name = "Synth";
    track.gain = 1.0;
    track.pan = 0.0;
    track.mute = false;
    track.solo = false;
    daw::core::Clip clip;
    clip.id = "c2";
    clip.startTick = 0;
    clip.lengthTicks = 960;
    clip.notes = {daw::core::Note{"n3", 60, 100, 0, 0, 480}};
    track.clips = {clip};
    project.tracks = {track};
    project.nextId = 4;
    return project;
}

// Valid project: tempo 500000/4-4 at tick 0; t1 "Piano" with clip c2 (start 0,
// length 480), notes n3 (60, tick 0) and n4 (64, tick 240), CC e5 (tick 0, number 7,
// value 100) and program-change e6 (tick 10, program 3); nextId 7.
daw::core::Project makeProject() {
    daw::core::Project project;
    project.tempoMap = {daw::core::TempoEvent{0, 500000}};
    project.timeSignatures = {daw::core::TimeSignatureEvent{0, 4, 4}};
    daw::core::Track track;
    track.id = "t1";
    track.name = "Piano";
    daw::core::Clip clip;
    clip.id = "c2";
    clip.startTick = 0;
    clip.lengthTicks = 480;
    clip.notes = {
        daw::core::Note{"n3", 60, 100, 0, 0, 240},
        daw::core::Note{"n4", 64, 90, 0, 240, 120},
    };
    clip.controlEvents = {
        daw::core::ControlEvent{"e5", 0, daw::core::ControlEventType::ControlChange, 0, 7, 100, 0},
        daw::core::ControlEvent{"e6", 10, daw::core::ControlEventType::ProgramChange, 0, 0, 0, 3},
    };
    track.clips = {clip};
    project.tracks = {track};
    project.nextId = 7;
    return project;
}

// Project file written from a v1 document: one track "Old" with one note at absolute
// tick 480, so migration yields clip c2 at startTick 480 and note n3 relative tick 0.
std::string v1ProjectText() {
    return R"({"format":"daw.project","version":1,"ppq":960,)"
           R"("tempoMap":[{"tick":0,"microsecondsPerQuarter":500000}],)"
           R"("timeSignatures":[{"tick":0,"numerator":4,"denominator":4}],)"
           R"("tracks":[{"name":"Old","notes":[)"
           R"({"pitch":60,"velocity":100,"channel":0,"startTick":480,"durationTicks":480})"
           R"(],"controlEvents":[]}]})";
}

const char* kMigrationNotice = "note: migrated project from version 1 to version 5\n";

std::filesystem::path birdMidiPath() {
    return std::filesystem::path(DAW_SOURCE_DIR) / "testdata" / "midi" /
           std::filesystem::path(std::u8string(u8"鸟之诗.mid"));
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
    // midi2json writes version 5.
    const std::string jsonText = readText(jsonPath);
    CHECK(jsonText.find("\"version\": 5,") != std::string::npos);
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
    CHECK(migratedRun.stderrText.find("note: migrated project from version 1 to version 5") != std::string::npos);
    CHECK(std::filesystem::exists(midiPath));
    // Save that migrated project and check it is written as v3.
    const daw::io::LoadResult migrated = daw::io::ProjectJson::loadFile(v1Path);
    CHECK(migrated.sourceVersion == 1);
    daw::io::ProjectJson::save(migrated.project, v2Path);
    const std::string v2Text = readText(v2Path);
    CHECK(v2Text.find("\"version\": 5,") != std::string::npos);
    CHECK(v2Text.find("\"startTick\": 480,") != std::string::npos);
    CHECK(v2Text.find("\"startTick\": 0,") != std::string::npos);

    const auto v2MidiPath = dir / "v2_back.mid";
    std::filesystem::remove(v2MidiPath);
    const CapturedRun v2Run = runCliCapturingStderr({"daw_cli", "json2midi", v2Path.string(), v2MidiPath.string()});
    CHECK(v2Run.exitCode == 0);
    CHECK(v2Run.stderrText.find("migrated") == std::string::npos);
}

TEST_CASE(cliEditAppliesCommandBatchAndPrintsSummary) {
    const auto dir = tempDir();
    const auto projectPath = dir / "edit_in.json";
    const auto commandsPath = dir / "commands.json";
    const auto outPath = dir / "edit_out.json";
    std::filesystem::remove(outPath);
    daw::io::ProjectJson::save(makeProject(), projectPath);
    writeText(commandsPath, R"({"schema":1,"baseVersion":0,"commands":[
        {"op":"add_track","args":{"name":"Lead","channel":2}},
        {"op":"add_clip","args":{"trackId":"t7","startTick":960,"lengthTicks":480}},
        {"op":"add_notes","args":{"clipId":"c8","notes":[
            {"pitch":72,"velocity":100,"startTick":0,"durationTicks":240},
            {"pitch":76,"velocity":80,"startTick":120,"durationTicks":120}]}}
    ]})");

    const CapturedOutput run = runCliCapturingBoth(
        {"daw_cli", "edit", projectPath.string(), commandsPath.string(), outPath.string()});
    CHECK(run.exitCode == 0);
    CHECK(run.stderrText.empty());
    CHECK(run.stdoutText == "tracks=2 notes=4 controlEvents=2 created=t7,c8,n9,n10\n");
    CHECK(std::filesystem::exists(outPath));

    const daw::core::Project saved = daw::io::ProjectJson::load(outPath);
    CHECK(saved.tracks.size() == 2U);
    CHECK(saved.tracks[1].id == "t7");
    CHECK(saved.tracks[1].name == "Lead");
    CHECK(saved.tracks[1].channel == 2);
    CHECK(saved.tracks[1].clips.size() == 1U);
    CHECK(saved.tracks[1].clips[0].id == "c8");
    CHECK(saved.tracks[1].clips[0].notes.size() == 2U);
    CHECK(saved.nextId == 11U);

    // A command file that creates nothing reports an empty created list.
    writeText(commandsPath, R"({"schema":1,"baseVersion":0,"commands":[
        {"op":"set_track_name","args":{"trackId":"t1","name":"Renamed"}}
    ]})");
    const CapturedOutput renamed = runCliCapturingBoth(
        {"daw_cli", "edit", projectPath.string(), commandsPath.string(), outPath.string()});
    CHECK(renamed.exitCode == 0);
    CHECK(renamed.stderrText.empty());
    CHECK(renamed.stdoutText == "tracks=1 notes=2 controlEvents=2 created=\n");
    CHECK(daw::io::ProjectJson::load(outPath).tracks[0].name == "Renamed");
}

TEST_CASE(cliEditRejectsInvalidCommandFilesWithoutWritingOutput) {
    const auto dir = tempDir();
    const auto projectPath = dir / "edit_bad_in.json";
    const auto commandsPath = dir / "bad_commands.json";
    const auto outPath = dir / "edit_bad_out.json";
    daw::io::ProjectJson::save(makeProject(), projectPath);

    struct Case {
        const char* label;
        const char* text;
    };
    const Case cases[] = {
        {"invalid json", R"({"schema":1,"baseVersion":0,"commands":[)"},
        {"unknown op", R"({"schema":1,"baseVersion":0,"commands":[{"op":"bogus","args":{}}]})"},
        {"missing args", R"({"schema":1,"baseVersion":0,"commands":[{"op":"add_track","args":{}}]})"},
        {"wrong type", R"({"schema":1,"baseVersion":0,"commands":[{"op":"set_track_mute","args":{"trackId":"t1","value":"yes"}}]})"},
        {"schema not 1", R"({"schema":2,"baseVersion":0,"commands":[]})"},
        {"baseVersion missing", R"({"schema":1,"commands":[]})"},
        {"baseVersion non-integer", R"({"schema":1,"baseVersion":1.5,"commands":[]})"},
        {"baseVersion negative", R"({"schema":1,"baseVersion":-1,"commands":[]})"},
        // Valid parse, but the batch targets version 1 while a fresh editor starts at 0.
        {"baseVersion mismatch", R"({"schema":1,"baseVersion":1,"commands":[{"op":"add_track","args":{"name":"X"}}]})"},
        // A failing second command rolls back the first one.
        {"mid-batch failure", R"({"schema":1,"baseVersion":0,"commands":[
            {"op":"add_track","args":{"name":"First"}},
            {"op":"set_track_gain","args":{"trackId":"t999","value":0.5}}]})"},
        // Invalid parameter value caught by core validation.
        {"invalid value", R"({"schema":1,"baseVersion":0,"commands":[
            {"op":"set_track_channel","args":{"trackId":"t1","channel":16}}]})"},
    };
    for (const Case& testCase : cases) {
        std::filesystem::remove(outPath);
        writeText(commandsPath, testCase.text);
        const CapturedOutput run = runCliCapturingBoth(
            {"daw_cli", "edit", projectPath.string(), commandsPath.string(), outPath.string()});
        if (run.exitCode == 0) {
            throw Failure(std::string("expected failure for: ") + testCase.label);
        }
        CHECK(run.stdoutText.empty());
        CHECK(run.stderrText.rfind("error: ", 0) == 0);
        CHECK(!std::filesystem::exists(outPath));
        CHECK(readText(projectPath) == daw::io::ProjectJson::serialize(makeProject()));
    }

    // An existing output file is left untouched when the edit fails.
    const std::string previousOut = "previous content";
    writeText(outPath, previousOut);
    writeText(commandsPath, R"({"schema":1,"baseVersion":1,"commands":[]})");
    const CapturedOutput kept = runCliCapturingBoth(
        {"daw_cli", "edit", projectPath.string(), commandsPath.string(), outPath.string()});
    CHECK(kept.exitCode != 0);
    CHECK(readText(outPath) == previousOut);
}

TEST_CASE(cliShowPrintsExactSummaryLine) {
    const auto dir = tempDir();
    const auto projectPath = dir / "show.json";
    daw::io::ProjectJson::save(makeProject(), projectPath);
    const CapturedOutput run = runCliCapturingBoth({"daw_cli", "show", projectPath.string()});
    CHECK(run.exitCode == 0);
    CHECK(run.stderrText.empty());
    CHECK(run.stdoutText == "ppq=960 tracks=1 clips=1 notes=2 controlEvents=2\n");

    // ProjectJson validates that tempo and time signature exist, so the no-track case
    // still carries the required timeline entries.
    daw::core::Project empty;
    empty.tempoMap = {daw::core::TempoEvent{0, 500000}};
    empty.timeSignatures = {daw::core::TimeSignatureEvent{0, 4, 4}};
    daw::io::ProjectJson::save(empty, projectPath);
    const CapturedOutput emptyRun = runCliCapturingBoth({"daw_cli", "show", projectPath.string()});
    CHECK(emptyRun.exitCode == 0);
    CHECK(emptyRun.stdoutText == "ppq=960 tracks=0 clips=0 notes=0 controlEvents=0\n");
}

TEST_CASE(cliNotesPrintsCanonicalJsonArray) {
    const auto dir = tempDir();
    const auto projectPath = dir / "notes.json";
    daw::io::ProjectJson::save(makeProject(), projectPath);
    const CapturedOutput run = runCliCapturingBoth({"daw_cli", "notes", projectPath.string(), "c2"});
    CHECK(run.exitCode == 0);
    CHECK(run.stderrText.empty());
    CHECK(run.stdoutText ==
          "[{\"id\":\"n3\",\"pitch\":60,\"velocity\":100,\"channel\":0,\"startTick\":0,\"durationTicks\":240},"
          "{\"id\":\"n4\",\"pitch\":64,\"velocity\":90,\"channel\":0,\"startTick\":240,\"durationTicks\":120}]\n");

    // Existing clip without notes is an empty array, not an error.
    daw::core::Project project = makeProject();
    project.tracks[0].clips[0].notes.clear();
    daw::io::ProjectJson::save(project, projectPath);
    const CapturedOutput emptyRun = runCliCapturingBoth({"daw_cli", "notes", projectPath.string(), "c2"});
    CHECK(emptyRun.exitCode == 0);
    CHECK(emptyRun.stdoutText == "[]\n");
}

TEST_CASE(cliControlsPrintsCanonicalJsonArray) {
    const auto dir = tempDir();
    const auto projectPath = dir / "controls.json";
    daw::io::ProjectJson::save(makeProject(), projectPath);
    const CapturedOutput run = runCliCapturingBoth({"daw_cli", "controls", projectPath.string(), "c2"});
    CHECK(run.exitCode == 0);
    CHECK(run.stderrText.empty());
    CHECK(run.stdoutText ==
          "[{\"id\":\"e5\",\"tick\":0,\"type\":\"control_change\",\"channel\":0,\"number\":7,\"value\":100},"
          "{\"id\":\"e6\",\"tick\":10,\"type\":\"program_change\",\"channel\":0,\"program\":3}]\n");
}

TEST_CASE(cliQueryCommandsRejectUnknownClipId) {
    const auto dir = tempDir();
    const auto projectPath = dir / "unknown_clip.json";
    daw::io::ProjectJson::save(makeProject(), projectPath);
    for (const char* command : {"notes", "controls"}) {
        const CapturedOutput run =
            runCliCapturingBoth({"daw_cli", command, projectPath.string(), "c999"});
        CHECK(run.exitCode != 0);
        CHECK(run.stdoutText.empty());
        CHECK(run.stderrText == "error: clip 'c999' does not exist\n");
    }
}

TEST_CASE(cliQueryAndEditPrintMigrationNoticeForV1) {
    const auto dir = tempDir();
    const auto v1Path = dir / "v1_for_query.json";
    const auto commandsPath = dir / "v1_commands.json";
    const auto outPath = dir / "v1_edited.json";
    std::filesystem::remove(outPath);
    writeText(v1Path, v1ProjectText());
    writeText(commandsPath, R"({"schema":1,"baseVersion":0,"commands":[
        {"op":"set_track_name","args":{"trackId":"t1","name":"New"}}]})");

    const CapturedOutput show = runCliCapturingBoth({"daw_cli", "show", v1Path.string()});
    CHECK(show.exitCode == 0);
    CHECK(show.stderrText == kMigrationNotice);
    CHECK(show.stdoutText == "ppq=960 tracks=1 clips=1 notes=1 controlEvents=0\n");

    const CapturedOutput notes = runCliCapturingBoth({"daw_cli", "notes", v1Path.string(), "c2"});
    CHECK(notes.exitCode == 0);
    CHECK(notes.stderrText == kMigrationNotice);
    CHECK(notes.stdoutText ==
          "[{\"id\":\"n3\",\"pitch\":60,\"velocity\":100,\"channel\":0,\"startTick\":0,\"durationTicks\":480}]\n");

    const CapturedOutput controls =
        runCliCapturingBoth({"daw_cli", "controls", v1Path.string(), "c2"});
    CHECK(controls.exitCode == 0);
    CHECK(controls.stderrText == kMigrationNotice);
    CHECK(controls.stdoutText == "[]\n");

    const CapturedOutput edit = runCliCapturingBoth(
        {"daw_cli", "edit", v1Path.string(), commandsPath.string(), outPath.string()});
    CHECK(edit.exitCode == 0);
    CHECK(edit.stderrText == kMigrationNotice);
    CHECK(edit.stdoutText == "tracks=1 notes=1 controlEvents=0 created=\n");
    const std::string saved = readText(outPath);
    CHECK(saved.find("\"version\": 5,") != std::string::npos);
    CHECK(saved.find("\"name\": \"New\"") != std::string::npos);

    // The saved v3 file no longer triggers the notice.
    const CapturedOutput again = runCliCapturingBoth({"daw_cli", "show", outPath.string()});
    CHECK(again.exitCode == 0);
    CHECK(again.stderrText.empty());
}

TEST_CASE(cliV1MigrationExportReimportKeepsV2Text) {
    const auto dir = tempDir();
    const auto v1Path = dir / "v1_roundtrip.json";
    const auto v2Path = dir / "v1_roundtrip_v2.json";
    const auto commandsPath = dir / "v1_roundtrip_commands.json";
    const auto midiPath = dir / "v1_roundtrip.mid";
    const auto v2AgainPath = dir / "v1_roundtrip_v2_again.json";
    writeText(v1Path, v1ProjectText());
    // An empty command batch makes `edit` persist the migrated v2 document.
    writeText(commandsPath, R"({"schema":1,"baseVersion":0,"commands":[]})");
    const CapturedOutput migrated = runCliCapturingBoth(
        {"daw_cli", "edit", v1Path.string(), commandsPath.string(), v2Path.string()});
    CHECK(migrated.exitCode == 0);
    CHECK(migrated.stderrText == kMigrationNotice);
    CHECK(migrated.stdoutText == "tracks=1 notes=1 controlEvents=0 created=\n");

    CHECK(runCli({"daw_cli", "json2midi", v2Path.string(), midiPath.string()}) == 0);
    CHECK(runCli({"daw_cli", "midi2json", midiPath.string(), v2AgainPath.string()}) == 0);
    CHECK(readText(v2Path) == readText(v2AgainPath));
}

TEST_CASE(cliReportsV2MigrationNoticeAndSavesV3) {
    const auto dir = tempDir();
    const auto v2Path = dir / "v2_input.json";
    const auto commandsPath = dir / "v2_empty_commands.json";
    const auto outPath = dir / "v2_migrated.json";
    std::filesystem::remove(outPath);
    writeText(v2Path,
              R"({"format":"daw.project","version":2,"ppq":960,"nextId":1,)"
              R"("tempoMap":[{"tick":0,"microsecondsPerQuarter":500000}],)"
              R"("timeSignatures":[{"tick":0,"numerator":4,"denominator":4}],)"
              R"("tracks":[]})");
    const std::string v2Notice = "note: migrated project from version 2 to version 5\n";

    const CapturedOutput show = runCliCapturingBoth({"daw_cli", "show", v2Path.string()});
    CHECK(show.exitCode == 0);
    CHECK(show.stderrText == v2Notice);
    CHECK(show.stdoutText == "ppq=960 tracks=0 clips=0 notes=0 controlEvents=0\n");

    writeText(commandsPath, R"({"schema":1,"baseVersion":0,"commands":[]})");
    const CapturedOutput edit = runCliCapturingBoth(
        {"daw_cli", "edit", v2Path.string(), commandsPath.string(), outPath.string()});
    CHECK(edit.exitCode == 0);
    CHECK(edit.stderrText == v2Notice);
    const std::string saved = readText(outPath);
    CHECK(saved.find("\"version\": 5,") != std::string::npos);
    CHECK(saved.find("\"markers\": [\n  ],\n") != std::string::npos);

    // The saved v3 file no longer triggers the notice.
    const CapturedOutput again = runCliCapturingBoth({"daw_cli", "show", outPath.string()});
    CHECK(again.exitCode == 0);
    CHECK(again.stderrText.empty());
    CHECK(again.stdoutText == show.stdoutText);
}

TEST_CASE(cliBirdMidiRoundTripIsTextuallyStable) {
    const auto dir = tempDir();
    const auto firstJson = dir / "bird_1.json";
    const auto midi = dir / "bird.mid";
    const auto secondJson = dir / "bird_2.json";
    std::filesystem::remove(firstJson);
    std::filesystem::remove(midi);
    std::filesystem::remove(secondJson);

    const CapturedOutput first = runCliCapturingBoth(
        {"daw_cli", "midi2json", birdMidiPath().string(), firstJson.string()});
    CHECK(first.exitCode == 0);
    CHECK(std::filesystem::exists(firstJson));
    const CapturedOutput back = runCliCapturingBoth(
        {"daw_cli", "json2midi", firstJson.string(), midi.string()});
    CHECK(back.exitCode == 0);
    const CapturedOutput second = runCliCapturingBoth(
        {"daw_cli", "midi2json", midi.string(), secondJson.string()});
    CHECK(second.exitCode == 0);
    const std::string firstText = readText(firstJson);
    CHECK(firstText.find("\"version\": 5,") != std::string::npos);
    CHECK(firstText == readText(secondJson));
}

TEST_CASE(cliRenderWritesWavAndPrintsSummary) {
    const auto dir = tempDir();
    const auto projectPath = dir / "render_example.json";
    const auto wavPath = dir / "render_example.wav";
    std::filesystem::remove(wavPath);
    std::filesystem::remove(std::filesystem::path(wavPath.string() + ".tmp"));
    daw::io::ProjectJson::save(makeRenderExampleProject(), projectPath);

    const CapturedOutput run =
        runCliCapturingBoth({"daw_cli", "render", projectPath.string(), wavPath.string()});
    CHECK(run.exitCode == 0);
    CHECK(run.stderrText.empty());
    CHECK(run.stdoutText ==
          "rendered: sampleRate=48000 channels=2 frames=14400 duration=0.300s\n");
    CHECK(std::filesystem::exists(wavPath));
    CHECK(!std::filesystem::exists(std::filesystem::path(wavPath.string() + ".tmp")));

    // docs/data-models.md 9.6: 57600 data bytes + 44 header = 57644, RIFF chunk size 57636.
    checkWavHeader(wavPath, 14400);
    const std::vector<std::uint8_t> bytes = readBytes(wavPath);
    CHECK(bytes.size() == 57644U);
    CHECK(leU32At(bytes, 4) == 57636U);
    // PCM: 16-bit, 2 channels, byteRate 48000 * 4, blockAlign 4, at offsets 20..35.
    CHECK(leU32At(bytes, 20) == 0x20001U);  // audioFormat 1 (low) + channels 2 (high)
    CHECK(leU32At(bytes, 32) == 0x100004U);  // blockAlign 4 (low) + bits 16 (high)
    CHECK(leU32At(bytes, 28) == 192000U);
    // Sample 0 starts at phase 0 with envelope 0, so both channels begin at 0.
    CHECK(bytes[44] == 0U);
    CHECK(bytes[45] == 0U);
    CHECK(bytes[46] == 0U);
    CHECK(bytes[47] == 0U);
}

TEST_CASE(cliRenderIsByteDeterministic) {
    const auto dir = tempDir();
    const auto projectPath = dir / "render_deterministic.json";
    const auto firstPath = dir / "render_deterministic_1.wav";
    const auto secondPath = dir / "render_deterministic_2.wav";
    std::filesystem::remove(firstPath);
    std::filesystem::remove(secondPath);
    daw::io::ProjectJson::save(makeProject(), projectPath);

    const CapturedOutput first =
        runCliCapturingBoth({"daw_cli", "render", projectPath.string(), firstPath.string()});
    CHECK(first.exitCode == 0);
    CHECK(first.stderrText.empty());
    const CapturedOutput second =
        runCliCapturingBoth({"daw_cli", "render", projectPath.string(), secondPath.string()});
    CHECK(second.exitCode == 0);
    CHECK(second.stderrText.empty());
    CHECK(first.stdoutText == second.stdoutText);
    // Notes end at tick 360 (0.1875 s = 9000 frames) plus 2400 release frames.
    // 11400 / 48000 = 0.2375, which is stored slightly below 0.2375 as a double, so
    // fixed(3) prints 0.237.
    CHECK(first.stdoutText ==
          "rendered: sampleRate=48000 channels=2 frames=11400 duration=0.237s\n");
    checkWavHeader(firstPath, 11400);
    CHECK(readBytes(firstPath) == readBytes(secondPath));
}

TEST_CASE(cliRenderEmptyProjectWritesHeaderOnlyWav) {
    const auto dir = tempDir();
    const auto projectPath = dir / "render_empty.json";
    const auto wavPath = dir / "render_empty.wav";
    std::filesystem::remove(wavPath);
    daw::core::Project empty;
    empty.tempoMap = {daw::core::TempoEvent{0, 500000}};
    empty.timeSignatures = {daw::core::TimeSignatureEvent{0, 4, 4}};
    daw::io::ProjectJson::save(empty, projectPath);

    const CapturedOutput run =
        runCliCapturingBoth({"daw_cli", "render", projectPath.string(), wavPath.string()});
    CHECK(run.exitCode == 0);
    CHECK(run.stderrText.empty());
    CHECK(run.stdoutText ==
          "rendered: sampleRate=48000 channels=2 frames=0 duration=0.000s\n");
    const std::vector<std::uint8_t> bytes = readBytes(wavPath);
    CHECK(bytes.size() == 44U);
    CHECK(asciiAt(bytes, 0, 4) == "RIFF");
    CHECK(leU32At(bytes, 4) == 36U);
    CHECK(asciiAt(bytes, 8, 4) == "WAVE");
    CHECK(leU32At(bytes, 40) == 0U);
}

TEST_CASE(cliRenderMigratesV1Input) {
    const auto dir = tempDir();
    const auto v1Path = dir / "render_v1.json";
    const auto wavPath = dir / "render_v1.wav";
    std::filesystem::remove(wavPath);
    writeText(v1Path, v1ProjectText());

    const CapturedOutput run =
        runCliCapturingBoth({"daw_cli", "render", v1Path.string(), wavPath.string()});
    CHECK(run.exitCode == 0);
    CHECK(run.stderrText == kMigrationNotice);
    // The migrated note spans ticks 480..960: 24000 frames + 2400 release frames.
    CHECK(run.stdoutText ==
          "rendered: sampleRate=48000 channels=2 frames=26400 duration=0.550s\n");
    checkWavHeader(wavPath, 26400);
}

TEST_CASE(cliRenderRejectsInvalidProjectsWithoutWritingOutput) {
    const auto dir = tempDir();
    const auto goodPath = dir / "render_good.json";
    const auto outPath = dir / "render_bad_out.wav";
    daw::io::ProjectJson::save(makeRenderExampleProject(), goodPath);

    struct Case {
        const char* label;
        std::filesystem::path input;
    };

    // Valid core project but the instrument is not in the built-in synth table.
    const auto unknownInstrumentPath = dir / "render_unknown_instrument.json";
    {
        daw::core::Project project = makeRenderExampleProject();
        project.tracks[0].instrument = daw::core::Instrument{"missing.synth", "default"};
        daw::io::ProjectJson::save(project, unknownInstrumentPath);
    }
    const auto invalidJsonPath = dir / "render_invalid_json.json";
    writeText(invalidJsonPath, "{ not valid json");
    const auto unknownVersionPath = dir / "render_unknown_version.json";
    writeText(unknownVersionPath,
              R"({"format":"daw.project","version":9,"ppq":960,"nextId":1,)"
              R"("tempoMap":[{"tick":0,"microsecondsPerQuarter":500000}],)"
              R"("timeSignatures":[{"tick":0,"numerator":4,"denominator":4}],)"
              R"("tracks":[]})");
    const auto invalidProjectPath = dir / "render_invalid_project.json";
    writeText(invalidProjectPath,
              R"({"format":"daw.project","version":2,"ppq":960,"tracks":[]})");
    const auto missingPath = dir / "render_missing_input.json";
    std::filesystem::remove(missingPath);

    const Case cases[] = {
        {"unknown instrument", unknownInstrumentPath},
        {"invalid json", invalidJsonPath},
        {"unknown version", unknownVersionPath},
        {"invalid project", invalidProjectPath},
        {"missing input", missingPath},
    };
    for (const Case& testCase : cases) {
        std::filesystem::remove(outPath);
        const CapturedOutput run =
            runCliCapturingBoth({"daw_cli", "render", testCase.input.string(), outPath.string()});
        if (run.exitCode != 1) {
            throw Failure(std::string("expected exit code 1 for: ") + testCase.label);
        }
        CHECK(run.stdoutText.empty());
        CHECK(run.stderrText.rfind("error: ", 0) == 0);
        CHECK(!std::filesystem::exists(outPath));
    }

    // Unknown instrument reports the snapshot error message.
    const CapturedOutput instrumentRun = runCliCapturingBoth(
        {"daw_cli", "render", unknownInstrumentPath.string(), outPath.string()});
    CHECK(instrumentRun.stderrText.find("unknown instrument") != std::string::npos);

    // Unwritable output path: the parent directory does not exist.
    const auto unwritablePath = dir / "render_no_such_dir" / "out.wav";
    const CapturedOutput unwritable =
        runCliCapturingBoth({"daw_cli", "render", goodPath.string(), unwritablePath.string()});
    CHECK(unwritable.exitCode == 1);
    CHECK(unwritable.stdoutText.empty());
    CHECK(unwritable.stderrText.rfind("error: ", 0) == 0);
    CHECK(!std::filesystem::exists(unwritablePath));
    CHECK(!std::filesystem::exists(dir / "render_no_such_dir"));
}

TEST_CASE(cliRenderUsageErrorsExitWithCodeTwo) {
    const CapturedRun noArgs = runCliCapturingStderr({"daw_cli", "render"});
    CHECK(noArgs.exitCode == 2);
    CHECK(noArgs.stderrText.find("daw_cli render <project.json> <out.wav>") != std::string::npos);

    const CapturedRun oneArg = runCliCapturingStderr({"daw_cli", "render", "only_one"});
    CHECK(oneArg.exitCode == 2);

    const CapturedRun tooMany =
        runCliCapturingStderr({"daw_cli", "render", "a.json", "b.wav", "extra"});
    CHECK(tooMany.exitCode == 2);

    const CapturedRun unknown = runCliCapturingStderr({"daw_cli", "bogus", "a", "b"});
    CHECK(unknown.exitCode == 2);
    CHECK(unknown.stderrText.rfind("unknown command: bogus", 0) == 0);
}

TEST_CASE(cliPlayUsageErrorsExitWithCodeTwo) {
    const auto dir = tempDir();
    const auto goodPath = dir / "play_usage_good.json";
    daw::io::ProjectJson::save(makeRenderExampleProject(), goodPath);
    const std::string project = goodPath.string();

    // Every rejected form must fail on argument parsing before any project is loaded,
    // so a bogus project path would not change the exit code.
    const std::vector<std::vector<std::string>> badArgs = {
        {"daw_cli", "play"},
        {"daw_cli", "play", "p", "--seconds"},
        {"daw_cli", "play", "p", "--seconds", "1", "extra"},
        {"daw_cli", "play", "p", "--seconds", "1", "--seconds", "2"},
        {"daw_cli", "play", "p", "--x", "1"},
        {"daw_cli", "play", project, "--seconds", "abc"},
        {"daw_cli", "play", project, "--seconds", "-1"},
        {"daw_cli", "play", project, "--seconds", "0"},
        {"daw_cli", "play", project, "--seconds", "1e999"},
        {"daw_cli", "play", project, "--seconds", "1e-400"},
        {"daw_cli", "play", project, "--seconds", "inf"},
        {"daw_cli", "play", project, "--seconds", "nan"},
        {"daw_cli", "play", project, "--seconds", "1s"},
        {"daw_cli", "play", project, "--seconds", ""},
        {"daw_cli", "play", "p", "--seconds", "-0"},
    };
    for (const auto& args : badArgs) {
        const CapturedRun run = runCliCapturingStderr(args);
        CHECK(run.exitCode == 2);
        CHECK(run.stderrText.find("daw_cli play <project.json> [--seconds N]") !=
              std::string::npos);
    }

    const CapturedRun unknown = runCliCapturingStderr({"daw_cli", "bogus", "a", "b"});
    CHECK(unknown.exitCode == 2);
    CHECK(unknown.stderrText.rfind("unknown command: bogus", 0) == 0);
}

TEST_CASE(cliPlayRejectsInvalidProjectsBeforeOpeningADevice) {
    const auto dir = tempDir();

    // Valid core project but the instrument is not in the built-in synth table: fails in
    // buildRenderSnapshot, before any audio device exists on either platform.
    const auto unknownInstrumentPath = dir / "play_unknown_instrument.json";
    {
        daw::core::Project project = makeRenderExampleProject();
        project.tracks[0].instrument = daw::core::Instrument{"missing.synth", "default"};
        daw::io::ProjectJson::save(project, unknownInstrumentPath);
    }
    const auto invalidJsonPath = dir / "play_invalid_json.json";
    writeText(invalidJsonPath, "{ not valid json");
    const auto invalidProjectPath = dir / "play_invalid_project.json";
    writeText(invalidProjectPath,
              R"({"format":"daw.project","version":2,"ppq":960,"tracks":[]})");
    const auto missingPath = dir / "play_missing_input.json";
    std::filesystem::remove(missingPath);

    struct Case {
        const char* label;
        std::filesystem::path input;
    };
    const Case cases[] = {
        {"unknown instrument", unknownInstrumentPath},
        {"invalid json", invalidJsonPath},
        {"invalid project", invalidProjectPath},
        {"missing input", missingPath},
    };
    for (const Case& testCase : cases) {
        const CapturedOutput run =
            runCliCapturingBoth({"daw_cli", "play", testCase.input.string()});
        if (run.exitCode != 1) {
            throw Failure(std::string("expected exit code 1 for: ") + testCase.label);
        }
        CHECK(run.stdoutText.empty());
        CHECK(run.stderrText.rfind("error: ", 0) == 0);
    }
    const CapturedOutput instrumentRun =
        runCliCapturingBoth({"daw_cli", "play", unknownInstrumentPath.string(), "--seconds", "1"});
    CHECK(instrumentRun.exitCode == 1);
    CHECK(instrumentRun.stdoutText.empty());
    CHECK(instrumentRun.stderrText.find("unknown instrument") != std::string::npos);
}

#ifndef _WIN32
TEST_CASE(cliPlayReportsUnavailableAudioDevice) {
    const auto dir = tempDir();
    const auto projectPath = dir / "play_no_device.json";
    daw::io::ProjectJson::save(makeRenderExampleProject(), projectPath);

    // Non-Windows has no audio backend: createDefaultAudioDevice throws after the
    // snapshot is built, and the CLI reports it as a runtime error.
    const CapturedOutput run =
        runCliCapturingBoth({"daw_cli", "play", projectPath.string()});
    CHECK(run.exitCode == 1);
    CHECK(run.stdoutText.empty());
    CHECK(run.stderrText.rfind("error: ", 0) == 0);
    CHECK(run.stderrText.find("no audio backend") != std::string::npos);
}
#endif

namespace {

// Valid v2 project with two tracks for query/automation CLI tests:
//   t1 "Piano" (channel 0): clip c2 (start 0, length 480) with notes n3, n4 and events
//       e5, e6; automation a7 "gain" (points 0 and 240), a8 "pan" (point 0).
//   t9 "Bass" (channel 2, gain 0.8, pan -0.25, preset bass): clip c10 (start 960,
//       length 240) with note n11; no control events, no automation.
// nextId is 12.
daw::core::Project makeQueryProject() {
    daw::core::Project project = makeProject();
    project.tracks[0].automation = {
        daw::core::AutomationLane{"a7", "gain", {{0, 1.0}, {240, 0.5}}},
        daw::core::AutomationLane{"a8", "pan", {{0, -0.5}}},
    };
    daw::core::Track bass;
    bass.id = "t9";
    bass.name = "Bass";
    bass.channel = 2;
    bass.gain = 0.8;
    bass.pan = -0.25;
    bass.instrument = daw::core::Instrument{"builtin.synth", "bass"};
    daw::core::Clip clip;
    clip.id = "c10";
    clip.startTick = 960;
    clip.lengthTicks = 240;
    clip.notes = {daw::core::Note{"n11", 48, 100, 2, 0, 120}};
    bass.clips = {clip};
    project.tracks.push_back(bass);
    project.nextId = 12;
    return project;
}

const std::string kQueryTimelineJson =
    R"({"tempoMap":[{"tick":0,"microsecondsPerQuarter":500000}],)"
    R"("timeSignatures":[{"tick":0,"numerator":4,"denominator":4}],"keySignatures":[]})";

const std::string kQueryAutomationJson =
    R"([{"id":"a7","parameter":"gain","points":[{"tick":0,"value":1.0},{"tick":240,"value":0.5}]},)"
    R"({"id":"a8","parameter":"pan","points":[{"tick":0,"value":-0.5}]}])";

const std::string kQueryClipC2Json =
    R"({"id":"c2","startTick":0,"lengthTicks":480,"notes":[)"
    R"({"id":"n3","pitch":60,"velocity":100,"channel":0,"startTick":0,"durationTicks":240},)"
    R"({"id":"n4","pitch":64,"velocity":90,"channel":0,"startTick":240,"durationTicks":120}],)"
    R"("controlEvents":[)"
    R"({"id":"e5","tick":0,"type":"control_change","channel":0,"number":7,"value":100},)"
    R"({"id":"e6","tick":10,"type":"program_change","channel":0,"program":3}])"
    R"(,"kind":"midi","sourceId":"","sourceOffsetTicks":0,"gain":1.0,"fadeInTicks":0,"fadeOutTicks":0,"loopEnabled":false,"loopTicks":0})";

const std::string kQueryTrackT1Json =
    R"({"id":"t1","name":"Piano","channel":0,"gain":1.0,"pan":0.0,"mute":false,"solo":false,)"
    R"("route":"master","instrument":{"id":"builtin.synth","preset":"default"},"effects":[],"clips":[)" +
    kQueryClipC2Json + R"(],"automation":)" + kQueryAutomationJson + "}";

const std::string kQueryClipC10Json =
    R"({"id":"c10","startTick":960,"lengthTicks":240,"notes":[)"
    R"({"id":"n11","pitch":48,"velocity":100,"channel":2,"startTick":0,"durationTicks":120}],)"
    R"("controlEvents":[])"
    R"(,"kind":"midi","sourceId":"","sourceOffsetTicks":0,"gain":1.0,"fadeInTicks":0,"fadeOutTicks":0,"loopEnabled":false,"loopTicks":0})";

const std::string kQueryTrackT9Json =
    R"({"id":"t9","name":"Bass","channel":2,"gain":0.8,"pan":-0.25,"mute":false,"solo":false,)"
    R"("route":"master","instrument":{"id":"builtin.synth","preset":"bass"},"effects":[],"clips":[)" +
    kQueryClipC10Json + R"(],"automation":[]})";

std::string allEightQueryText() {
    return R"({"schema":1,"queries":[)"
           R"({"op":"get_project_summary"},)"
           R"({"op":"list_tracks"},)"
           R"({"op":"get_track","args":{"trackId":"t1"}},)"
           R"({"op":"get_clip","args":{"clipId":"c2"}},)"
           R"({"op":"get_clip_notes","args":{"clipId":"c2"}},)"
           R"({"op":"get_clip_control_events","args":{"clipId":"c2"}},)"
           R"({"op":"get_track_automation","args":{"trackId":"t1"}},)"
           R"({"op":"get_timeline"}]})";
}

// Expected stdout of allEightQueryText() against makeQueryProject(), one JSON line.
const std::string kAllEightQueryOutput =
    R"([{"ppq":960,"tracks":2,"clips":2,"notes":3,"controlEvents":2},[)" +
    kQueryTrackT1Json + "," + kQueryTrackT9Json + "]," + kQueryTrackT1Json + "," +
    kQueryClipC2Json + "," +
    R"([{"id":"n3","pitch":60,"velocity":100,"channel":0,"startTick":0,"durationTicks":240},)"
    R"({"id":"n4","pitch":64,"velocity":90,"channel":0,"startTick":240,"durationTicks":120}],)" +
    R"([{"id":"e5","tick":0,"type":"control_change","channel":0,"number":7,"value":100},)"
    R"({"id":"e6","tick":10,"type":"program_change","channel":0,"program":3}],)" +
    kQueryAutomationJson + "," + kQueryTimelineJson + "]\n";

}  // namespace

TEST_CASE(cliQueryRunsAllEightOpsAndPrintsExactResultArray) {
    const auto dir = tempDir();
    const auto projectPath = dir / "query_project.json";
    const auto queryPath = dir / "query_all_eight.json";
    daw::io::ProjectJson::save(makeQueryProject(), projectPath);
    const std::string projectBefore = readText(projectPath);
    writeText(queryPath, allEightQueryText());

    const CapturedOutput run =
        runCliCapturingBoth({"daw_cli", "query", projectPath.string(), queryPath.string()});
    CHECK(run.exitCode == 0);
    CHECK(run.stderrText.empty());
    CHECK(run.stdoutText == kAllEightQueryOutput);
    CHECK(readText(projectPath) == projectBefore);

    // Empty queries -> [] on one line. Omitting args is equivalent to {}.
    writeText(queryPath, R"({"schema":1,"queries":[]})");
    const CapturedOutput empty =
        runCliCapturingBoth({"daw_cli", "query", projectPath.string(), queryPath.string()});
    CHECK(empty.exitCode == 0);
    CHECK(empty.stderrText.empty());
    CHECK(empty.stdoutText == "[]\n");
}

TEST_CASE(cliQueryRejectsInvalidQueryFilesAndMissingFile) {
    const auto dir = tempDir();
    const auto projectPath = dir / "query_bad_project.json";
    const auto queryPath = dir / "query_bad.json";
    daw::io::ProjectJson::save(makeQueryProject(), projectPath);

    struct Case {
        const char* label;
        const char* text;
        const char* expectedStderr;
        const char* stderrPrefix;
    };
    const Case cases[] = {
        {"unknown op", R"({"schema":1,"queries":[{"op":"bogus"}]})", nullptr,
         "error: Query JSON: "},
        {"unknown op message", R"({"schema":1,"queries":[{"op":"bogus"}]})",
         "error: Query JSON: queries[0].op is an unknown query op: bogus\n", nullptr},
        {"unknown clipId", R"({"schema":1,"queries":[{"op":"get_clip_notes","args":{"clipId":"c999"}}]})",
         "error: Query JSON: clip 'c999' does not exist\n", nullptr},
        // A valid query before the failing one must not produce partial stdout.
        {"unknown clipId after valid query",
         R"({"schema":1,"queries":[{"op":"get_project_summary"},{"op":"get_clip","args":{"clipId":"c999"}}]})",
         "error: Query JSON: clip 'c999' does not exist\n", nullptr},
        {"unknown trackId", R"({"schema":1,"queries":[{"op":"get_track_automation","args":{"trackId":"t999"}}]})",
         "error: Query JSON: track 't999' does not exist\n", nullptr},
        {"schema unsupported", R"({"schema":2,"queries":[]})",
         "error: Query JSON: unsupported schema 2\n", nullptr},
        {"schema non-integer", R"({"schema":1.0,"queries":[]})",
         "error: Query JSON: schema must be the integer 1\n", nullptr},
        {"schema missing", R"({"queries":[]})",
         "error: Query JSON: schema is required\n", nullptr},
        {"invalid json", R"({ not valid json)", nullptr,
         "error: Query JSON: invalid JSON: "},
    };
    for (const Case& testCase : cases) {
        writeText(queryPath, testCase.text);
        const CapturedOutput run =
            runCliCapturingBoth({"daw_cli", "query", projectPath.string(), queryPath.string()});
        if (run.exitCode != 1) {
            throw Failure(std::string("expected exit code 1 for: ") + testCase.label);
        }
        CHECK(run.stdoutText.empty());
        CHECK(run.stderrText.rfind("error: ", 0) == 0);
        if (testCase.expectedStderr != nullptr) {
            CHECK(run.stderrText == testCase.expectedStderr);
        }
        if (testCase.stderrPrefix != nullptr) {
            CHECK(run.stderrText.rfind(testCase.stderrPrefix, 0) == 0);
        }
    }

    // A missing query file reports the CLI-owned path message without a JSON prefix.
    const auto missingPath = (dir / "query_missing.json").string();
    std::filesystem::remove(missingPath);
    const CapturedOutput missing =
        runCliCapturingBoth({"daw_cli", "query", projectPath.string(), missingPath});
    CHECK(missing.exitCode == 1);
    CHECK(missing.stdoutText.empty());
    CHECK(missing.stderrText == "error: cannot open file: " + missingPath + "\n");
}

TEST_CASE(cliQueryUsageErrorsExitWithCodeTwo) {
    const std::vector<std::vector<std::string>> badArgs = {
        {"daw_cli", "query"},
        {"daw_cli", "query", "only_project.json"},
        {"daw_cli", "query", "project.json", "query.json", "extra"},
    };
    for (const auto& args : badArgs) {
        const CapturedOutput run = runCliCapturingBoth(args);
        CHECK(run.exitCode == 2);
        CHECK(run.stdoutText.empty());
        CHECK(run.stderrText.find("  daw_cli query <project.json> <query.json>\n") !=
              std::string::npos);
    }
}

TEST_CASE(cliAutomationPrintsLaneArrayForTrack) {
    const auto dir = tempDir();
    const auto projectPath = dir / "automation_project.json";
    daw::io::ProjectJson::save(makeQueryProject(), projectPath);
    const std::string projectBefore = readText(projectPath);

    const CapturedOutput lanes =
        runCliCapturingBoth({"daw_cli", "automation", projectPath.string(), "t1"});
    CHECK(lanes.exitCode == 0);
    CHECK(lanes.stderrText.empty());
    CHECK(lanes.stdoutText == kQueryAutomationJson + "\n");

    // Track without automation lanes is an empty array, not an error.
    const CapturedOutput none =
        runCliCapturingBoth({"daw_cli", "automation", projectPath.string(), "t9"});
    CHECK(none.exitCode == 0);
    CHECK(none.stderrText.empty());
    CHECK(none.stdoutText == "[]\n");
    CHECK(readText(projectPath) == projectBefore);
}

TEST_CASE(cliAutomationRejectsUnknownTrackId) {
    const auto dir = tempDir();
    const auto projectPath = dir / "automation_unknown_project.json";
    daw::io::ProjectJson::save(makeQueryProject(), projectPath);

    const CapturedOutput run =
        runCliCapturingBoth({"daw_cli", "automation", projectPath.string(), "t999"});
    CHECK(run.exitCode == 1);
    CHECK(run.stdoutText.empty());
    CHECK(run.stderrText == "error: track 't999' does not exist\n");
}

TEST_CASE(cliAutomationUsageErrorsExitWithCodeTwo) {
    const std::vector<std::vector<std::string>> badArgs = {
        {"daw_cli", "automation"},
        {"daw_cli", "automation", "only_project.json"},
        {"daw_cli", "automation", "project.json", "t1", "extra"},
    };
    for (const auto& args : badArgs) {
        const CapturedOutput run = runCliCapturingBoth(args);
        CHECK(run.exitCode == 2);
        CHECK(run.stdoutText.empty());
        CHECK(run.stderrText.find("  daw_cli automation <project.json> <trackId>\n") !=
              std::string::npos);
    }
}

TEST_CASE(cliUsageListsQueryAndAutomationLines) {
    const CapturedRun run = runCliCapturingStderr({"daw_cli"});
    CHECK(run.exitCode == 2);
    const std::size_t playPos = run.stderrText.find("  daw_cli play <project.json> [--seconds N]\n");
    const std::size_t queryPos = run.stderrText.find("  daw_cli query <project.json> <query.json>\n");
    const std::size_t automationPos =
        run.stderrText.find("  daw_cli automation <project.json> <trackId>\n");
    CHECK(playPos != std::string::npos);
    CHECK(queryPos != std::string::npos);
    CHECK(automationPos != std::string::npos);
    CHECK(playPos < queryPos);
    CHECK(queryPos < automationPos);
}

TEST_CASE(cliQueryAndAutomationMigrateV1Input) {
    const auto dir = tempDir();
    const auto v1Path = dir / "v1_for_query_command.json";
    const auto queryPath = dir / "v1_query_file.json";
    const auto missingQueryPath = (dir / "v1_missing_query_file.json").string();
    writeText(v1Path, v1ProjectText());
    writeText(queryPath, R"({"schema":1,"queries":[{"op":"get_project_summary"}]})");
    std::filesystem::remove(missingQueryPath);

    const CapturedOutput query =
        runCliCapturingBoth({"daw_cli", "query", v1Path.string(), queryPath.string()});
    CHECK(query.exitCode == 0);
    CHECK(query.stderrText == kMigrationNotice);
    CHECK(query.stdoutText ==
          "[{\"ppq\":960,\"tracks\":1,\"clips\":1,\"notes\":1,\"controlEvents\":0}]\n");

    const CapturedOutput automation =
        runCliCapturingBoth({"daw_cli", "automation", v1Path.string(), "t1"});
    CHECK(automation.exitCode == 0);
    CHECK(automation.stderrText == kMigrationNotice);
    CHECK(automation.stdoutText == "[]\n");

    // The project load (and its notice) happens before the query file is opened.
    const CapturedOutput missing =
        runCliCapturingBoth({"daw_cli", "query", v1Path.string(), missingQueryPath});
    CHECK(missing.exitCode == 1);
    CHECK(missing.stdoutText.empty());
    CHECK(missing.stderrText ==
          std::string(kMigrationNotice) +
              "error: cannot open file: " + missingQueryPath + "\n");
}

namespace {

// docs/data-models.md 11.5 oracle project: 1 track, 1 clip, 2 notes, 0 control events.
daw::core::Project makeSessionProject() {
    daw::core::Project project;
    project.tempoMap = {daw::core::TempoEvent{0, 500000}};
    project.timeSignatures = {daw::core::TimeSignatureEvent{0, 4, 4}};
    daw::core::Track track;
    track.id = "t1";
    track.name = "Piano";
    daw::core::Clip clip;
    clip.id = "c2";
    clip.startTick = 0;
    clip.lengthTicks = 480;
    clip.notes = {
        daw::core::Note{"n3", 60, 100, 0, 0, 240},
        daw::core::Note{"n4", 64, 90, 0, 240, 120},
    };
    track.clips = {clip};
    project.tracks = {track};
    project.nextId = 5;
    return project;
}

// Same shape as makeSessionProject() but with one gain automation lane on t1.
daw::core::Project makeSessionAutomationProject() {
    daw::core::Project project = makeSessionProject();
    project.tracks[0].automation = {
        daw::core::AutomationLane{"a6", "gain", {{0, 1.0}, {480, 0.5}}},
    };
    project.nextId = 7;
    return project;
}

// docs/data-models.md 11.5 frozen help text, including the trailing newline.
std::string frozenHelpText() {
    return "commands:\n"
           "  batch <commands.json>   apply one transaction\n"
           "  undo | redo\n"
           "  status\n"
           "  notes <clipId>\n"
           "  controls <clipId>\n"
           "  automation <trackId>\n"
           "  show\n"
           "  play                    start realtime playback\n"
           "  stop                    stop realtime playback\n"
           "  loop <startTick> <endTick>   set loop region\n"
           "  loop off                clear loop region\n"
           "  loop                    print loop state\n"
           "  metronome on|off        enable/disable metronome\n"
           "  metronome               print metronome state\n"
           "  save <project.json>\n"
           "  help\n"
           "  quit\n";
}

// A factory that must never be called by the editing/query commands: Q-3 has no
// playback capability, so creating a device would be a bug.
daw::cli::AudioDeviceFactory forbiddenFactory(int& calls) {
    return [&calls]() -> std::unique_ptr<daw::platform::AudioDevice> {
        ++calls;
        throw std::runtime_error("unexpected device");
    };
}

struct SessionRun {
    int exitCode = -1;
    std::string outText;
    std::string errText;
    int factoryCalls = 0;
};

SessionRun runSessionText(const daw::core::Project& project, const std::string& script) {
    daw::core::Editor editor(project);
    std::istringstream in(script);
    std::ostringstream out;
    std::ostringstream err;
    SessionRun result;
    result.exitCode = daw::cli::runSession(editor, in, out, err,
                                           forbiddenFactory(result.factoryCalls));
    result.outText = out.str();
    result.errText = err.str();
    return result;
}

std::vector<std::string> linesOf(const std::string& text) {
    std::vector<std::string> lines;
    if (!text.empty()) CHECK(text.back() == '\n');
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) lines.push_back(line);
    return lines;
}

}  // namespace

TEST_CASE(cliSessionRunsFrozenOracleScript) {
    const auto dir = tempDir();
    const auto projectPath = dir / "session_oracle_in.json";
    const auto validPath = dir / "session_oracle_valid.json";
    const auto outPath = dir / "session_oracle_out.json";
    const auto editOutPath = dir / "session_oracle_edit.json";
    std::filesystem::remove(outPath);
    std::filesystem::remove(editOutPath);
    daw::io::ProjectJson::save(makeSessionProject(), projectPath);
    writeText(validPath, R"({"schema":1,"baseVersion":0,"commands":[
        {"op":"set_track_name","args":{"trackId":"t1","name":"Renamed"}}]})");

    const std::string script = "status\n"
                               "batch " + validPath.string() + "\n"
                               "status\n"
                               "undo\n"
                               "status\n"
                               "redo\n"
                               "status\n"
                               "save " + outPath.string() + "\n"
                               "quit\n";
    const SessionRun run = runSessionText(makeSessionProject(), script);
    CHECK(run.exitCode == 0);
    CHECK(run.errText.empty());
    CHECK(run.factoryCalls == 0);
    const std::string expected =
        "version=0 undoDepth=0 redoDepth=0 tracks=1 clips=1 notes=2 controlEvents=0\n"
        "playback: inactive loop=off metronome=off\n"
        "applied: tracks=1 notes=2 controlEvents=0 created=\n"
        "version=1 undoDepth=1 redoDepth=0 tracks=1 clips=1 notes=2 controlEvents=0\n"
        "playback: inactive loop=off metronome=off\n"
        "undo: ok\n"
        "version=2 undoDepth=0 redoDepth=1 tracks=1 clips=1 notes=2 controlEvents=0\n"
        "playback: inactive loop=off metronome=off\n"
        "redo: ok\n"
        "version=3 undoDepth=1 redoDepth=0 tracks=1 clips=1 notes=2 controlEvents=0\n"
        "playback: inactive loop=off metronome=off\n"
        "saved: " + outPath.string() + "\n";
    CHECK(run.outText == expected);
    CHECK(linesOf(run.outText).size() == 12U);

    // session save == edit output for the same batch.
    const CapturedOutput edit = runCliCapturingBoth(
        {"daw_cli", "edit", projectPath.string(), validPath.string(), editOutPath.string()});
    CHECK(edit.exitCode == 0);
    CHECK(std::filesystem::exists(outPath));
    CHECK(readText(outPath) == readText(editOutPath));
    CHECK(daw::io::ProjectJson::load(outPath).tracks[0].name == "Renamed");
}

TEST_CASE(cliSessionRejectsStaleBaseVersion) {
    const auto dir = tempDir();
    const auto validPath = dir / "session_stale_valid.json";
    const auto stalePath = dir / "session_stale_old.json";
    writeText(validPath, R"({"schema":1,"baseVersion":0,"commands":[
        {"op":"set_track_name","args":{"trackId":"t1","name":"First"}}]})");
    writeText(stalePath, R"({"schema":1,"baseVersion":0,"commands":[
        {"op":"set_track_name","args":{"trackId":"t1","name":"Stale"}}]})");

    const SessionRun run = runSessionText(makeSessionProject(),
                                          "batch " + validPath.string() + "\n"
                                          "batch " + stalePath.string() + "\n"
                                          "status\n");
    CHECK(run.exitCode == 0);
    CHECK(run.factoryCalls == 0);
    CHECK(run.outText ==
          "applied: tracks=1 notes=2 controlEvents=0 created=\n"
          "version=1 undoDepth=1 redoDepth=0 tracks=1 clips=1 notes=2 controlEvents=0\n"
          "playback: inactive loop=off metronome=off\n");
    CHECK(run.errText == "error: baseVersion 0 does not match current version 1\n");
}

TEST_CASE(cliSessionErrorsKeepSessionAlive) {
    const auto dir = tempDir();
    const auto validPath = dir / "session_errors_valid.json";
    const auto badJsonPath = dir / "session_errors_bad.json";
    const auto unknownOpPath = dir / "session_errors_op.json";
    const auto midFailPath = dir / "session_errors_mid.json";
    const auto missingPath = dir / "session_errors_missing.json";
    std::filesystem::remove(missingPath);
    writeText(validPath, R"({"schema":1,"baseVersion":0,"commands":[
        {"op":"set_track_name","args":{"trackId":"t1","name":"Toward"}}]})");
    writeText(badJsonPath, R"({"schema":1,"baseVersion":0,"commands":[)");
    writeText(unknownOpPath, R"({"schema":1,"baseVersion":0,"commands":[{"op":"bogus","args":{}}]})");
    writeText(midFailPath, R"({"schema":1,"baseVersion":0,"commands":[
        {"op":"add_track","args":{"name":"First"}},
        {"op":"set_track_gain","args":{"trackId":"t999","value":0.5}}]})");

    const std::string script = "bogus\n"
                               "bogus arg\n"
                               "batch\n"
                               "batch " + badJsonPath.string() + "\n"
                               "batch " + unknownOpPath.string() + "\n"
                               "batch " + midFailPath.string() + "\n"
                               "batch " + missingPath.string() + "\n"
                               "undo\n"
                               "redo\n"
                               "notes\n"
                               "controls\n"
                               "automation\n"
                               "save\n"
                               "play\n"
                               "stop\n"
                               "loop 0 1920\n"
                               "loop off\n"
                               "loop\n"
                               "metronome on\n"
                               "metronome\n"
                               "status\n";
    const SessionRun run = runSessionText(makeSessionProject(), script);
    CHECK(run.exitCode == 0);
    // Q-4: play now calls the factory (which throws in this test). stop/loop/metronome
    // are handled by the session, so their outputs move from err to out.
    CHECK(run.factoryCalls == 1);
    CHECK(run.outText ==
          "undo: nothing to undo\n"
          "redo: nothing to redo\n"
          "not playing\n"
          "loop: on 0..1920\n"
          "loop: off\n"
          "loop: off\n"
          "metronome: on\n"
          "metronome: on\n"
          "version=0 undoDepth=0 redoDepth=0 tracks=1 clips=1 notes=2 controlEvents=0\n"
          "playback: inactive loop=off metronome=on\n");
    const std::vector<std::string> errLines = linesOf(run.errText);
    CHECK(errLines.size() == 12U);
    CHECK(errLines[0] == "error: unknown command: bogus");
    CHECK(errLines[1] == "error: unknown command: bogus");
    CHECK(errLines[2] == "error: batch requires a commands file");
    CHECK(errLines[3].rfind("error: Command JSON: ", 0) == 0);
    CHECK(errLines[4].rfind("error: Command JSON: ", 0) == 0);
    CHECK(errLines[5].rfind("error: track 't999' does not exist", 0) == 0);
    CHECK(errLines[6].rfind("error: Command JSON: ", 0) == 0);
    CHECK(errLines[7] == "error: notes requires a clip id");
    CHECK(errLines[8] == "error: controls requires a clip id");
    CHECK(errLines[9] == "error: automation requires a track id");
    CHECK(errLines[10] == "error: save requires a path");
    CHECK(errLines[11] == "error: unexpected device");
}

TEST_CASE(cliSessionQueriesMatchTopLevelCommands) {
    const auto dir = tempDir();
    const auto projectPath = dir / "session_queries.json";
    daw::io::ProjectJson::save(makeSessionAutomationProject(), projectPath);

    const SessionRun run = runSessionText(makeSessionAutomationProject(),
                                          "show\n"
                                          "notes c2\n"
                                          "controls c2\n"
                                          "automation t1\n"
                                          "notes c999\n"
                                          "controls c999\n"
                                          "automation t999\n"
                                          "notes c2 extra\n");
    CHECK(run.exitCode == 0);
    CHECK(run.factoryCalls == 0);
    const std::vector<std::string> outLines = linesOf(run.outText);
    CHECK(outLines.size() == 4U);

    const CapturedOutput topShow = runCliCapturingBoth({"daw_cli", "show", projectPath.string()});
    const CapturedOutput topNotes =
        runCliCapturingBoth({"daw_cli", "notes", projectPath.string(), "c2"});
    const CapturedOutput topControls =
        runCliCapturingBoth({"daw_cli", "controls", projectPath.string(), "c2"});
    CHECK(topShow.exitCode == 0);
    CHECK(topNotes.exitCode == 0);
    CHECK(topControls.exitCode == 0);
    CHECK(outLines[0] + "\n" == topShow.stdoutText);
    CHECK(outLines[1] + "\n" == topNotes.stdoutText);
    CHECK(outLines[2] + "\n" == topControls.stdoutText);
    const auto lanes = daw::core::automationOfTrack(makeSessionAutomationProject(), "t1");
    CHECK(lanes.has_value());
    CHECK(outLines[3] + "\n" == daw::io::QueryJson::automation(*lanes) + "\n");
    CHECK(outLines[3] ==
          "[{\"id\":\"a6\",\"parameter\":\"gain\",\"points\":[{\"tick\":0,\"value\":1.0},"
          "{\"tick\":480,\"value\":0.5}]}]");

    CHECK(run.errText ==
          "error: clip 'c999' does not exist\n"
          "error: clip 'c999' does not exist\n"
          "error: track 't999' does not exist\n"
          "error: clip 'c2 extra' does not exist\n");
}

TEST_CASE(cliSessionLineParsingHandlesQuotesAndWhitespace) {
    const auto dir = tempDir() / "session dir with spaces";
    std::filesystem::create_directories(dir);
    const auto quotedOut = dir / "quoted out.json";
    const auto bareOut = dir / "bare out.json";
    const auto singleQuotedOut = dir / "single out.json";
    const auto validPath = dir / "commands file.json";
    std::filesystem::remove(quotedOut);
    std::filesystem::remove(bareOut);
    std::filesystem::remove(singleQuotedOut);
    writeText(validPath, R"({"schema":1,"baseVersion":0,"commands":[
        {"op":"set_track_name","args":{"trackId":"t1","name":"Spaced"}}]})");

    const std::string script =
        "\n"
        "   \t  \n"
        "\tstatus\tignored trailing args  \r\n"
        "batch \"" + validPath.string() + "\"\r\n"
        "show extra\n"
        "save '" + singleQuotedOut.string() + "'\n"
        "save \"" + quotedOut.string() + "\"\n"
        "save " + bareOut.string() + "\n"
        "exit\n"
        "status\n";
    const SessionRun run = runSessionText(makeSessionProject(), script);
    CHECK(run.exitCode == 0);
    CHECK(run.errText.empty());
    CHECK(run.factoryCalls == 0);
    CHECK(run.outText ==
          "version=0 undoDepth=0 redoDepth=0 tracks=1 clips=1 notes=2 controlEvents=0\n"
          "playback: inactive loop=off metronome=off\n"
          "applied: tracks=1 notes=2 controlEvents=0 created=\n"
          "ppq=960 tracks=1 clips=1 notes=2 controlEvents=0\n"
          "saved: " + singleQuotedOut.string() + "\n"
          "saved: " + quotedOut.string() + "\n"
          "saved: " + bareOut.string() + "\n");
    for (const auto& path : {singleQuotedOut, quotedOut, bareOut}) {
        CHECK(std::filesystem::exists(path));
        CHECK(daw::io::ProjectJson::load(path).tracks[0].name == "Spaced");
    }

    // EOF without quit/exit also ends the session with exit code 0.
    const SessionRun eofRun = runSessionText(makeSessionProject(), "undo\n");
    CHECK(eofRun.exitCode == 0);
    CHECK(eofRun.outText == "undo: nothing to undo\n");
    CHECK(eofRun.errText.empty());
}

TEST_CASE(cliSessionHelpMatchesFrozenText) {
    const SessionRun run = runSessionText(makeSessionProject(), "help\nquit\n");
    CHECK(run.exitCode == 0);
    CHECK(run.errText.empty());
    CHECK(run.factoryCalls == 0);
    CHECK(run.outText == frozenHelpText());

    // Extra argument on help is ignored and help is a single multi-line output.
    const SessionRun extra = runSessionText(makeSessionProject(), "help extra args\n");
    CHECK(extra.exitCode == 0);
    CHECK(extra.errText.empty());
    CHECK(extra.outText == frozenHelpText());
}

TEST_CASE(cliSessionUsageErrorsAndMigrationNotice) {
    const CapturedRun noArgs = runCliCapturingStderr({"daw_cli", "session"});
    CHECK(noArgs.exitCode == 2);
    CHECK(noArgs.stderrText.find("daw_cli session <project.json>") != std::string::npos);

    const CapturedRun tooMany =
        runCliCapturingStderr({"daw_cli", "session", "a.json", "extra"});
    CHECK(tooMany.exitCode == 2);
    CHECK(tooMany.stderrText.find("daw_cli session <project.json>") != std::string::npos);

    const auto dir = tempDir();
    const auto v1Path = dir / "session_v1.json";
    writeText(v1Path, v1ProjectText());

    std::istringstream script("show\nquit\n");
    std::ostringstream out;
    std::ostringstream err;
    std::streambuf* originalIn = std::cin.rdbuf(script.rdbuf());
    std::streambuf* originalOut = std::cout.rdbuf(out.rdbuf());
    std::streambuf* originalErr = std::cerr.rdbuf(err.rdbuf());
    int exitCode = -1;
    try {
        exitCode = runCli({"daw_cli", "session", v1Path.string()});
    } catch (...) {
        std::cin.rdbuf(originalIn);
        std::cout.rdbuf(originalOut);
        std::cerr.rdbuf(originalErr);
        throw;
    }
    std::cin.rdbuf(originalIn);
    std::cout.rdbuf(originalOut);
    std::cerr.rdbuf(originalErr);
    CHECK(exitCode == 0);
    CHECK(err.str() == kMigrationNotice);
    CHECK(out.str() == "ppq=960 tracks=1 clips=1 notes=1 controlEvents=0\n");
}


// ---------------------------------------------------------------------------------------
// Session playback commands (docs/requirements.md v0.5.0 FR-5, docs/data-models.md 11.5).
// Every test drives runSession with a FakeDevice factory: no real audio device is opened.
// ---------------------------------------------------------------------------------------

namespace {

// Records lifecycle counts outside the device object: runSession destroys a device when
// the session stops, so counters on the FakeDevice are unreadable afterwards.
struct DeviceStats {
    int startCalls = 0;
    int stopCalls = 0;
};

// Wraps a FakeDevice configured as AudioDeviceInfo{48000, 2, 1056}: bufferFrames == 0
// would make RenderConfig.blockSize == 0. Start/stop counts go into DeviceStats, which
// outlives the device.
class CountingFakeDevice final : public daw::platform::AudioDevice {
public:
    CountingFakeDevice(daw::test::FakeDevice* inner, DeviceStats* stats)
        : inner_(inner), stats_(stats) {}
    daw::platform::AudioDeviceInfo info() const noexcept override { return inner_->info(); }
    bool running() const noexcept override { return inner_->running(); }
    void start(daw::platform::AudioRenderCallback callback, void* context) override {
        inner_->start(callback, context);
        ++stats_->startCalls;
    }
    void stop() noexcept override {
        ++stats_->stopCalls;
        inner_->stop();
    }

private:
    std::unique_ptr<daw::test::FakeDevice> inner_;
    DeviceStats* stats_;
};

// Every play creates a fresh FakeDevice(48000, 2, 1056); the raw pointer is kept so tests
// can pump the device the session is currently driving (valid only while it is active).
// `results` scripts one factory outcome per call ("device" | "throw" | "null"); entries
// beyond the list default to "device".
struct PlaybackDeviceFactory {
    std::vector<daw::test::FakeDevice*> devices;  // valid while the owning device is alive
    std::vector<DeviceStats> stats;               // one per created device, outlives it
    std::vector<std::string> results;
    std::string throwMessage = "no audio backend";
    int calls = 0;

    daw::cli::AudioDeviceFactory make() {
        return [this]() -> std::unique_ptr<daw::platform::AudioDevice> {
            const std::size_t index = static_cast<std::size_t>(calls++);
            const std::string mode = index < results.size() ? results[index] : "device";
            if (mode == "throw") throw std::runtime_error(throwMessage);
            if (mode == "null") return nullptr;
            stats.emplace_back();
            auto* raw = new daw::test::FakeDevice(daw::platform::AudioDeviceInfo{48000, 2, 1056});
            devices.push_back(raw);
            return std::make_unique<CountingFakeDevice>(raw, &stats.back());
        };
    }

    daw::test::FakeDevice* latest() const { return devices.back(); }
    const DeviceStats& latestStats() const { return stats.back(); }
};

// Output stream buffer that captures everything written so far.
class CapturingOutBuf : public std::streambuf {
public:
    explicit CapturingOutBuf(std::string* sink) : sink_(sink) {}

protected:
    int overflow(int ch) override {
        if (ch == traits_type::eof()) return traits_type::not_eof(ch);
        sink_->push_back(static_cast<char>(ch));
        return ch;
    }
    std::streamsize xsputn(const char* data, std::streamsize count) override {
        sink_->append(data, static_cast<std::size_t>(count));
        return count;
    }
    int sync() override { return 0; }

private:
    std::string* sink_;
};

// Input stream buffer: invokes onLine(index) right before script line `index` is handed
// out (index == number of lines at EOF). By then the session has finished writing the
// previous command's output, so the out/err sinks are complete up to that command.
class SteppingInBuf : public std::streambuf {
public:
    SteppingInBuf(std::string script, std::function<void(std::size_t)> onLine)
        : script_(std::move(script)), onLine_(std::move(onLine)) {}

protected:
    int underflow() override {
        onLine_(nextIndex_++);
        if (pos_ >= script_.size()) return traits_type::eof();
        const std::size_t newline = script_.find('\n', pos_);
        const std::size_t end = newline == std::string::npos ? script_.size() : newline;
        line_ = script_.substr(pos_, end - pos_) + "\n";
        pos_ = newline == std::string::npos ? script_.size() : newline + 1;
        setg(line_.data(), line_.data(), line_.data() + line_.size());
        return traits_type::to_int_type(*gptr());
    }

private:
    std::string script_;
    std::function<void(std::size_t)> onLine_;
    std::size_t pos_ = 0;
    std::size_t nextIndex_ = 0;
    std::string line_;
};

std::size_t countScriptLines(const std::string& script) {
    std::size_t count = 0;
    for (const char c : script) {
        if (c == '\n') ++count;
    }
    return count;
}

struct PlaybackRun {
    int exitCode = -1;
    std::string outText;
    std::string errText;
};

// Runs `script` against `project` with the FakeDevice factory. `beforeLine(index)` runs
// before script line `index` is read, with outText/errText holding all output produced so
// far (index == number of script lines runs at EOF). It may pump the active FakeDevice.
PlaybackRun runPlayback(const daw::core::Project& project, const std::string& script,
                        const daw::cli::AudioDeviceFactory& deviceFactory,
                        const std::function<void(std::size_t, std::string&, std::string&)>&
                            beforeLine = {}) {
    daw::core::Editor editor(project);
    std::string outText;
    std::string errText;
    const std::size_t lines = countScriptLines(script);
    SteppingInBuf inBuf(script, [&](std::size_t index) {
        if (index <= lines && beforeLine) beforeLine(index, outText, errText);
    });
    CapturingOutBuf outBuf(&outText);
    CapturingOutBuf errBuf(&errText);
    std::istream in(&inBuf);
    std::ostream out(&outBuf);
    std::ostream err(&errBuf);
    PlaybackRun run;
    run.exitCode = daw::cli::runSession(editor, in, out, err, deviceFactory);
    run.outText = std::move(outText);
    run.errText = std::move(errText);
    return run;
}

daw::core::Project makePlaybackProject() {
    return makeRenderExampleProject();  // 14400 frames at 48000 Hz
}

// Writes a commands file with the given baseVersion and one command.
std::filesystem::path writePlaybackBatch(const std::filesystem::path& dir, const char* name,
                                         int baseVersion, const std::string& commandJson) {
    const auto path = dir / name;
    writeText(path, R"({"schema":1,"baseVersion":)" + std::to_string(baseVersion) +
                        R"(,"commands":[)" + commandJson + "]}");
    return path;
}

}  // namespace

TEST_CASE(cliSessionPlayStartsAndStops) {
    PlaybackDeviceFactory factory;
    const PlaybackRun run = runPlayback(makePlaybackProject(),
                                       "play\n"
                                       "status\n"
                                       "stop\n"
                                       "stop\n"
                                       "status\n",
                                       factory.make());
    CHECK(run.exitCode == 0);
    CHECK(run.errText.empty());
    CHECK(factory.calls == 1);
    CHECK(factory.devices.size() == 1U);
    CHECK(run.outText ==
          "playing: frames=14400 sampleRate=48000\n"
          "version=0 undoDepth=0 redoDepth=0 tracks=1 clips=1 notes=1 controlEvents=0\n"
          "playback: active position=0/14400 frames loop=off metronome=off\n"
          "stopped\n"
          "not playing\n"
          "version=0 undoDepth=0 redoDepth=0 tracks=1 clips=1 notes=1 controlEvents=0\n"
          "playback: inactive loop=off metronome=off\n");
    CHECK(factory.stats.size() == 1U);
    CHECK(factory.latestStats().startCalls == 1);
    CHECK(factory.latestStats().stopCalls == 1);
}

TEST_CASE(cliSessionPlayTwiceReportsAlreadyPlaying) {
    PlaybackDeviceFactory factory;
    const PlaybackRun run = runPlayback(makePlaybackProject(),
                                       "play\n"
                                       "play\n"
                                       "status\n",
                                       factory.make());
    CHECK(run.exitCode == 0);
    CHECK(factory.calls == 1);
    CHECK(run.outText ==
          "playing: frames=14400 sampleRate=48000\n"
          "version=0 undoDepth=0 redoDepth=0 tracks=1 clips=1 notes=1 controlEvents=0\n"
          "playback: active position=0/14400 frames loop=off metronome=off\n");
    CHECK(run.errText == "error: already playing\n");
}

TEST_CASE(cliSessionFinishedPlaybackRestartsOnNewDevice) {
    PlaybackDeviceFactory factory;
    // Lines: 0 play, 1 status, 2 play (finished), 3 status. Pump 14 times before line 1
    // so status and the second play both see the finished session.
    const PlaybackRun run = runPlayback(
        makePlaybackProject(),
        "play\n"
        "status\n"
        "play\n"
        "status\n",
        factory.make(),
        [&](std::size_t index, std::string&, std::string&) {
            if (index != 1) return;
            CHECK(factory.devices.size() == 1U);
            for (int i = 0; i < 14; ++i) factory.latest()->pump();
            CHECK(factory.latest()->callbackCount() == 14);
        });
    CHECK(run.exitCode == 0);
    CHECK(run.errText.empty());
    CHECK(factory.calls == 2);
    CHECK(factory.devices.size() == 2U);
    CHECK(factory.stats[0].stopCalls == 1);
    CHECK(factory.stats[1].startCalls == 1);
    CHECK(run.outText ==
          "playing: frames=14400 sampleRate=48000\n"
          "version=0 undoDepth=0 redoDepth=0 tracks=1 clips=1 notes=1 controlEvents=0\n"
          "playback: active position=14400/14400 frames finished loop=off metronome=off\n"
          "playing: frames=14400 sampleRate=48000\n"
          "version=0 undoDepth=0 redoDepth=0 tracks=1 clips=1 notes=1 controlEvents=0\n"
          "playback: active position=0/14400 frames loop=off metronome=off\n");
}

TEST_CASE(cliSessionFinishedRestartStopsOldDeviceWhenNewFactoryThrows) {
    PlaybackDeviceFactory factory;
    factory.results = {"device", "throw"};
    factory.throwMessage = "no audio backend";
    const PlaybackRun run = runPlayback(
        makePlaybackProject(),
        "play\n"
        "play\n"
        "status\n",
        factory.make(),
        [&](std::size_t index, std::string&, std::string&) {
            if (index != 1) return;
            for (int i = 0; i < 14; ++i) factory.latest()->pump();
            CHECK(factory.latest()->callbackCount() == 14);
        });
    CHECK(run.exitCode == 0);
    CHECK(factory.calls == 2);
    CHECK(factory.devices.size() == 1U);
    CHECK(factory.stats[0].stopCalls == 1);
    CHECK(run.outText ==
          "playing: frames=14400 sampleRate=48000\n"
          "version=0 undoDepth=0 redoDepth=0 tracks=1 clips=1 notes=1 controlEvents=0\n"
          "playback: inactive loop=off metronome=off\n");
    CHECK(run.errText == "error: no audio backend\n");
}

TEST_CASE(cliSessionLoopAndMetronomeStateAndValidation) {
    PlaybackDeviceFactory factory;
    const PlaybackRun run = runPlayback(makePlaybackProject(),
                                       "loop\n"
                                       "loop 0 1920\n"
                                       "status\n"
                                       "loop off\n"
                                       "loop\n"
                                       "loop x y\n"
                                       "loop 10 10\n"
                                       "loop 0 9999999999\n"
                                       "loop -1 10\n"
                                       "loop 0 10 20\n"
                                       "loop off extra\n"
                                       "loop 0 10x\n"
                                       "loop 0\n"
                                       "loop 0 +10\n"
                                       "loop +0 +1920\n"
                                       "loop off\n"
                                       "metronome\n"
                                       "metronome on\n"
                                       "status\n"
                                       "metronome ON\n"
                                       "metronome on off\n"
                                       "metronome off\n"
                                       "metronome\n",
                                       factory.make());
    CHECK(run.exitCode == 0);
    CHECK(factory.calls == 0);
    CHECK(run.outText ==
          "loop: off\n"
          "loop: on 0..1920\n"
          "version=0 undoDepth=0 redoDepth=0 tracks=1 clips=1 notes=1 controlEvents=0\n"
          "playback: inactive loop=on 0..1920 metronome=off\n"
          "loop: off\n"
          "loop: off\n"
          "loop: on 0..10\n"
          "loop: on 0..1920\n"
          "loop: off\n"
          "metronome: off\n"
          "metronome: on\n"
          "version=0 undoDepth=0 redoDepth=0 tracks=1 clips=1 notes=1 controlEvents=0\n"
          "playback: inactive loop=off metronome=on\n"
          "metronome: off\n"
          "metronome: off\n");
    CHECK(run.errText ==
          "error: invalid loop region\n"
          "error: invalid loop region\n"
          "error: invalid loop region\n"
          "error: invalid loop region\n"
          "error: invalid loop region\n"
          "error: invalid loop region\n"
          "error: invalid loop region\n"
          "error: invalid loop region\n"
          "error: metronome requires on or off\n"
          "error: metronome requires on or off\n");
}

TEST_CASE(cliSessionLoopAndMetronomeSurviveStopAndReapplyOnPlay) {
    std::size_t pumpedAtLastStatus = 0;
    PlaybackDeviceFactory factory;
    // 0 play, 1 loop 0 1920, 2 metronome on, 3 status, 4 status (pump 30x here, past
    // totalFrames: the loop wraps, so finished stays false), 5 stop, 6 status, 7 play,
    // 8 status, 9 status (12x pump here: 12672 frames, before endFrame).
    const PlaybackRun run = runPlayback(
        makePlaybackProject(),
        "play\n"
        "loop 0 1920\n"
        "metronome on\n"
        "status\n"
        "status\n"
        "stop\n"
        "status\n"
        "play\n"
        "status\n"
        "status\n",
        factory.make(),
        [&](std::size_t index, std::string&, std::string&) {
            if (index == 4) {
                for (int i = 0; i < 30; ++i) factory.latest()->pump();
            }
            if (index == 9) {
                for (int i = 0; i < 12; ++i) factory.latest()->pump();
                pumpedAtLastStatus = factory.latest()->callbackCount();
            }
        });
    CHECK(run.exitCode == 0);
    CHECK(run.errText.empty());
    CHECK(factory.calls == 2);
    CHECK(factory.devices.size() == 2U);
    CHECK(factory.stats[0].stopCalls == 1);
    CHECK(factory.stats[1].startCalls == 1);
    CHECK(run.outText ==
          "playing: frames=14400 sampleRate=48000\n"
          "loop: on 0..1920\n"
          "metronome: on\n"
          "version=0 undoDepth=0 redoDepth=0 tracks=1 clips=1 notes=1 controlEvents=0\n"
          "playback: active position=0/14400 frames loop=on 0..1920 metronome=on\n"
          "version=0 undoDepth=0 redoDepth=0 tracks=1 clips=1 notes=1 controlEvents=0\n"
          "playback: active position=2880/14400 frames loop=on 0..1920 metronome=on\n"
          "stopped\n"
          "version=0 undoDepth=0 redoDepth=0 tracks=1 clips=1 notes=1 controlEvents=0\n"
          "playback: inactive loop=on 0..1920 metronome=on\n"
          "playing: frames=14400 sampleRate=48000\n"
          "version=0 undoDepth=0 redoDepth=0 tracks=1 clips=1 notes=1 controlEvents=0\n"
          "playback: active position=0/14400 frames loop=on 0..1920 metronome=on\n"
          "version=0 undoDepth=0 redoDepth=0 tracks=1 clips=1 notes=1 controlEvents=0\n"
          "playback: active position=12672/14400 frames loop=on 0..1920 metronome=on\n");
    // 30 pumps past totalFrames kept looping; 12 more pumps reach 12672 frames (no wrap yet).
    CHECK(pumpedAtLastStatus == 12U);
}

TEST_CASE(cliSessionLoopOffDuringPlaybackEndsNormally) {
    PlaybackDeviceFactory factory;
    // 0 play, 1 loop 0 1920, 2 status, 3 loop off, 4 status (pump 14x here -> finished).
    const PlaybackRun run = runPlayback(
        makePlaybackProject(),
        "play\n"
        "loop 0 1920\n"
        "status\n"
        "loop off\n"
        "status\n",
        factory.make(),
        [&](std::size_t index, std::string&, std::string&) {
            if (index == 4) {
                for (int i = 0; i < 14; ++i) factory.latest()->pump();
            }
        });
    CHECK(run.exitCode == 0);
    CHECK(run.errText.empty());
    CHECK(run.outText ==
          "playing: frames=14400 sampleRate=48000\n"
          "loop: on 0..1920\n"
          "version=0 undoDepth=0 redoDepth=0 tracks=1 clips=1 notes=1 controlEvents=0\n"
          "playback: active position=0/14400 frames loop=on 0..1920 metronome=off\n"
          "loop: off\n"
          "version=0 undoDepth=0 redoDepth=0 tracks=1 clips=1 notes=1 controlEvents=0\n"
          "playback: active position=14400/14400 frames finished loop=off metronome=off\n");
}

TEST_CASE(cliSessionSnapshotUpdateOnlyWhileActive) {
    const auto dir = tempDir();
    const auto changeName = writePlaybackBatch(
        dir, "session_snapshot_name.json", 0,
        R"({"op":"set_track_name","args":{"trackId":"t1","name":"Renamed"}})");

    // Not playing: batch output has no snapshot line.
    PlaybackDeviceFactory idleFactory;
    const PlaybackRun idle = runPlayback(makePlaybackProject(),
                                        "batch " + changeName.string() + "\n",
                                        idleFactory.make());
    CHECK(idle.exitCode == 0);
    CHECK(idle.errText.empty());
    CHECK(idleFactory.calls == 0);
    CHECK(idle.outText == "applied: tracks=1 notes=1 controlEvents=0 created=\n");

    // Playing: batch prints the extra snapshot line; undo and redo too.
    // 0 play, 1 status (pump 1x -> position 1056), 2 batch, 3 undo, 4 redo.
    PlaybackDeviceFactory liveFactory;
    const PlaybackRun live = runPlayback(
        makePlaybackProject(),
        "play\n"
        "status\n"
        "batch " + changeName.string() + "\n"
        "undo\n"
        "redo\n",
        liveFactory.make(),
        [&](std::size_t index, std::string&, std::string&) {
            if (index != 1) return;
            liveFactory.latest()->pump();
            CHECK(liveFactory.latest()->callbackCount() == 1);
        });
    CHECK(live.exitCode == 0);
    CHECK(live.errText.empty());
    CHECK(live.outText ==
          "playing: frames=14400 sampleRate=48000\n"
          "version=0 undoDepth=0 redoDepth=0 tracks=1 clips=1 notes=1 controlEvents=0\n"
          "playback: active position=1056/14400 frames loop=off metronome=off\n"
          "applied: tracks=1 notes=1 controlEvents=0 created=\n"
          "snapshot: updated\n"
          "undo: ok\n"
          "snapshot: updated\n"
          "redo: ok\n"
          "snapshot: updated\n");
    CHECK(liveFactory.stats.size() == 1U);
}

TEST_CASE(cliSessionSnapshotFailureKeepsSessionPlaying) {
    const auto dir = tempDir();
    // Sets the track to an unknown instrument: executeBatch succeeds (the editor does not
    // validate instruments), then buildRenderSnapshot for the playback snapshot throws.
    const auto badInstrument = writePlaybackBatch(
        dir, "session_snapshot_bad_instrument.json", 0,
        R"({"op":"set_track_instrument","args":{"trackId":"t1","instrument":{"id":"ext.sampler","preset":"x"}}})");
    // 0 play, 1 batch (snapshot fails), 2 status, 3 stop, 4 undo, 5 play, 6 status.
    // undo restores the known instrument, so play succeeds again; also batch the bad
    // instrument at version 2 (baseVersion 2) while stopped: no snapshot line is printed.
    const auto badInstrumentAgain = writePlaybackBatch(
        dir, "session_snapshot_bad_instrument_v2.json", 2,
        R"({"op":"set_track_instrument","args":{"trackId":"t1","instrument":{"id":"ext.sampler","preset":"x"}}})");
    PlaybackDeviceFactory factory;
    const PlaybackRun run = runPlayback(makePlaybackProject(),
                                       "play\n"
                                       "batch " + badInstrument.string() + "\n"
                                       "status\n"
                                       "stop\n"
                                       "undo\n"
                                       "play\n"
                                       "status\n"
                                       "stop\n"
                                       "batch " + badInstrumentAgain.string() + "\n"
                                       "status\n",
                                       factory.make());
    CHECK(run.exitCode == 0);
    CHECK(factory.calls == 2);
    CHECK(run.outText ==
          "playing: frames=14400 sampleRate=48000\n"
          "applied: tracks=1 notes=1 controlEvents=0 created=\n"
          "version=1 undoDepth=1 redoDepth=0 tracks=1 clips=1 notes=1 controlEvents=0\n"
          "playback: active position=0/14400 frames loop=off metronome=off\n"
          "stopped\n"
          "undo: ok\n"
          "playing: frames=14400 sampleRate=48000\n"
          "version=2 undoDepth=0 redoDepth=1 tracks=1 clips=1 notes=1 controlEvents=0\n"
          "playback: active position=0/14400 frames loop=off metronome=off\n"
          "stopped\n"
          "applied: tracks=1 notes=1 controlEvents=0 created=\n"
          "version=3 undoDepth=1 redoDepth=0 tracks=1 clips=1 notes=1 controlEvents=0\n"
          "playback: inactive loop=off metronome=off\n");
    CHECK(run.errText ==
          "error: snapshot: track 0 uses unknown instrument 'ext.sampler' / preset 'x'\n");
}

TEST_CASE(cliSessionPlayFactoryFailuresKeepSessionAlive) {
    PlaybackDeviceFactory factory;
    factory.results = {"throw"};
    const PlaybackRun thrown = runPlayback(makePlaybackProject(),
                                          "play\n"
                                          "status\n"
                                          "undo\n",
                                          factory.make());
    CHECK(thrown.exitCode == 0);
    CHECK(factory.calls == 1);
    CHECK(thrown.outText ==
          "version=0 undoDepth=0 redoDepth=0 tracks=1 clips=1 notes=1 controlEvents=0\n"
          "playback: inactive loop=off metronome=off\n"
          "undo: nothing to undo\n");
    CHECK(thrown.errText == "error: no audio backend\n");

    PlaybackDeviceFactory nullFactory;
    nullFactory.results = {"null"};
    const PlaybackRun nullDevice = runPlayback(makePlaybackProject(),
                                              "play\n"
                                              "status\n",
                                              nullFactory.make());
    CHECK(nullDevice.exitCode == 0);
    CHECK(nullFactory.calls == 1);
    CHECK(nullFactory.devices.empty());
    CHECK(nullDevice.outText ==
          "version=0 undoDepth=0 redoDepth=0 tracks=1 clips=1 notes=1 controlEvents=0\n"
          "playback: inactive loop=off metronome=off\n");
    CHECK(nullDevice.errText == "error: audio device factory returned null\n");
}

TEST_CASE(cliSessionPlayRejectsInvalidDeviceFormat) {
    // bufferFrames == 0 makes RenderConfig.blockSize == 0, which PlaybackSession rejects;
    // the device is stopped before the error is reported and the session stays inactive.
    int calls = 0;
    DeviceStats stats;
    daw::cli::AudioDeviceFactory factory = [&]() -> std::unique_ptr<daw::platform::AudioDevice> {
        ++calls;
        auto* raw = new daw::test::FakeDevice(daw::platform::AudioDeviceInfo{48000, 2, 0});
        return std::make_unique<CountingFakeDevice>(raw, &stats);
    };
    const PlaybackRun run = runPlayback(makePlaybackProject(),
                                       "play\n"
                                       "status\n",
                                       factory);
    CHECK(run.exitCode == 0);
    CHECK(calls == 1);
    CHECK(stats.stopCalls == 1);
    CHECK(stats.startCalls == 0);

    CHECK(run.outText ==
          "version=0 undoDepth=0 redoDepth=0 tracks=1 clips=1 notes=1 controlEvents=0\n"
          "playback: inactive loop=off metronome=off\n");
    CHECK(run.errText.rfind("error: RenderConfig: ", 0) == 0);
}

TEST_CASE(cliSessionQuitAndEofStopPlaybackSilently) {
    PlaybackDeviceFactory quitFactory;
    const PlaybackRun quitRun =
        runPlayback(makePlaybackProject(), "play\nquit\n", quitFactory.make());
    CHECK(quitRun.exitCode == 0);
    CHECK(quitRun.errText.empty());
    CHECK(quitRun.outText == "playing: frames=14400 sampleRate=48000\n");
    CHECK(quitFactory.stats.size() == 1U);
    CHECK(quitFactory.stats[0].stopCalls == 1);

    PlaybackDeviceFactory eofFactory;
    const PlaybackRun eofRun = runPlayback(makePlaybackProject(), "play\n", eofFactory.make());
    CHECK(eofRun.exitCode == 0);
    CHECK(eofRun.errText.empty());
    CHECK(eofRun.outText == "playing: frames=14400 sampleRate=48000\n");
    CHECK(eofFactory.stats.size() == 1U);
    CHECK(eofFactory.stats[0].stopCalls == 1);

    PlaybackDeviceFactory exitFactory;
    const PlaybackRun exitRun =
        runPlayback(makePlaybackProject(), "play\nexit\nstatus\n", exitFactory.make());
    CHECK(exitRun.exitCode == 0);
    CHECK(exitRun.errText.empty());
    CHECK(exitRun.outText == "playing: frames=14400 sampleRate=48000\n");
    CHECK(exitFactory.stats.size() == 1U);
    CHECK(exitFactory.stats[0].stopCalls == 1);
}

TEST_CASE(cliEditAddMarkerAndQueryListMarkers) {
    const auto dir = tempDir();
    const auto projectPath = dir / "marker_edit_in.json";
    const auto commandsPath = dir / "marker_commands.json";
    const auto outPath = dir / "marker_edit_out.json";
    const auto outPath2 = dir / "marker_edit_out2.json";
    const auto queryPath = dir / "marker_query.json";
    std::filesystem::remove(outPath);
    std::filesystem::remove(outPath2);
    daw::io::ProjectJson::save(makeProject(), projectPath);
    writeText(commandsPath, R"({"schema":1,"baseVersion":0,"commands":[
        {"op":"add_marker","args":{"tick":240,"name":"A"}},
        {"op":"add_marker","args":{"tick":0,"name":"Intro"}}
    ]})");

    const CapturedOutput edit = runCliCapturingBoth(
        {"daw_cli", "edit", projectPath.string(), commandsPath.string(), outPath.string()});
    CHECK(edit.exitCode == 0);
    CHECK(edit.stderrText.empty());
    CHECK(edit.stdoutText == "tracks=1 notes=2 controlEvents=2 created=m7,m8\n");

    const daw::core::Project saved = daw::io::ProjectJson::load(outPath);
    CHECK(saved.nextId == 9U);
    CHECK(saved.markers ==
          (std::vector<daw::core::Marker>{daw::core::Marker{"m8", 0, "Intro"},
                                          daw::core::Marker{"m7", 240, "A"}}));

    writeText(queryPath, R"({"schema":1,"queries":[{"op":"list_markers"}]})");
    const CapturedOutput query =
        runCliCapturingBoth({"daw_cli", "query", outPath.string(), queryPath.string()});
    CHECK(query.exitCode == 0);
    CHECK(query.stderrText.empty());
    CHECK(query.stdoutText ==
          "[[{\"id\":\"m8\",\"tick\":0,\"name\":\"Intro\"},"
          "{\"id\":\"m7\",\"tick\":240,\"name\":\"A\"}]]\n");

    // set_marker and remove_marker also work through `edit`.
    writeText(commandsPath, R"({"schema":1,"baseVersion":0,"commands":[
        {"op":"set_marker","args":{"markerId":"m7","tick":480,"name":"Hook"}},
        {"op":"remove_marker","args":{"markerId":"m8"}}
    ]})");
    const CapturedOutput edited = runCliCapturingBoth(
        {"daw_cli", "edit", outPath.string(), commandsPath.string(), outPath2.string()});
    CHECK(edited.exitCode == 0);
    CHECK(edited.stderrText.empty());
    CHECK(edited.stdoutText == "tracks=1 notes=2 controlEvents=2 created=\n");
    const CapturedOutput queryAgain =
        runCliCapturingBoth({"daw_cli", "query", outPath2.string(), queryPath.string()});
    CHECK(queryAgain.exitCode == 0);
    CHECK(queryAgain.stderrText.empty());
    CHECK(queryAgain.stdoutText == "[[{\"id\":\"m7\",\"tick\":480,\"name\":\"Hook\"}]]\n");
}

TEST_CASE(cliSessionBatchAddMarkerAndSave) {
    const auto dir = tempDir();
    const auto commandsPath = dir / "session_marker_commands.json";
    const auto outPath = dir / "session_marker_out.json";
    const auto queryPath = dir / "session_marker_query.json";
    std::filesystem::remove(outPath);
    writeText(commandsPath, R"({"schema":1,"baseVersion":0,"commands":[
        {"op":"add_marker","args":{"tick":480,"name":"Bridge"}}
    ]})");

    const SessionRun run = runSessionText(makeSessionProject(),
                                          "batch " + commandsPath.string() + "\n"
                                          "status\n"
                                          "save " + outPath.string() + "\n"
                                          "quit\n");
    CHECK(run.exitCode == 0);
    CHECK(run.errText.empty());
    CHECK(run.factoryCalls == 0);
    CHECK(run.outText ==
          "applied: tracks=1 notes=2 controlEvents=0 created=m5\n"
          "version=1 undoDepth=1 redoDepth=0 tracks=1 clips=1 notes=2 controlEvents=0\n"
          "playback: inactive loop=off metronome=off\n"
          "saved: " + outPath.string() + "\n");

    const daw::core::Project saved = daw::io::ProjectJson::load(outPath);
    CHECK(saved.nextId == 6U);
    CHECK(saved.markers ==
          (std::vector<daw::core::Marker>{daw::core::Marker{"m5", 480, "Bridge"}}));

    writeText(queryPath, R"({"schema":1,"queries":[{"op":"list_markers"}]})");
    const CapturedOutput query =
        runCliCapturingBoth({"daw_cli", "query", outPath.string(), queryPath.string()});
    CHECK(query.exitCode == 0);
    CHECK(query.stderrText.empty());
    CHECK(query.stdoutText == "[[{\"id\":\"m5\",\"tick\":480,\"name\":\"Bridge\"}]]\n");
}

// Project like makeProject() but with n3 at 119 and n4 at 360 so quantize moves both.
daw::core::Project makeQuantizeCliProject() {
    daw::core::Project project = makeProject();
    project.tracks[0].clips[0].notes = {
        daw::core::Note{"n3", 60, 100, 0, 119, 60},
        daw::core::Note{"n4", 64, 90, 0, 360, 60},
    };
    return project;
}

TEST_CASE(cliEditQuantizeNotesAndShowNotes) {
    const auto dir = tempDir();
    const auto projectPath = dir / "quantize_edit_in.json";
    const auto commandsPath = dir / "quantize_commands.json";
    const auto outPath = dir / "quantize_edit_out.json";
    const auto outPath2 = dir / "quantize_edit_out2.json";
    std::filesystem::remove(outPath);
    std::filesystem::remove(outPath2);
    daw::io::ProjectJson::save(makeQuantizeCliProject(), projectPath);
    writeText(commandsPath, R"({"schema":1,"baseVersion":0,"commands":[
        {"op":"quantize_notes","args":{"clipId":"c2","gridTicks":240}}
    ]})");

    const CapturedOutput edit = runCliCapturingBoth(
        {"daw_cli", "edit", projectPath.string(), commandsPath.string(), outPath.string()});
    CHECK(edit.exitCode == 0);
    CHECK(edit.stderrText.empty());
    // Summary asserts tracks/notes/controlEvents/created only; quantize allocates no IDs.
    CHECK(edit.stdoutText == "tracks=1 notes=2 controlEvents=2 created=\n");

    const daw::core::Project saved = daw::io::ProjectJson::load(outPath);
    CHECK(saved.tracks[0].clips[0].notes ==
          (std::vector<daw::core::Note>{
              daw::core::Note{"n3", 60, 100, 0, 0, 60},
              daw::core::Note{"n4", 64, 90, 0, 480, 60},
          }));

    const CapturedOutput notes =
        runCliCapturingBoth({"daw_cli", "notes", outPath.string(), "c2"});
    CHECK(notes.exitCode == 0);
    CHECK(notes.stderrText.empty());
    CHECK(notes.stdoutText ==
          "[{\"id\":\"n3\",\"pitch\":60,\"velocity\":100,\"channel\":0,\"startTick\":0,\"durationTicks\":60},"
          "{\"id\":\"n4\",\"pitch\":64,\"velocity\":90,\"channel\":0,\"startTick\":480,\"durationTicks\":60}]\n");

    // A noteIds subset only quantizes the listed note.
    writeText(commandsPath, R"({"schema":1,"baseVersion":0,"commands":[
        {"op":"quantize_notes","args":{"clipId":"c2","gridTicks":240,"noteIds":["n3"]}}
    ]})");
    const CapturedOutput subset = runCliCapturingBoth(
        {"daw_cli", "edit", projectPath.string(), commandsPath.string(), outPath2.string()});
    CHECK(subset.exitCode == 0);
    CHECK(subset.stderrText.empty());
    CHECK(subset.stdoutText == "tracks=1 notes=2 controlEvents=2 created=\n");
    const CapturedOutput subsetNotes =
        runCliCapturingBoth({"daw_cli", "notes", outPath2.string(), "c2"});
    CHECK(subsetNotes.exitCode == 0);
    CHECK(subsetNotes.stderrText.empty());
    CHECK(subsetNotes.stdoutText ==
          "[{\"id\":\"n3\",\"pitch\":60,\"velocity\":100,\"channel\":0,\"startTick\":0,\"durationTicks\":60},"
          "{\"id\":\"n4\",\"pitch\":64,\"velocity\":90,\"channel\":0,\"startTick\":360,\"durationTicks\":60}]\n");
}

TEST_CASE(cliSessionBatchQuantizeNotes) {
    const auto dir = tempDir();
    const auto commandsPath = dir / "session_quantize_commands.json";
    const auto outPath = dir / "session_quantize_out.json";
    std::filesystem::remove(outPath);
    writeText(commandsPath, R"({"schema":1,"baseVersion":0,"commands":[
        {"op":"quantize_notes","args":{"clipId":"c2","gridTicks":240}}
    ]})");

    const SessionRun run = runSessionText(makeSessionProject(),
                                          "batch " + commandsPath.string() + "\n"
                                          "notes c2\n"
                                          "status\n"
                                          "save " + outPath.string() + "\n"
                                          "quit\n");
    CHECK(run.exitCode == 0);
    CHECK(run.errText.empty());
    CHECK(run.factoryCalls == 0);
    CHECK(run.outText ==
          "applied: tracks=1 notes=2 controlEvents=0 created=\n"
          "[{\"id\":\"n3\",\"pitch\":60,\"velocity\":100,\"channel\":0,\"startTick\":0,\"durationTicks\":240},"
          "{\"id\":\"n4\",\"pitch\":64,\"velocity\":90,\"channel\":0,\"startTick\":240,\"durationTicks\":120}]\n"
          "version=1 undoDepth=1 redoDepth=0 tracks=1 clips=1 notes=2 controlEvents=0\n"
          "playback: inactive loop=off metronome=off\n"
          "saved: " + outPath.string() + "\n");

    const daw::core::Project saved = daw::io::ProjectJson::load(outPath);
    CHECK(saved.tracks[0].clips[0].notes ==
          (std::vector<daw::core::Note>{
              daw::core::Note{"n3", 60, 100, 0, 0, 240},
              daw::core::Note{"n4", 64, 90, 0, 240, 120},
          }));
}

namespace {

// Split/merge CLI fixture: c2 (0..1920) on t1 with n3 (0..240), n4 (480..960), n5
// (900..1380) and CC events e6@120, e7@960; nextId 8 so split allocates c8 and n9.
daw::core::Project makeSplitMergeCliProject() {
    daw::core::Project project;
    project.tempoMap = {daw::core::TempoEvent{0, 500000}};
    project.timeSignatures = {daw::core::TimeSignatureEvent{0, 4, 4}};
    daw::core::Track track;
    track.id = "t1";
    track.name = "Piano";
    daw::core::Clip clip;
    clip.id = "c2";
    clip.startTick = 0;
    clip.lengthTicks = 1920;
    clip.notes = {
        daw::core::Note{"n3", 60, 100, 0, 0, 240},
        daw::core::Note{"n4", 62, 90, 1, 480, 480},
        daw::core::Note{"n5", 64, 80, 2, 900, 480},
    };
    clip.controlEvents = {
        daw::core::ControlEvent{"e6", 120, daw::core::ControlEventType::ControlChange, 0, 7, 100, 0},
        daw::core::ControlEvent{"e7", 960, daw::core::ControlEventType::ControlChange, 0, 7, 64, 0},
    };
    track.clips = {clip};
    project.tracks = {track};
    project.nextId = 8;
    return project;
}

}  // namespace

TEST_CASE(cliEditSplitClipAndMergeClips) {
    const auto dir = tempDir();
    const auto projectPath = dir / "split_edit_in.json";
    const auto splitCommandsPath = dir / "split_commands.json";
    const auto mergeCommandsPath = dir / "merge_commands.json";
    const auto splitOutPath = dir / "split_edit_out.json";
    const auto mergedOutPath = dir / "merge_edit_out.json";
    std::filesystem::remove(splitOutPath);
    std::filesystem::remove(mergedOutPath);
    daw::io::ProjectJson::save(makeSplitMergeCliProject(), projectPath);

    // Step 1: split at 960 creates clip c8 and the right half n9 of the crossing note.
    writeText(splitCommandsPath, R"({"schema":1,"baseVersion":0,"commands":[
        {"op":"split_clip","args":{"clipId":"c2","tick":960}}
    ]})");
    const CapturedOutput split = runCliCapturingBoth(
        {"daw_cli", "edit", projectPath.string(), splitCommandsPath.string(),
         splitOutPath.string()});
    CHECK(split.exitCode == 0);
    CHECK(split.stderrText.empty());
    CHECK(split.stdoutText == "tracks=1 notes=4 controlEvents=2 created=c8,n9\n");

    const daw::core::Project splitProject = daw::io::ProjectJson::load(splitOutPath);
    CHECK(splitProject.nextId == 10U);
    CHECK(splitProject.tracks[0].clips.size() == 2U);
    CHECK(splitProject.tracks[0].clips[0] ==
          (daw::core::Clip{
              "c2", 0, 960,
              {
                  daw::core::Note{"n3", 60, 100, 0, 0, 240},
                  daw::core::Note{"n4", 62, 90, 1, 480, 480},
                  daw::core::Note{"n5", 64, 80, 2, 900, 60},
              },
              {daw::core::ControlEvent{"e6", 120, daw::core::ControlEventType::ControlChange, 0, 7, 100, 0}},
          }));
    CHECK(splitProject.tracks[0].clips[1] ==
          (daw::core::Clip{
              "c8", 960, 960,
              {daw::core::Note{"n9", 64, 80, 2, 0, 420}},
              {daw::core::ControlEvent{"e7", 0, daw::core::ControlEventType::ControlChange, 0, 7, 64, 0}},
          }));
    // The output text carries the new clip's ID and the advanced nextId.
    const std::string splitText = readText(splitOutPath);
    CHECK(splitText.find("\"nextId\": 10,") != std::string::npos);
    CHECK(splitText.find("\"id\": \"c8\"") != std::string::npos);
    CHECK(splitText.find("\"id\": \"n9\"") != std::string::npos);

    const CapturedOutput rightNotes = runCliCapturingBoth(
        {"daw_cli", "notes", splitOutPath.string(), "c8"});
    CHECK(rightNotes.exitCode == 0);
    CHECK(rightNotes.stderrText.empty());
    CHECK(rightNotes.stdoutText ==
          "[{\"id\":\"n9\",\"pitch\":64,\"velocity\":80,\"channel\":2,\"startTick\":0,\"durationTicks\":420}]\n");

    // Step 2: merging c2 and c8 restores the window; the crossing note stays split.
    writeText(mergeCommandsPath, R"({"schema":1,"baseVersion":0,"commands":[
        {"op":"merge_clips","args":{"firstClipId":"c2","secondClipId":"c8"}}
    ]})");
    const CapturedOutput merged = runCliCapturingBoth(
        {"daw_cli", "edit", splitOutPath.string(), mergeCommandsPath.string(),
         mergedOutPath.string()});
    CHECK(merged.exitCode == 0);
    CHECK(merged.stderrText.empty());
    CHECK(merged.stdoutText == "tracks=1 notes=4 controlEvents=2 created=\n");

    const daw::core::Project mergedProject = daw::io::ProjectJson::load(mergedOutPath);
    CHECK(mergedProject.nextId == 10U);  // merging allocates no ID and does not rewind nextId
    CHECK(mergedProject.tracks[0].clips.size() == 1U);
    CHECK(mergedProject.tracks[0].clips[0] ==
          (daw::core::Clip{
              "c2", 0, 1920,
              {
                  daw::core::Note{"n3", 60, 100, 0, 0, 240},
                  daw::core::Note{"n4", 62, 90, 1, 480, 480},
                  daw::core::Note{"n5", 64, 80, 2, 900, 60},
                  daw::core::Note{"n9", 64, 80, 2, 960, 420},
              },
              {
                  daw::core::ControlEvent{"e6", 120, daw::core::ControlEventType::ControlChange, 0, 7, 100, 0},
                  daw::core::ControlEvent{"e7", 960, daw::core::ControlEventType::ControlChange, 0, 7, 64, 0},
              },
          }));
}

TEST_CASE(cliSessionBatchSplitAndMergeClips) {
    const auto dir = tempDir();
    const auto commandsPath = dir / "session_split_merge_commands.json";
    const auto outPath = dir / "session_split_merge_out.json";
    std::filesystem::remove(outPath);
    // split_clip creates c8 and n9 inside the same transaction; merge_clips then resolves
    // the ID allocated earlier in that batch.
    writeText(commandsPath, R"({"schema":1,"baseVersion":0,"commands":[
        {"op":"split_clip","args":{"clipId":"c2","tick":960}},
        {"op":"merge_clips","args":{"firstClipId":"c2","secondClipId":"c8"}}
    ]})");

    const SessionRun run = runSessionText(makeSplitMergeCliProject(),
                                          "batch " + commandsPath.string() + "\n"
                                          "notes c2\n"
                                          "status\n"
                                          "save " + outPath.string() + "\n"
                                          "quit\n");
    CHECK(run.exitCode == 0);
    CHECK(run.errText.empty());
    CHECK(run.factoryCalls == 0);
    CHECK(run.outText ==
          "applied: tracks=1 notes=4 controlEvents=2 created=c8,n9\n"
          "[{\"id\":\"n3\",\"pitch\":60,\"velocity\":100,\"channel\":0,\"startTick\":0,\"durationTicks\":240},"
          "{\"id\":\"n4\",\"pitch\":62,\"velocity\":90,\"channel\":1,\"startTick\":480,\"durationTicks\":480},"
          "{\"id\":\"n5\",\"pitch\":64,\"velocity\":80,\"channel\":2,\"startTick\":900,\"durationTicks\":60},"
          "{\"id\":\"n9\",\"pitch\":64,\"velocity\":80,\"channel\":2,\"startTick\":960,\"durationTicks\":420}]\n"
          "version=1 undoDepth=1 redoDepth=0 tracks=1 clips=1 notes=4 controlEvents=2\n"
          "playback: inactive loop=off metronome=off\n"
          "saved: " + outPath.string() + "\n");

    const daw::core::Project saved = daw::io::ProjectJson::load(outPath);
    CHECK(saved.nextId == 10U);
    CHECK(saved.tracks[0].clips.size() == 1U);
    CHECK(saved.tracks[0].clips[0].lengthTicks == 1920);
    CHECK(saved.tracks[0].clips[0].notes ==
          (std::vector<daw::core::Note>{
              daw::core::Note{"n3", 60, 100, 0, 0, 240},
              daw::core::Note{"n4", 62, 90, 1, 480, 480},
              daw::core::Note{"n5", 64, 80, 2, 900, 60},
              daw::core::Note{"n9", 64, 80, 2, 960, 420},
          }));
    CHECK(saved.tracks[0].clips[0].controlEvents ==
          (std::vector<daw::core::ControlEvent>{
              daw::core::ControlEvent{"e6", 120, daw::core::ControlEventType::ControlChange, 0, 7, 100, 0},
              daw::core::ControlEvent{"e7", 960, daw::core::ControlEventType::ControlChange, 0, 7, 64, 0},
          }));
}

TEST_CASE(cliSessionBatchSplitClipThenInspectRightClip) {
    const auto dir = tempDir();
    const auto commandsPath = dir / "session_split_only_commands.json";
    writeText(commandsPath, R"({"schema":1,"baseVersion":0,"commands":[
        {"op":"split_clip","args":{"clipId":"c2","tick":960}}
    ]})");

    const SessionRun run = runSessionText(makeSplitMergeCliProject(),
                                          "batch " + commandsPath.string() + "\n"
                                          "notes c8\n"
                                          "controls c8\n"
                                          "status\n"
                                          "quit\n");
    CHECK(run.exitCode == 0);
    CHECK(run.errText.empty());
    CHECK(run.factoryCalls == 0);
    CHECK(run.outText ==
          "applied: tracks=1 notes=4 controlEvents=2 created=c8,n9\n"
          "[{\"id\":\"n9\",\"pitch\":64,\"velocity\":80,\"channel\":2,\"startTick\":0,\"durationTicks\":420}]\n"
          "[{\"id\":\"e7\",\"tick\":0,\"type\":\"control_change\",\"channel\":0,\"number\":7,\"value\":64}]\n"
          "version=1 undoDepth=1 redoDepth=0 tracks=1 clips=2 notes=4 controlEvents=2\n"
          "playback: inactive loop=off metronome=off\n");
}

TEST_CASE(cliEditAudioCommandsAndQueryAudioSources) {
    const auto dir = tempDir();
    const auto projectPath = dir / "audio_edit_in.json";
    const auto commandsPath = dir / "audio_commands.json";
    const auto outPath = dir / "audio_edit_out.json";
    const auto outPath2 = dir / "audio_edit_out2.json";
    const auto querySourcesPath = dir / "audio_query_sources.json";
    const auto queryClipPath = dir / "audio_query_clip.json";
    std::filesystem::remove(outPath);
    std::filesystem::remove(outPath2);
    daw::io::ProjectJson::save(makeProject(), projectPath);
    writeText(commandsPath, R"({"schema":1,"baseVersion":0,"commands":[
        {"op":"add_audio_source","args":{"path":"kick.wav","sampleRate":48000,"channels":2,"frameCount":4800}},
        {"op":"add_audio_clip","args":{"trackId":"t1","startTick":480,"lengthTicks":480,"sourceId":"s7","gain":0.5,"fadeInTicks":120,"fadeOutTicks":60,"loopEnabled":true,"loopTicks":240}}
    ]})");

    const CapturedOutput edit = runCliCapturingBoth(
        {"daw_cli", "edit", projectPath.string(), commandsPath.string(), outPath.string()});
    CHECK(edit.exitCode == 0);
    CHECK(edit.stderrText.empty());
    // The edit summary line does not change shape; new IDs appear in created=.
    CHECK(edit.stdoutText == "tracks=1 notes=2 controlEvents=2 created=s7,c8\n");

    const daw::core::Project saved = daw::io::ProjectJson::load(outPath);
    CHECK(saved.nextId == 9U);
    CHECK(saved.audioSources ==
          (std::vector<daw::core::AudioSource>{daw::core::AudioSource{"s7", "kick.wav", 48000, 2, 4800}}));
    CHECK(saved.tracks[0].clips.size() == 2U);
    const daw::core::Clip& audioClip = saved.tracks[0].clips[1];
    CHECK(audioClip.id == "c8");
    CHECK(audioClip.kind == daw::core::ClipKind::Audio);
    CHECK(audioClip.sourceId == "s7");
    CHECK(audioClip.gain == 0.5);
    CHECK(audioClip.fadeInTicks == 120);
    CHECK(audioClip.fadeOutTicks == 60);
    CHECK(audioClip.loopEnabled);
    CHECK(audioClip.loopTicks == 240);

    // The show line is unchanged (no audio count).
    const CapturedOutput show = runCliCapturingBoth({"daw_cli", "show", outPath.string()});
    CHECK(show.exitCode == 0);
    CHECK(show.stderrText.empty());
    CHECK(show.stdoutText == "ppq=960 tracks=1 clips=2 notes=2 controlEvents=2\n");

    writeText(querySourcesPath, R"({"schema":1,"queries":[{"op":"list_audio_sources"}]})");
    const CapturedOutput sources =
        runCliCapturingBoth({"daw_cli", "query", outPath.string(), querySourcesPath.string()});
    CHECK(sources.exitCode == 0);
    CHECK(sources.stderrText.empty());
    CHECK(sources.stdoutText ==
          "[[{\"id\":\"s7\",\"path\":\"kick.wav\",\"sampleRate\":48000,\"channels\":2,\"frameCount\":4800}]]\n");

    writeText(queryClipPath, R"({"schema":1,"queries":[{"op":"get_clip","args":{"clipId":"c8"}}]})");
    const CapturedOutput clip =
        runCliCapturingBoth({"daw_cli", "query", outPath.string(), queryClipPath.string()});
    CHECK(clip.exitCode == 0);
    CHECK(clip.stderrText.empty());
    CHECK(clip.stdoutText ==
          "[{\"id\":\"c8\",\"startTick\":480,\"lengthTicks\":480,\"notes\":[],\"controlEvents\":[],"
          "\"kind\":\"audio\",\"sourceId\":\"s7\",\"sourceOffsetTicks\":0,\"gain\":0.5,"
          "\"fadeInTicks\":120,\"fadeOutTicks\":60,\"loopEnabled\":true,\"loopTicks\":240}]\n");

    // set_audio_clip and set_clip_loop work through a second edit.
    writeText(commandsPath, R"({"schema":1,"baseVersion":0,"commands":[
        {"op":"set_audio_clip","args":{"clipId":"c8","sourceOffsetTicks":60,"gain":0.25}},
        {"op":"set_clip_loop","args":{"clipId":"c8","loopEnabled":false,"loopTicks":0}}
    ]})");
    const CapturedOutput edited = runCliCapturingBoth(
        {"daw_cli", "edit", outPath.string(), commandsPath.string(), outPath2.string()});
    CHECK(edited.exitCode == 0);
    CHECK(edited.stderrText.empty());
    CHECK(edited.stdoutText == "tracks=1 notes=2 controlEvents=2 created=\n");
    const CapturedOutput clipAgain =
        runCliCapturingBoth({"daw_cli", "query", outPath2.string(), queryClipPath.string()});
    CHECK(clipAgain.exitCode == 0);
    CHECK(clipAgain.stderrText.empty());
    CHECK(clipAgain.stdoutText ==
          "[{\"id\":\"c8\",\"startTick\":480,\"lengthTicks\":480,\"notes\":[],\"controlEvents\":[],"
          "\"kind\":\"audio\",\"sourceId\":\"s7\",\"sourceOffsetTicks\":60,\"gain\":0.25,"
          "\"fadeInTicks\":120,\"fadeOutTicks\":60,\"loopEnabled\":false,\"loopTicks\":0}]\n");

    // remove_audio_source is rejected while the audio clip still references the source.
    writeText(commandsPath, R"({"schema":1,"baseVersion":0,"commands":[
        {"op":"remove_audio_source","args":{"sourceId":"s7"}}
    ]})");
    const CapturedOutput rejected = runCliCapturingBoth(
        {"daw_cli", "edit", outPath2.string(), commandsPath.string(),
         (dir / "audio_edit_rejected.json").string()});
    CHECK(rejected.exitCode == 1);
    CHECK(rejected.stdoutText.empty());
    CHECK(rejected.stderrText == "error: audio source 's7' is in use\n");
}

TEST_CASE(cliSessionBatchAudioCommandsAndSave) {
    const auto dir = tempDir();
    const auto commandsPath = dir / "session_audio_commands.json";
    const auto outPath = dir / "session_audio_out.json";
    const auto querySourcesPath = dir / "session_audio_query_sources.json";
    const auto queryClipPath = dir / "session_audio_query_clip.json";
    std::filesystem::remove(outPath);
    writeText(commandsPath, R"({"schema":1,"baseVersion":0,"commands":[
        {"op":"add_audio_source","args":{"path":"snare.wav","sampleRate":44100,"channels":2,"frameCount":22050}},
        {"op":"add_audio_clip","args":{"trackId":"t1","startTick":960,"lengthTicks":480,"sourceId":"s5"}}
    ]})");

    const SessionRun run = runSessionText(makeSessionProject(),
                                          "batch " + commandsPath.string() + "\n"
                                          "status\n"
                                          "save " + outPath.string() + "\n"
                                          "quit\n");
    CHECK(run.exitCode == 0);
    CHECK(run.errText.empty());
    CHECK(run.factoryCalls == 0);
    CHECK(run.outText ==
          "applied: tracks=1 notes=2 controlEvents=0 created=s5,c6\n"
          "version=1 undoDepth=1 redoDepth=0 tracks=1 clips=2 notes=2 controlEvents=0\n"
          "playback: inactive loop=off metronome=off\n"
          "saved: " + outPath.string() + "\n");

    const daw::core::Project saved = daw::io::ProjectJson::load(outPath);
    CHECK(saved.nextId == 7U);
    CHECK(saved.audioSources ==
          (std::vector<daw::core::AudioSource>{daw::core::AudioSource{"s5", "snare.wav", 44100, 2, 22050}}));
    CHECK(saved.tracks[0].clips.size() == 2U);
    const daw::core::Clip& audioClip = saved.tracks[0].clips[1];
    CHECK(audioClip.id == "c6");
    CHECK(audioClip.kind == daw::core::ClipKind::Audio);
    CHECK(audioClip.sourceId == "s5");
    CHECK(audioClip.startTick == 960);
    CHECK(audioClip.lengthTicks == 480);
    CHECK(audioClip.gain == 1.0);
    CHECK(!audioClip.loopEnabled);
    CHECK(audioClip.notes.empty());
    CHECK(audioClip.controlEvents.empty());

    writeText(querySourcesPath, R"({"schema":1,"queries":[{"op":"list_audio_sources"}]})");
    const CapturedOutput sources =
        runCliCapturingBoth({"daw_cli", "query", outPath.string(), querySourcesPath.string()});
    CHECK(sources.exitCode == 0);
    CHECK(sources.stderrText.empty());
    CHECK(sources.stdoutText ==
          "[[{\"id\":\"s5\",\"path\":\"snare.wav\",\"sampleRate\":44100,\"channels\":2,\"frameCount\":22050}]]\n");

    writeText(queryClipPath, R"({"schema":1,"queries":[{"op":"get_clip","args":{"clipId":"c6"}}]})");
    const CapturedOutput clip =
        runCliCapturingBoth({"daw_cli", "query", outPath.string(), queryClipPath.string()});
    CHECK(clip.exitCode == 0);
    CHECK(clip.stderrText.empty());
    CHECK(clip.stdoutText ==
          "[{\"id\":\"c6\",\"startTick\":960,\"lengthTicks\":480,\"notes\":[],\"controlEvents\":[],"
          "\"kind\":\"audio\",\"sourceId\":\"s5\",\"sourceOffsetTicks\":0,\"gain\":1.0,"
          "\"fadeInTicks\":0,\"fadeOutTicks\":0,\"loopEnabled\":false,\"loopTicks\":0}]\n");
}
// ---------------------------------------------------------------------------------------
// v0.8.0 O-6: render/play/session read referenced audio sources through WavReader and
// pass an AudioSourceTable to buildRenderSnapshot (docs/requirements.md FR-5).
// ---------------------------------------------------------------------------------------

namespace {

// 4 frames of constant 0.5 (L=R) at 48000 Hz; WavWriter encodes 0.5f as 16384.
void writeToneWav(const std::filesystem::path& path) {
    const float samples[8] = {0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f};
    daw::io::WavWriter::save(path, samples, 4, daw::io::WavFormat{48000, 2, 16});
}

std::int16_t leI16At(const std::vector<std::uint8_t>& bytes, std::size_t offset) {
    const std::uint16_t raw = static_cast<std::uint16_t>(
        static_cast<std::uint16_t>(bytes[offset]) |
        static_cast<std::uint16_t>(static_cast<std::uint16_t>(bytes[offset + 1]) << 8));
    return static_cast<std::int16_t>(raw);
}

// Checks a render of the 4-frame tone source: the first 4 frames carry expectedValue on
// both channels and every later frame is silent.
void checkToneRenderPcm(const std::filesystem::path& wavPath, std::size_t frameCount,
                        std::int16_t expectedValue) {
    const std::vector<std::uint8_t> bytes = readBytes(wavPath);
    CHECK(bytes.size() == 44U + frameCount * 4U);
    CHECK(leU32At(bytes, 40) == static_cast<std::uint32_t>(frameCount * 4U));
    for (std::size_t frame = 0; frame < 4U; ++frame) {
        CHECK(leI16At(bytes, 44U + frame * 4U) == expectedValue);
        CHECK(leI16At(bytes, 46U + frame * 4U) == expectedValue);
    }
    for (std::size_t frame = 4U; frame < frameCount; ++frame) {
        CHECK(leI16At(bytes, 44U + frame * 4U) == 0);
        CHECK(leI16At(bytes, 46U + frame * 4U) == 0);
    }
}

// 120 BPM, track t1 with audio clip c2 (start 0, length 4 ticks = 100 frames at 48 kHz)
// referencing source s3 (audioSources entry s3, path sourcePath, 48000/2/sourceFrames).
daw::core::Project makeAudioClipProject(const std::string& sourcePath,
                                        std::uint64_t sourceFrames = 4,
                                        double gain = 1.0) {
    daw::core::Project project;
    project.tempoMap = {daw::core::TempoEvent{0, 500000}};
    project.timeSignatures = {daw::core::TimeSignatureEvent{0, 4, 4}};
    project.audioSources = {
        daw::core::AudioSource{"s3", sourcePath, 48000, 2, sourceFrames}};
    daw::core::Track track;
    track.id = "t1";
    track.name = "Audio";
    daw::core::Clip clip;
    clip.id = "c2";
    clip.startTick = 0;
    clip.lengthTicks = 4;
    clip.kind = daw::core::ClipKind::Audio;
    clip.sourceId = "s3";
    clip.gain = gain;
    track.clips = {clip};
    project.tracks = {track};
    project.nextId = 4;
    return project;
}

// 120 BPM, sampler track t1 ("builtin.sampler"/"s3") with MIDI clip c2 holding note n4
// (pitch 60, velocity 127, tick 0, duration 4 ticks = 100 frames) and source s3.
daw::core::Project makeSamplerAudioProject(const std::string& sourcePath) {
    daw::core::Project project;
    project.tempoMap = {daw::core::TempoEvent{0, 500000}};
    project.timeSignatures = {daw::core::TimeSignatureEvent{0, 4, 4}};
    project.audioSources = {
        daw::core::AudioSource{"s3", sourcePath, 48000, 2, 4}};
    daw::core::Track track;
    track.id = "t1";
    track.name = "Sampler";
    track.instrument = daw::core::Instrument{"builtin.sampler", "s3"};
    daw::core::Clip clip;
    clip.id = "c2";
    clip.startTick = 0;
    clip.lengthTicks = 4;
    clip.notes = {daw::core::Note{"n4", 60, 127, 0, 0, 4}};
    track.clips = {clip};
    project.tracks = {track};
    project.nextId = 5;
    return project;
}

}  // namespace

TEST_CASE(cliRenderAudioClipReadsRelativeSource) {
    const auto dir = tempDir() / "audio_cli_93_relative";
    std::filesystem::create_directories(dir);
    // The project lives in its own temp directory, distinct from the process CWD, so a
    // relative AudioSource.path only resolves if it is anchored at the project directory.
    CHECK(dir != std::filesystem::current_path());
    const auto wavPath = dir / "tone.wav";
    const auto projectPath = dir / "audio_clip.json";
    const auto outPath = dir / "audio_clip.wav";
    std::filesystem::remove(outPath);
    writeToneWav(wavPath);
    daw::io::ProjectJson::save(makeAudioClipProject("tone.wav"), projectPath);

    const CapturedOutput run =
        runCliCapturingBoth({"daw_cli", "render", projectPath.string(), outPath.string()});
    CHECK(run.exitCode == 0);
    CHECK(run.stderrText.empty());
    CHECK(run.stdoutText ==
          "rendered: sampleRate=48000 channels=2 frames=100 duration=0.002s\n");
    checkWavHeader(outPath, 100);
    checkToneRenderPcm(outPath, 100, 16384);

    // Clip gain 0.5 halves the output samples: 0.5 (source) * 0.5 (gain) -> 8192.
    const auto scaledProjectPath = dir / "audio_clip_half.json";
    const auto scaledOutPath = dir / "audio_clip_half.wav";
    std::filesystem::remove(scaledOutPath);
    daw::io::ProjectJson::save(makeAudioClipProject("tone.wav", 4, 0.5), scaledProjectPath);
    const CapturedOutput scaled = runCliCapturingBoth(
        {"daw_cli", "render", scaledProjectPath.string(), scaledOutPath.string()});
    CHECK(scaled.exitCode == 0);
    CHECK(scaled.stderrText.empty());
    CHECK(scaled.stdoutText ==
          "rendered: sampleRate=48000 channels=2 frames=100 duration=0.002s\n");
    checkToneRenderPcm(scaledOutPath, 100, 8192);
}

TEST_CASE(cliRenderSamplerTrackReadsAudioSource) {
    const auto dir = tempDir() / "audio_cli_93_sampler";
    std::filesystem::create_directories(dir);
    const auto projectPath = dir / "sampler.json";
    const auto outPath = dir / "sampler.wav";
    std::filesystem::remove(outPath);
    writeToneWav(dir / "tone.wav");
    daw::io::ProjectJson::save(makeSamplerAudioProject("tone.wav"), projectPath);

    const CapturedOutput run =
        runCliCapturingBoth({"daw_cli", "render", projectPath.string(), outPath.string()});
    CHECK(run.exitCode == 0);
    CHECK(run.stderrText.empty());
    CHECK(run.stdoutText ==
          "rendered: sampleRate=48000 channels=2 frames=100 duration=0.002s\n");
    checkWavHeader(outPath, 100);
    // Sampler root pitch 60 -> step 1.0; velocity 127 -> amplitude 0.1:
    // 16384/32767 * 0.1 -> 0.0500015f -> 1638 in 16-bit PCM.
    checkToneRenderPcm(outPath, 100, 1638);
}

TEST_CASE(cliRenderIgnoresUnreferencedAudioSources) {
    const auto dir = tempDir() / "audio_cli_93_unreferenced";
    std::filesystem::create_directories(dir);
    const auto missingPath = dir / "missing_unreferenced_93.wav";
    std::filesystem::remove(missingPath);

    // Baseline MIDI project without audio sources.
    const auto baseProjectPath = dir / "baseline.json";
    const auto baseOutPath = dir / "baseline.wav";
    std::filesystem::remove(baseOutPath);
    daw::io::ProjectJson::save(makeRenderExampleProject(), baseProjectPath);
    const CapturedOutput base = runCliCapturingBoth(
        {"daw_cli", "render", baseProjectPath.string(), baseOutPath.string()});
    CHECK(base.exitCode == 0);
    CHECK(base.stderrText.empty());

    // Same project plus an unreferenced source whose file does not exist: never read,
    // so the render succeeds and is byte-identical to the baseline.
    daw::core::Project withUnreferenced = makeRenderExampleProject();
    withUnreferenced.audioSources = {
        daw::core::AudioSource{"s4", "missing_unreferenced_93.wav", 48000, 2, 4}};
    withUnreferenced.nextId = 5;
    const auto unrefProjectPath = dir / "unreferenced.json";
    const auto unrefOutPath = dir / "unreferenced.wav";
    std::filesystem::remove(unrefOutPath);
    daw::io::ProjectJson::save(withUnreferenced, unrefProjectPath);
    const CapturedOutput unref = runCliCapturingBoth(
        {"daw_cli", "render", unrefProjectPath.string(), unrefOutPath.string()});
    CHECK(unref.exitCode == 0);
    CHECK(unref.stderrText.empty());
    CHECK(unref.stdoutText == base.stdoutText);
    CHECK(readBytes(unrefOutPath) == readBytes(baseOutPath));

    // Referenced source loaded while a second, unreferenced source is missing: only the
    // referenced source is read and the render still succeeds.
    writeToneWav(dir / "tone.wav");
    daw::core::Project clipProject = makeAudioClipProject("tone.wav");
    clipProject.audioSources.push_back(
        daw::core::AudioSource{"s4", "missing_unreferenced_93.wav", 48000, 2, 4});
    clipProject.nextId = 5;
    const auto clipProjectPath = dir / "clip_with_unreferenced.json";
    const auto clipOutPath = dir / "clip_with_unreferenced.wav";
    std::filesystem::remove(clipOutPath);
    daw::io::ProjectJson::save(clipProject, clipProjectPath);
    const CapturedOutput clip = runCliCapturingBoth(
        {"daw_cli", "render", clipProjectPath.string(), clipOutPath.string()});
    CHECK(clip.exitCode == 0);
    CHECK(clip.stderrText.empty());
    CHECK(clip.stdoutText ==
          "rendered: sampleRate=48000 channels=2 frames=100 duration=0.002s\n");
    checkToneRenderPcm(clipOutPath, 100, 16384);
}

TEST_CASE(cliRenderRejectsMissingOrMismatchedAudioSource) {
    const auto dir = tempDir() / "audio_cli_93_errors";
    std::filesystem::create_directories(dir);
    writeToneWav(dir / "tone.wav");

    // Missing source file: WAV error, exit 1, no output WAV written.
    const auto missingProjectPath = dir / "missing_source.json";
    const auto missingOutPath = dir / "missing_source.wav";
    std::filesystem::remove(missingOutPath);
    daw::io::ProjectJson::save(makeAudioClipProject("missing_93.wav"), missingProjectPath);
    const CapturedOutput missing = runCliCapturingBoth(
        {"daw_cli", "render", missingProjectPath.string(), missingOutPath.string()});
    const std::filesystem::path resolvedMissing = dir / "missing_93.wav";
    CHECK(missing.exitCode == 1);
    CHECK(missing.stdoutText.empty());
    CHECK(missing.stderrText ==
          "error: WAV: cannot open file: " + resolvedMissing.string() + "\n");
    CHECK(!std::filesystem::exists(missingOutPath));

    // WAV has 4 frames but the AudioSource metadata says 5: owned by the snapshot layer.
    const auto mismatchProjectPath = dir / "mismatch_source.json";
    const auto mismatchOutPath = dir / "mismatch_source.wav";
    std::filesystem::remove(mismatchOutPath);
    daw::io::ProjectJson::save(makeAudioClipProject("tone.wav", 5), mismatchProjectPath);
    const CapturedOutput mismatch = runCliCapturingBoth(
        {"daw_cli", "render", mismatchProjectPath.string(), mismatchOutPath.string()});
    CHECK(mismatch.exitCode == 1);
    CHECK(mismatch.stdoutText.empty());
    CHECK(mismatch.stderrText ==
          "error: render snapshot: audio data for 's3' does not match the project\n");
    CHECK(!std::filesystem::exists(mismatchOutPath));
}

TEST_CASE(cliPlayRejectsAudioSourceErrorsBeforeOpeningDevice) {
    const auto dir = tempDir() / "audio_cli_93_play_errors";
    std::filesystem::create_directories(dir);
    writeToneWav(dir / "tone.wav");

    // Missing relative source fails while loading sources, before createDefaultAudioDevice.
    const auto missingProjectPath = dir / "play_missing_source.json";
    daw::io::ProjectJson::save(makeAudioClipProject("missing_play_93.wav"), missingProjectPath);
    const std::filesystem::path resolvedMissing = dir / "missing_play_93.wav";
    const CapturedOutput missing =
        runCliCapturingBoth({"daw_cli", "play", missingProjectPath.string()});
    CHECK(missing.exitCode == 1);
    CHECK(missing.stdoutText.empty());
    CHECK(missing.stderrText ==
          "error: WAV: cannot open file: " + resolvedMissing.string() + "\n");

    // Metadata mismatch likewise fails before any device is opened.
    const auto mismatchProjectPath = dir / "play_mismatch_source.json";
    daw::io::ProjectJson::save(makeAudioClipProject("tone.wav", 5), mismatchProjectPath);
    const CapturedOutput mismatch =
        runCliCapturingBoth({"daw_cli", "play", mismatchProjectPath.string()});
    CHECK(mismatch.exitCode == 1);
    CHECK(mismatch.stdoutText.empty());
    CHECK(mismatch.stderrText ==
          "error: render snapshot: audio data for 's3' does not match the project\n");
}

TEST_CASE(cliSessionPlayAndRefreshReadAudioSources) {
    const auto dir = tempDir() / "audio_cli_93_session";
    std::filesystem::create_directories(dir);
    const auto wavPath = dir / "session_tone.wav";
    writeToneWav(wavPath);
    CHECK(wavPath.is_absolute());

    // Session paths are used as-is when absolute (runSession has no project path).
    const daw::core::Project project = makeAudioClipProject(wavPath.string());
    const auto firstBatch = writePlaybackBatch(
        dir, "audio_93_batch1.json", 0,
        R"({"op":"set_track_name","args":{"trackId":"t1","name":"Renamed"}})");
    const auto secondBatch = writePlaybackBatch(
        dir, "audio_93_batch2.json", 1,
        R"({"op":"set_track_name","args":{"trackId":"t1","name":"RenamedAgain"}})");

    PlaybackDeviceFactory factory;
    // Before line 2 (second batch) the WAV is deleted, so refreshSnapshot fails.
    const PlaybackRun run = runPlayback(
        project,
        "play\n"
        "batch " + firstBatch.string() + "\n"
        "batch " + secondBatch.string() + "\n"
        "status\n"
        "stop\n",
        factory.make(),
        [&](std::size_t index, std::string&, std::string&) {
            if (index != 2) return;
            std::error_code error;
            std::filesystem::remove(wavPath, error);
            CHECK(!std::filesystem::exists(wavPath));
        });
    CHECK(run.exitCode == 0);
    CHECK(factory.calls == 1);
    CHECK(factory.stats.size() == 1U);
    CHECK(factory.latestStats().startCalls == 1);
    CHECK(factory.latestStats().stopCalls == 1);
    CHECK(run.outText ==
          "playing: frames=100 sampleRate=48000\n"
          "applied: tracks=1 notes=0 controlEvents=0 created=\n"
          "snapshot: updated\n"
          "applied: tracks=1 notes=0 controlEvents=0 created=\n"
          "version=2 undoDepth=2 redoDepth=0 tracks=1 clips=1 notes=0 controlEvents=0\n"
          "playback: active position=0/100 frames loop=off metronome=off\n"
          "stopped\n");
    CHECK(run.errText == "error: snapshot: WAV: cannot open file: " + wavPath.string() + "\n");
}

TEST_CASE(cliSessionPlayMissingAudioSourceStaysInactive) {
    const auto dir = tempDir() / "audio_cli_93_session_missing";
    std::filesystem::create_directories(dir);
    const auto missingPath = dir / "missing_session_93.wav";
    std::filesystem::remove(missingPath);
    CHECK(missingPath.is_absolute());

    const daw::core::Project project = makeAudioClipProject(missingPath.string());
    PlaybackDeviceFactory factory;
    const PlaybackRun run = runPlayback(project, "play\nstatus\n", factory.make());
    CHECK(run.exitCode == 0);
    CHECK(factory.calls == 1);
    CHECK(factory.stats.size() == 1U);
    CHECK(factory.latestStats().startCalls == 0);
    CHECK(factory.latestStats().stopCalls == 1);
    CHECK(run.outText ==
          "version=0 undoDepth=0 redoDepth=0 tracks=1 clips=1 notes=0 controlEvents=0\n"
          "playback: inactive loop=off metronome=off\n");
    CHECK(run.errText ==
          "error: WAV: cannot open file: " + missingPath.string() + "\n");
}

TEST_CASE(cliEditEffectCommandsAndQueryGetTrack) {
    const auto dir = tempDir();
    const auto projectPath = dir / "effect_edit_in.json";
    const auto commandsPath = dir / "effect_commands.json";
    const auto outPath = dir / "effect_edit_out.json";
    const auto outPath2 = dir / "effect_edit_out2.json";
    const auto queryPath = dir / "effect_query_track.json";
    std::filesystem::remove(outPath);
    std::filesystem::remove(outPath2);
    daw::io::ProjectJson::save(makeProject(), projectPath);
    writeText(commandsPath, R"({"schema":1,"baseVersion":0,"commands":[
        {"op":"add_effect","args":{"trackId":"t1","kind":"eq","parameters":[{"name":"lowGainDb","value":3.0}]}},
        {"op":"add_effect","args":{"trackId":"t1","kind":"delay"}},
        {"op":"set_effect_param","args":{"effectId":"f7","name":"highGainDb","value":6.0}},
        {"op":"move_effect","args":{"effectId":"f8","index":0}},
        {"op":"set_effect_enabled","args":{"effectId":"f8","enabled":false}}
    ]})");

    const CapturedOutput edit = runCliCapturingBoth(
        {"daw_cli", "edit", projectPath.string(), commandsPath.string(), outPath.string()});
    CHECK(edit.exitCode == 0);
    CHECK(edit.stderrText.empty());
    // The edit summary line shape is unchanged; new effect IDs appear in created=.
    CHECK(edit.stdoutText == "tracks=1 notes=2 controlEvents=2 created=f7,f8\n");

    const std::string savedText = readText(outPath);
    CHECK(savedText.find("\"effects\": [") != std::string::npos);
    CHECK(savedText.find("\"kind\": \"eq\"") != std::string::npos);
    CHECK(savedText.find("\"kind\": \"delay\"") != std::string::npos);
    CHECK(savedText.find("{ \"name\": \"highGainDb\", \"value\": 6.0 }") != std::string::npos);
    CHECK(savedText.find("{ \"name\": \"lowGainDb\", \"value\": 3.0 }") != std::string::npos);
    CHECK(savedText.find("\"enabled\": false") != std::string::npos);
    // move_effect put the bypassed delay before the eq in the saved file.
    const std::size_t delayPos = savedText.find("\"kind\": \"delay\"");
    const std::size_t eqPos = savedText.find("\"kind\": \"eq\"");
    CHECK(delayPos < eqPos);

    const daw::core::Project saved = daw::io::ProjectJson::load(outPath);
    CHECK(saved.nextId == 9U);
    CHECK(saved.tracks[0].effects.size() == 2U);
    CHECK(saved.tracks[0].effects[0].id == "f8");
    CHECK(saved.tracks[0].effects[0].kind == daw::core::EffectKind::Delay);
    CHECK(!saved.tracks[0].effects[0].enabled);
    CHECK(saved.tracks[0].effects[1].id == "f7");
    CHECK(saved.tracks[0].effects[1].kind == daw::core::EffectKind::Eq);
    CHECK(saved.tracks[0].effects[1].enabled);
    CHECK(saved.tracks[0].effects[1].parameters[1].name == "highGainDb");
    CHECK(saved.tracks[0].effects[1].parameters[1].value == 6.0);

    writeText(queryPath, R"({"schema":1,"queries":[{"op":"get_track","args":{"trackId":"t1"}}]})");
    const CapturedOutput query =
        runCliCapturingBoth({"daw_cli", "query", outPath.string(), queryPath.string()});
    CHECK(query.exitCode == 0);
    CHECK(query.stderrText.empty());
    const std::string expectedQuery =
        "[{\"id\":\"t1\",\"name\":\"Piano\",\"channel\":0,\"gain\":1.0,\"pan\":0.0,\"mute\":false,"
        "\"solo\":false,\"route\":\"master\",\"instrument\":{\"id\":\"builtin.synth\","
        "\"preset\":\"default\"},\"effects\":["
        "{\"id\":\"f8\",\"kind\":\"delay\",\"enabled\":false,\"parameters\":["
        "{\"name\":\"delayMs\",\"value\":250.0},{\"name\":\"feedback\",\"value\":0.3},"
        "{\"name\":\"mix\",\"value\":0.5}]},"
        "{\"id\":\"f7\",\"kind\":\"eq\",\"enabled\":true,\"parameters\":["
        "{\"name\":\"highFreqHz\",\"value\":6000.0},{\"name\":\"highGainDb\",\"value\":6.0},"
        "{\"name\":\"lowFreqHz\",\"value\":120.0},{\"name\":\"lowGainDb\",\"value\":3.0},"
        "{\"name\":\"midFreqHz\",\"value\":1000.0},{\"name\":\"midGainDb\",\"value\":0.0},"
        "{\"name\":\"midQ\",\"value\":0.70710678}]}],"
        "\"clips\":[{\"id\":\"c2\",\"startTick\":0,\"lengthTicks\":480,"
        "\"notes\":[{\"id\":\"n3\",\"pitch\":60,\"velocity\":100,\"channel\":0,\"startTick\":0,\"durationTicks\":240},"
        "{\"id\":\"n4\",\"pitch\":64,\"velocity\":90,\"channel\":0,\"startTick\":240,\"durationTicks\":120}],"
        "\"controlEvents\":["
        "{\"id\":\"e5\",\"tick\":0,\"type\":\"control_change\",\"channel\":0,\"number\":7,\"value\":100},"
        "{\"id\":\"e6\",\"tick\":10,\"type\":\"program_change\",\"channel\":0,\"program\":3}],"
        "\"kind\":\"midi\",\"sourceId\":\"\",\"sourceOffsetTicks\":0,\"gain\":1.0,"
        "\"fadeInTicks\":0,\"fadeOutTicks\":0,\"loopEnabled\":false,\"loopTicks\":0}],"
        "\"automation\":[]}]\n";
    CHECK(query.stdoutText == expectedQuery);

    // A second edit removes the delay; the query output follows.
    writeText(commandsPath, R"({"schema":1,"baseVersion":0,"commands":[
        {"op":"remove_effect","args":{"effectId":"f8"}}
    ]})");
    const CapturedOutput removed = runCliCapturingBoth(
        {"daw_cli", "edit", outPath.string(), commandsPath.string(), outPath2.string()});
    CHECK(removed.exitCode == 0);
    CHECK(removed.stderrText.empty());
    CHECK(removed.stdoutText == "tracks=1 notes=2 controlEvents=2 created=\n");
    const CapturedOutput queryAgain =
        runCliCapturingBoth({"daw_cli", "query", outPath2.string(), queryPath.string()});
    CHECK(queryAgain.exitCode == 0);
    CHECK(queryAgain.stderrText.empty());
    CHECK(queryAgain.stdoutText.find("\"effects\":[{\"id\":\"f7\"") != std::string::npos);
    CHECK(queryAgain.stdoutText.find("f8") == std::string::npos);
    // The show line stays unchanged (no effect count).
    const CapturedOutput show = runCliCapturingBoth({"daw_cli", "show", outPath2.string()});
    CHECK(show.exitCode == 0);
    CHECK(show.stderrText.empty());
    CHECK(show.stdoutText == "ppq=960 tracks=1 clips=1 notes=2 controlEvents=2\n");
}

TEST_CASE(cliSessionBatchEffectCommands) {
    const auto dir = tempDir();
    const auto commandsPath = dir / "session_effect_commands.json";
    const auto outPath = dir / "session_effect_out.json";
    const auto queryPath = dir / "session_effect_query.json";
    std::filesystem::remove(outPath);
    writeText(commandsPath, R"({"schema":1,"baseVersion":0,"commands":[
        {"op":"add_effect","args":{"trackId":"t1","kind":"eq"}},
        {"op":"set_effect_param","args":{"effectId":"f5","name":"lowGainDb","value":3.0}},
        {"op":"move_effect","args":{"effectId":"f5","index":0}}
    ]})");

    const SessionRun run = runSessionText(makeSessionProject(),
                                          "batch " + commandsPath.string() + "\n"
                                          "status\n"
                                          "save " + outPath.string() + "\n"
                                          "quit\n");
    CHECK(run.exitCode == 0);
    CHECK(run.errText.empty());
    CHECK(run.factoryCalls == 0);
    CHECK(run.outText ==
          "applied: tracks=1 notes=2 controlEvents=0 created=f5\n"
          "version=1 undoDepth=1 redoDepth=0 tracks=1 clips=1 notes=2 controlEvents=0\n"
          "playback: inactive loop=off metronome=off\n"
          "saved: " + outPath.string() + "\n");

    const daw::core::Project saved = daw::io::ProjectJson::load(outPath);
    CHECK(saved.nextId == 6U);
    CHECK(saved.tracks[0].effects.size() == 1U);
    CHECK(saved.tracks[0].effects[0].id == "f5");
    CHECK(saved.tracks[0].effects[0].kind == daw::core::EffectKind::Eq);
    CHECK(saved.tracks[0].effects[0].enabled);
    CHECK(saved.tracks[0].effects[0].parameters[3].name == "lowGainDb");
    CHECK(saved.tracks[0].effects[0].parameters[3].value == 3.0);

    writeText(queryPath, R"({"schema":1,"queries":[{"op":"get_track","args":{"trackId":"t1"}}]})");
    const CapturedOutput query =
        runCliCapturingBoth({"daw_cli", "query", outPath.string(), queryPath.string()});
    CHECK(query.exitCode == 0);
    CHECK(query.stderrText.empty());
    CHECK(query.stdoutText.find(
              "\"instrument\":{\"id\":\"builtin.synth\",\"preset\":\"default\"},\"effects\":[{") !=
          std::string::npos);
    CHECK(query.stdoutText.find("\"id\":\"f5\",\"kind\":\"eq\",\"enabled\":true,\"parameters\":[{") !=
          std::string::npos);
    CHECK(query.stdoutText.find("{\"name\":\"lowGainDb\",\"value\":3.0}") != std::string::npos);
}

TEST_CASE(cliEditEffectErrorsDoNotWriteOutput) {
    const auto dir = tempDir();
    const auto projectPath = dir / "effect_error_in.json";
    const auto commandsPath = dir / "effect_error_commands.json";
    const auto outPath = dir / "effect_error_out.json";
    daw::io::ProjectJson::save(makeProject(), projectPath);

    // Unknown kind is reported by core through the edit command.
    std::filesystem::remove(outPath);
    writeText(commandsPath, R"({"schema":1,"baseVersion":0,"commands":[
        {"op":"add_effect","args":{"trackId":"t1","kind":"flanger"}}
    ]})");
    CapturedOutput unknownKind = runCliCapturingBoth(
        {"daw_cli", "edit", projectPath.string(), commandsPath.string(), outPath.string()});
    CHECK(unknownKind.exitCode != 0);
    CHECK(unknownKind.stdoutText.empty());
    CHECK(unknownKind.stderrText == "error: unknown effect kind 'flanger'\n");
    CHECK(!std::filesystem::exists(outPath));

    // Out-of-range parameter value.
    std::filesystem::remove(outPath);
    writeText(commandsPath, R"({"schema":1,"baseVersion":0,"commands":[
        {"op":"add_effect","args":{"trackId":"t1","kind":"eq"}},
        {"op":"set_effect_param","args":{"effectId":"f7","name":"lowGainDb","value":99.0}}
    ]})");
    CapturedOutput outOfRange = runCliCapturingBoth(
        {"daw_cli", "edit", projectPath.string(), commandsPath.string(), outPath.string()});
    CHECK(outOfRange.exitCode != 0);
    CHECK(outOfRange.stdoutText.empty());
    CHECK(outOfRange.stderrText == "error: effect parameter 'lowGainDb' out of range -18..18\n");
    CHECK(!std::filesystem::exists(outPath));

    // Unknown effect ID.
    std::filesystem::remove(outPath);
    writeText(commandsPath, R"({"schema":1,"baseVersion":0,"commands":[
        {"op":"set_effect_param","args":{"effectId":"f99","name":"lowGainDb","value":1.0}}
    ]})");
    CapturedOutput unknownEffect = runCliCapturingBoth(
        {"daw_cli", "edit", projectPath.string(), commandsPath.string(), outPath.string()});
    CHECK(unknownEffect.exitCode != 0);
    CHECK(unknownEffect.stdoutText.empty());
    CHECK(unknownEffect.stderrText == "error: effect 'f99' does not exist\n");
    CHECK(!std::filesystem::exists(outPath));

    // Parse-time errors (non-string kind) also fail without writing output.
    writeText(commandsPath, R"({"schema":1,"baseVersion":0,"commands":[
        {"op":"add_effect","args":{"trackId":"t1","kind":5}}
    ]})");
    CapturedOutput badType = runCliCapturingBoth(
        {"daw_cli", "edit", projectPath.string(), commandsPath.string(), outPath.string()});
    CHECK(badType.exitCode != 0);
    CHECK(badType.stdoutText.empty());
    CHECK(badType.stderrText == "error: Command JSON: commands[0].args.kind must be a string\n");
    CHECK(!std::filesystem::exists(outPath));
}

TEST_CASE(cliDirectoryTargetsReportConsistentErrors) {
    const auto dir = tempDir() / "directory_targets";
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
    std::filesystem::create_directories(dir);

    const auto projectPath = dir / "valid_project.json";
    daw::io::ProjectJson::save(makeProject(), projectPath);
    const auto commandsPath = dir / "valid_commands.json";
    writeText(commandsPath, R"({"schema":1,"baseVersion":0,"commands":[]})");

    // A directory used as a write target must fail, stay intact, and leave no .tmp behind.
    const auto jsonOutDir = dir / "json_out_dir";
    std::filesystem::create_directories(jsonOutDir);
    const std::string jsonOutDirString = jsonOutDir.string();
    const CapturedOutput jsonOut = runCliCapturingBoth(
        {"daw_cli", "json2midi", projectPath.string(), jsonOutDirString});
    CHECK(jsonOut.exitCode == 1);
    CHECK(jsonOut.stdoutText.empty());
    CHECK(jsonOut.stderrText == "error: output path is a directory: " + jsonOutDirString + "\n");
    CHECK(std::filesystem::is_directory(jsonOutDir));
    CHECK(std::filesystem::is_empty(jsonOutDir));
    CHECK(!std::filesystem::exists(std::filesystem::path(jsonOutDirString + ".tmp")));

    const auto editOutDir = dir / "edit_out_dir";
    std::filesystem::create_directories(editOutDir);
    const std::string editOutDirString = editOutDir.string();
    const CapturedOutput editOut = runCliCapturingBoth(
        {"daw_cli", "edit", projectPath.string(), commandsPath.string(), editOutDirString});
    CHECK(editOut.exitCode == 1);
    CHECK(editOut.stdoutText.empty());
    CHECK(editOut.stderrText ==
          "error: Project JSON: output path is a directory: " + editOutDirString + "\n");
    CHECK(std::filesystem::is_directory(editOutDir));
    CHECK(std::filesystem::is_empty(editOutDir));
    CHECK(!std::filesystem::exists(std::filesystem::path(editOutDirString + ".tmp")));

    // A directory used as an input file path reports the same message as a missing file.
    const auto queryDir = dir / "query_dir";
    std::filesystem::create_directories(queryDir);
    const std::string queryDirString = queryDir.string();
    const CapturedOutput queryRun = runCliCapturingBoth(
        {"daw_cli", "query", projectPath.string(), queryDirString});
    CHECK(queryRun.exitCode == 1);
    CHECK(queryRun.stdoutText.empty());
    CHECK(queryRun.stderrText == "error: cannot open file: " + queryDirString + "\n");

    const auto showDir = dir / "show_dir.json";
    std::filesystem::create_directories(showDir);
    const std::string showDirString = showDir.string();
    const CapturedOutput showRun = runCliCapturingBoth({"daw_cli", "show", showDirString});
    CHECK(showRun.exitCode == 1);
    CHECK(showRun.stdoutText.empty());
    CHECK(showRun.stderrText == "error: Project JSON: cannot open file: " + showDirString + "\n");

    const auto midiOut = dir / "midi_out.json";
    std::filesystem::remove(midiOut);
    const auto midiInDir = dir / "midi_in_dir";
    std::filesystem::create_directories(midiInDir);
    const std::string midiInDirString = midiInDir.string();
    const CapturedOutput midiRun = runCliCapturingBoth(
        {"daw_cli", "midi2json", midiInDirString, midiOut.string()});
    CHECK(midiRun.exitCode == 1);
    CHECK(midiRun.stdoutText.empty());
    CHECK(midiRun.stderrText == "error: SMF: cannot open file: " + midiInDirString + "\n");
    CHECK(!std::filesystem::exists(midiOut));

    const auto editInDir = dir / "edit_in_dir";
    std::filesystem::create_directories(editInDir);
    const std::string editInDirString = editInDir.string();
    std::filesystem::remove(midiOut);
    const CapturedOutput editInRun = runCliCapturingBoth(
        {"daw_cli", "edit", editInDirString, commandsPath.string(), midiOut.string()});
    CHECK(editInRun.exitCode == 1);
    CHECK(editInRun.stdoutText.empty());
    CHECK(editInRun.stderrText == "error: Project JSON: cannot open file: " + editInDirString + "\n");
    CHECK(!std::filesystem::exists(midiOut));
}

// ---------------------------------------------------------------------------------------
// V-4 (docs/requirements.md v0.9.1 FR-6, docs/data-models.md 16.6): runPlay waits on
// device->running() as well as finished()/seconds and is callable with a test device.
// ---------------------------------------------------------------------------------------
#include <chrono>

namespace {

struct RunPlayResult {
    int exitCode = -1;
    std::string outText;
    std::string errText;
};

// Redirects std::cout/std::cerr for the duration of runPlay (which writes to the process
// streams like playProject did) so the summary and error lines can be asserted.
RunPlayResult runPlayCapturingBoth(const std::filesystem::path& projectPath, bool hasSeconds,
                                   double seconds, daw::cli::AudioDeviceFactory deviceFactory) {
    std::ostringstream out;
    std::ostringstream err;
    std::streambuf* originalOut = std::cout.rdbuf(out.rdbuf());
    std::streambuf* originalErr = std::cerr.rdbuf(err.rdbuf());
    int exitCode = -1;
    try {
        exitCode = daw::cli::runPlay(projectPath, hasSeconds, seconds, std::move(deviceFactory));
    } catch (...) {
        std::cout.rdbuf(originalOut);
        std::cerr.rdbuf(originalErr);
        throw;
    }
    std::cout.rdbuf(originalOut);
    std::cerr.rdbuf(originalErr);
    return RunPlayResult{exitCode, out.str(), err.str()};
}

// Counts lifecycle calls outside the device object: runPlay destroys the device before
// returning, so counters stored on the device itself are unreadable afterwards.
struct RunPlayDeviceStats {
    int startCalls = 0;
    int stopCalls = 0;
    int runningQueries = 0;
};

// Device whose audio thread "exits on an error": running() returns true for
// retireAfterQueries queries, then turns false (negative keeps it running forever). It
// never invokes the render callback, so the session never finishes on its own.
// running() is const noexcept, so the query counter is mutable.
class ExitingTestDevice final : public daw::platform::AudioDevice {
public:
    ExitingTestDevice(daw::platform::AudioDeviceInfo info, int retireAfterQueries,
                      RunPlayDeviceStats* stats, bool failStart = false)
        : info_(info),
          remainingQueries_(retireAfterQueries),
          stats_(stats),
          failStart_(failStart) {}

    daw::platform::AudioDeviceInfo info() const noexcept override { return info_; }

    bool running() const noexcept override {
        if (!running_) return false;
        ++stats_->runningQueries;
        if (remainingQueries_ < 0) return true;
        if (remainingQueries_ == 0) {
            running_ = false;
            return false;
        }
        --remainingQueries_;
        return true;
    }

    void start(daw::platform::AudioRenderCallback callback, void* context) override {
        if (callback == nullptr) throw std::runtime_error("ExitingTestDevice: null callback");
        if (startCalls_ > 0) throw std::runtime_error("ExitingTestDevice: started twice");
        ++startCalls_;
        ++stats_->startCalls;
        if (failStart_) throw std::runtime_error("start failed");
        callback_ = callback;
        context_ = context;
        running_ = true;
    }

    void stop() noexcept override {
        ++stats_->stopCalls;
        running_ = false;
    }

private:
    daw::platform::AudioDeviceInfo info_;
    mutable int remainingQueries_ = 0;
    RunPlayDeviceStats* stats_;
    bool failStart_ = false;
    daw::platform::AudioRenderCallback callback_ = nullptr;
    void* context_ = nullptr;
    mutable bool running_ = false;
    int startCalls_ = 0;
};

// Device that "plays" synchronously: each running() query invokes the render callback
// blocksPerQuery times at bufferFrames, so the session reaches finished() on its own.
class CompletingTestDevice final : public daw::platform::AudioDevice {
public:
    CompletingTestDevice(daw::platform::AudioDeviceInfo info, int blocksPerQuery,
                         RunPlayDeviceStats* stats)
        : info_(info), blocksPerQuery_(blocksPerQuery), stats_(stats) {}

    daw::platform::AudioDeviceInfo info() const noexcept override { return info_; }

    bool running() const noexcept override {
        if (!running_) return false;
        ++stats_->runningQueries;
        for (int i = 0; i < blocksPerQuery_; ++i) {
            callback_(context_, buffer_.data(), static_cast<std::size_t>(info_.bufferFrames));
        }
        return running_;
    }

    void start(daw::platform::AudioRenderCallback callback, void* context) override {
        if (callback == nullptr) throw std::runtime_error("CompletingTestDevice: null callback");
        if (startCalls_ > 0) throw std::runtime_error("CompletingTestDevice: started twice");
        ++startCalls_;
        ++stats_->startCalls;
        callback_ = callback;
        context_ = context;
        buffer_.assign(static_cast<std::size_t>(info_.bufferFrames) * 2U, 0.0f);
        running_ = true;
    }

    void stop() noexcept override {
        ++stats_->stopCalls;
        running_ = false;
    }

private:
    daw::platform::AudioDeviceInfo info_;
    int blocksPerQuery_ = 1;
    RunPlayDeviceStats* stats_;
    daw::platform::AudioRenderCallback callback_ = nullptr;
    void* context_ = nullptr;
    mutable std::vector<float> buffer_;
    mutable bool running_ = false;
    int startCalls_ = 0;
};

double elapsedSeconds(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

// makeRenderExampleProject() at 48000 Hz: device summary over a 1056-frame buffer and
// playback summary for 14400 frames (0.300 s).
const char* kRunPlaySummary =
    "device: sampleRate=48000 channels=2 bufferFrames=1056\n"
    "playback: frames=14400 duration=0.300s\n";

}  // namespace

TEST_CASE(cliRunPlayStopsWaitingWhenDeviceExits) {
    const auto dir = tempDir();
    const auto projectPath = dir / "run_play_device_exit.json";
    daw::io::ProjectJson::save(makeRenderExampleProject(), projectPath);

    RunPlayDeviceStats stats;
    // running() is true twice, then false: the device thread has exited on an error. With
    // no --seconds the wait would never end if runPlay ignored running().
    daw::cli::AudioDeviceFactory factory =
        [statsPtr = &stats]() -> std::unique_ptr<daw::platform::AudioDevice> {
        return std::make_unique<ExitingTestDevice>(
            daw::platform::AudioDeviceInfo{48000, 2, 1056}, 2, statsPtr);
    };
    const auto start = std::chrono::steady_clock::now();
    const RunPlayResult run = runPlayCapturingBoth(projectPath, false, 0.0, factory);
    const double elapsed = elapsedSeconds(start);

    CHECK(run.exitCode == 0);
    CHECK(run.outText == kRunPlaySummary);
    CHECK(run.errText.empty());
    CHECK(stats.startCalls == 1);
    CHECK(stats.stopCalls == 1);
    CHECK(stats.runningQueries == 3);
    CHECK(elapsed < 2.0);

    // The exit path leaves the loop at the first false running(): no extra query.
    RunPlayDeviceStats immediate;
    daw::cli::AudioDeviceFactory immediateFactory =
        [statsPtr = &immediate]() -> std::unique_ptr<daw::platform::AudioDevice> {
        return std::make_unique<ExitingTestDevice>(
            daw::platform::AudioDeviceInfo{48000, 2, 1056}, 0, statsPtr);
    };
    const RunPlayResult immediateRun =
        runPlayCapturingBoth(projectPath, false, 0.0, immediateFactory);
    CHECK(immediateRun.exitCode == 0);
    CHECK(immediateRun.outText == kRunPlaySummary);
    CHECK(immediateRun.errText.empty());
    CHECK(immediate.stopCalls == 1);
    CHECK(immediate.runningQueries == 1);
}

TEST_CASE(cliRunPlaySecondsLimitAndFinishedPaths) {
    const auto dir = tempDir();
    const auto projectPath = dir / "run_play_paths.json";
    daw::io::ProjectJson::save(makeRenderExampleProject(), projectPath);

    // --seconds: running() stays true forever and the callback never fires, so only the
    // elapsed-time check ends the wait.
    RunPlayDeviceStats secondsStats;
    daw::cli::AudioDeviceFactory secondsFactory =
        [statsPtr = &secondsStats]() -> std::unique_ptr<daw::platform::AudioDevice> {
        return std::make_unique<ExitingTestDevice>(
            daw::platform::AudioDeviceInfo{48000, 2, 1056}, -1, statsPtr);
    };
    const auto secondsStart = std::chrono::steady_clock::now();
    const RunPlayResult secondsRun =
        runPlayCapturingBoth(projectPath, true, 0.05, secondsFactory);
    const double secondsElapsed = elapsedSeconds(secondsStart);
    CHECK(secondsRun.exitCode == 0);
    CHECK(secondsRun.outText == kRunPlaySummary);
    CHECK(secondsRun.errText.empty());
    CHECK(secondsStats.startCalls == 1);
    CHECK(secondsStats.stopCalls == 1);
    CHECK(secondsElapsed >= 0.045);
    CHECK(secondsElapsed < 2.0);

    // Finished path: the callback drives the session to the end of the project.
    RunPlayDeviceStats finishStats;
    daw::cli::AudioDeviceFactory finishFactory =
        [statsPtr = &finishStats]() -> std::unique_ptr<daw::platform::AudioDevice> {
        return std::make_unique<CompletingTestDevice>(
            daw::platform::AudioDeviceInfo{48000, 2, 1056}, 5, statsPtr);
    };
    const RunPlayResult finishRun = runPlayCapturingBoth(projectPath, false, 0.0, finishFactory);
    CHECK(finishRun.exitCode == 0);
    CHECK(finishRun.outText == kRunPlaySummary);
    CHECK(finishRun.errText.empty());
    CHECK(finishStats.startCalls == 1);
    CHECK(finishStats.stopCalls == 1);
}

TEST_CASE(cliRunPlayReportsErrorsWithoutSummary) {
    const auto dir = tempDir() / "run_play_errors";
    std::filesystem::create_directories(dir);
    writeToneWav(dir / "tone.wav");

    const auto invalidJsonPath = dir / "invalid_json.json";
    writeText(invalidJsonPath, "{ not valid json");
    const auto unknownInstrumentPath = dir / "unknown_instrument.json";
    {
        daw::core::Project project = makeRenderExampleProject();
        project.tracks[0].instrument = daw::core::Instrument{"missing.synth", "default"};
        daw::io::ProjectJson::save(project, unknownInstrumentPath);
    }
    const auto missingSourcePath = dir / "missing_source.json";
    daw::io::ProjectJson::save(makeAudioClipProject("missing_run_play.wav"), missingSourcePath);
    const auto mismatchPath = dir / "mismatch_source.json";
    daw::io::ProjectJson::save(makeAudioClipProject("tone.wav", 5), mismatchPath);

    // Every one of these fails before the device factory is reached, so the default
    // factory never opens hardware.
    struct Case {
        const char* label;
        std::filesystem::path input;
        std::string expectedError;
    };
    const Case cases[] = {
        {"invalid json", invalidJsonPath, ""},
        {"unknown instrument", unknownInstrumentPath, "unknown instrument"},
        {"missing source", missingSourcePath,
         "WAV: cannot open file: " + (dir / "missing_run_play.wav").string()},
        {"metadata mismatch", mismatchPath,
         "render snapshot: audio data for 's3' does not match the project"},
    };
    for (const Case& testCase : cases) {
        const RunPlayResult run = runPlayCapturingBoth(
            testCase.input, false, 0.0, &daw::platform::createDefaultAudioDevice);
        if (run.exitCode != 1) {
            throw Failure(std::string("expected exit code 1 for: ") + testCase.label);
        }
        CHECK(run.outText.empty());
        CHECK(run.errText.rfind("error: ", 0) == 0);
        CHECK(run.errText.back() == '\n');
        if (!testCase.expectedError.empty()) {
            CHECK(run.errText.find(testCase.expectedError) != std::string::npos);
        }
    }

    const auto validPath = dir / "valid.json";
    daw::io::ProjectJson::save(makeRenderExampleProject(), validPath);

    // A factory returning null is reported by exact message and no summary is printed.
    const RunPlayResult nullRun = runPlayCapturingBoth(
        validPath, false, 0.0, []() -> std::unique_ptr<daw::platform::AudioDevice> {
            return nullptr;
        });
    CHECK(nullRun.exitCode == 1);
    CHECK(nullRun.outText.empty());
    CHECK(nullRun.errText == "error: audio device factory returned null\n");

    // A throwing factory is caught by runPlay and reported as error: <message>.
    const RunPlayResult throwRun = runPlayCapturingBoth(
        validPath, false, 0.0, []() -> std::unique_ptr<daw::platform::AudioDevice> {
            throw std::runtime_error("device exploded");
        });
    CHECK(throwRun.exitCode == 1);
    CHECK(throwRun.outText.empty());
    CHECK(throwRun.errText == "error: device exploded\n");

    // start() failure: the created device is stopped before it is destroyed.
    RunPlayDeviceStats startFailStats;
    daw::cli::AudioDeviceFactory failingStartFactory =
        [statsPtr = &startFailStats]() -> std::unique_ptr<daw::platform::AudioDevice> {
        return std::make_unique<ExitingTestDevice>(
            daw::platform::AudioDeviceInfo{48000, 2, 1056}, -1, statsPtr, true);
    };
    const RunPlayResult startFailRun =
        runPlayCapturingBoth(validPath, false, 0.0, failingStartFactory);
    CHECK(startFailRun.exitCode == 1);
    CHECK(startFailRun.outText.empty());
    CHECK(startFailRun.errText == "error: start failed\n");
    CHECK(startFailStats.startCalls == 1);
    CHECK(startFailStats.stopCalls == 1);
}

namespace {

// UTF-8 argument text for a path, so non-ASCII CLI paths survive pathFromUtf8 on any code page.
std::string cliUtf8Arg(const std::filesystem::path& path) {
    const std::u8string utf8 = path.u8string();
    return std::string(reinterpret_cast<const char*>(utf8.data()), utf8.size());
}

// Counts entries in `dir` whose name is "<base>.<digits>.tmp" (numbered temp files).
// Numbered temp files present beside `base` ("<base>.<digits>.tmp"); the user's own
// preset <base>.tmp does not match because it has no numeric segment.
std::vector<std::string> cliNumberedTempNames(const std::filesystem::path& dir,
                                              const std::string& base) {
    std::vector<std::string> names;
    const std::string prefix = base + ".";
    for (const auto& entry : std::filesystem::directory_iterator(dir)) {
        const std::string name = entry.path().filename().string();
        if (name.size() <= prefix.size() + 4U) continue;
        if (name.compare(0, prefix.size(), prefix) != 0) continue;
        if (name.compare(name.size() - 4U, 4U, ".tmp") != 0) continue;
        const std::string middle = name.substr(prefix.size(), name.size() - prefix.size() - 4U);
        bool digits = !middle.empty();
        for (const char ch : middle) {
            if (ch < '0' || ch > '9') digits = false;
        }
        if (digits) names.push_back(name);
    }
    for (std::size_t i = 1; i < names.size(); ++i) {
        for (std::size_t j = i; j > 0 && names[j] < names[j - 1]; --j) {
            std::swap(names[j], names[j - 1]);
        }
    }
    return names;
}

std::size_t cliEntryCount(const std::filesystem::path& dir) {
    std::size_t count = 0;
    for (const auto& entry : std::filesystem::directory_iterator(dir)) {
        (void)entry;
        ++count;
    }
    return count;
}

}  // namespace

// FR-1 (docs/requirements.md v0.9.2, docs/data-models.md 17.1): the CLI write entries
// (json2midi -> writeBytesAtomically, render -> WavWriter::save, edit/midi2json ->
// ProjectJson::save) skip pre-existing user .tmp files, leave no numbered temp file
// behind, replace an existing target and keep directory targets intact.
TEST_CASE(cliAtomicWritesKeepUserTmpFiles) {
    const auto dir = tempDir() / "atomic_writes";
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
    std::filesystem::create_directories(dir);

    const auto projectPath = dir / "atomic_project.json";
    daw::io::ProjectJson::save(makeRenderExampleProject(), projectPath);
    const auto commandsPath = dir / "atomic_commands.json";
    writeText(commandsPath, R"({"schema":1,"baseVersion":0,"commands":[]})");

    // json2midi success: existing target replaced, preset .tmp files kept, no numbered temp.
    const auto midiDir = dir / "json2midi_out";
    std::filesystem::create_directories(midiDir);
    const auto midiOut = midiDir / "out.mid";
    writeText(midiOut, "old midi");
    writeText(midiDir / "out.mid.tmp", "keep me");
    writeText(midiDir / "out.mid.1.tmp", "keep me 1");
    const CapturedOutput jsonToMidiRun = runCliCapturingBoth(
        {"daw_cli", "json2midi", projectPath.string(), midiOut.string()});
    CHECK(jsonToMidiRun.exitCode == 0);
    CHECK(jsonToMidiRun.stderrText.empty());
    CHECK(readText(midiOut).rfind("MThd", 0) == 0);
    CHECK(readText(midiDir / "out.mid.tmp") == "keep me");
    CHECK(readText(midiDir / "out.mid.1.tmp") == "keep me 1");
    CHECK(!std::filesystem::exists(midiDir / "out.mid.2.tmp"));
    CHECK(cliNumberedTempNames(midiDir, "out.mid") == std::vector<std::string>{"out.mid.1.tmp"});
    CHECK(cliEntryCount(midiDir) == 3U);

    // json2midi directory target: fails before any temp file; directory and presets intact.
    const auto midiDirTarget = dir / "json2midi_dir_target";
    std::filesystem::create_directories(midiDirTarget);
    writeText(dir / "json2midi_dir_target.tmp", "keep me");
    writeText(dir / "json2midi_dir_target.1.tmp", "keep me 1");
    const CapturedOutput jsonToMidiDir = runCliCapturingBoth(
        {"daw_cli", "json2midi", projectPath.string(), midiDirTarget.string()});
    CHECK(jsonToMidiDir.exitCode == 1);
    CHECK(jsonToMidiDir.stderrText ==
          "error: output path is a directory: " + midiDirTarget.string() + "\n");
    CHECK(std::filesystem::is_directory(midiDirTarget));
    CHECK(std::filesystem::is_empty(midiDirTarget));
    CHECK(readText(dir / "json2midi_dir_target.tmp") == "keep me");
    CHECK(readText(dir / "json2midi_dir_target.1.tmp") == "keep me 1");
    CHECK(cliNumberedTempNames(dir, "json2midi_dir_target") == std::vector<std::string>{"json2midi_dir_target.1.tmp"});

    // json2midi missing parent: all 32 attempts fail; nothing is created.
    const auto midiMissing = dir / "no_such_midi_dir" / "out.mid";
    const CapturedOutput jsonToMidiMissing = runCliCapturingBoth(
        {"daw_cli", "json2midi", projectPath.string(), midiMissing.string()});
    CHECK(jsonToMidiMissing.exitCode == 1);
    CHECK(jsonToMidiMissing.stderrText ==
          "error: cannot open output file: " + midiMissing.string() + ".32.tmp\n");
    CHECK(!std::filesystem::exists(dir / "no_such_midi_dir"));

    // render success: existing WAV replaced, preset .tmp files kept, no numbered temp.
    const auto wavDir = dir / "render_out";
    std::filesystem::create_directories(wavDir);
    const auto wavOut = wavDir / "out.wav";
    writeText(wavOut, "old wav");
    writeText(wavDir / "out.wav.tmp", "keep me");
    writeText(wavDir / "out.wav.1.tmp", "keep me 1");
    const CapturedOutput renderRun = runCliCapturingBoth(
        {"daw_cli", "render", projectPath.string(), wavOut.string()});
    CHECK(renderRun.exitCode == 0);
    CHECK(renderRun.stderrText.empty());
    CHECK(readBytes(wavOut).size() == 57644U);
    CHECK(readText(wavDir / "out.wav.tmp") == "keep me");
    CHECK(readText(wavDir / "out.wav.1.tmp") == "keep me 1");
    CHECK(!std::filesystem::exists(wavDir / "out.wav.2.tmp"));
    CHECK(cliNumberedTempNames(wavDir, "out.wav") == std::vector<std::string>{"out.wav.1.tmp"});
    CHECK(cliEntryCount(wavDir) == 3U);

    // render directory target and missing parent keep pre-existing temp files.
    const auto wavDirTarget = dir / "render_dir_target";
    std::filesystem::create_directories(wavDirTarget);
    writeText(dir / "render_dir_target.tmp", "keep me");
    const CapturedOutput renderDir = runCliCapturingBoth(
        {"daw_cli", "render", projectPath.string(), wavDirTarget.string()});
    CHECK(renderDir.exitCode == 1);
    CHECK(renderDir.stderrText ==
          "error: WavWriter: output path is a directory: " + wavDirTarget.string() + "\n");
    CHECK(std::filesystem::is_directory(wavDirTarget));
    CHECK(std::filesystem::is_empty(wavDirTarget));
    CHECK(readText(dir / "render_dir_target.tmp") == "keep me");
    CHECK(cliNumberedTempNames(dir, "render_dir_target").empty());
    const auto wavMissing = dir / "no_such_wav_dir" / "out.wav";
    const CapturedOutput renderMissing = runCliCapturingBoth(
        {"daw_cli", "render", projectPath.string(), wavMissing.string()});
    CHECK(renderMissing.exitCode == 1);
    CHECK(renderMissing.stderrText ==
          "error: WavWriter: cannot open output file: " + wavMissing.string() + ".32.tmp\n");
    CHECK(!std::filesystem::exists(dir / "no_such_wav_dir"));

    // edit success: existing target replaced, preset .tmp files kept, no numbered temp.
    const auto editDir = dir / "edit_out";
    std::filesystem::create_directories(editDir);
    const auto editOut = editDir / "out.json";
    writeText(editOut, "old json");
    writeText(editDir / "out.json.tmp", "keep me");
    writeText(editDir / "out.json.1.tmp", "keep me 1");
    const CapturedOutput editRun = runCliCapturingBoth(
        {"daw_cli", "edit", projectPath.string(), commandsPath.string(), editOut.string()});
    CHECK(editRun.exitCode == 0);
    CHECK(editRun.stderrText.empty());
    CHECK(readText(editOut) == daw::io::ProjectJson::serialize(makeRenderExampleProject()));
    CHECK(readText(editDir / "out.json.tmp") == "keep me");
    CHECK(readText(editDir / "out.json.1.tmp") == "keep me 1");
    CHECK(!std::filesystem::exists(editDir / "out.json.2.tmp"));
    CHECK(cliNumberedTempNames(editDir, "out.json") == std::vector<std::string>{"out.json.1.tmp"});
    CHECK(cliEntryCount(editDir) == 3U);

    const auto editDirTarget = dir / "edit_dir_target";
    std::filesystem::create_directories(editDirTarget);
    writeText(dir / "edit_dir_target.tmp", "keep me");
    const CapturedOutput editDirRun = runCliCapturingBoth(
        {"daw_cli", "edit", projectPath.string(), commandsPath.string(), editDirTarget.string()});
    CHECK(editDirRun.exitCode == 1);
    CHECK(editDirRun.stderrText ==
          "error: Project JSON: output path is a directory: " + editDirTarget.string() + "\n");
    CHECK(std::filesystem::is_directory(editDirTarget));
    CHECK(std::filesystem::is_empty(editDirTarget));
    CHECK(readText(dir / "edit_dir_target.tmp") == "keep me");
    CHECK(cliNumberedTempNames(dir, "edit_dir_target").empty());

    // midi2json success: preset .tmp files kept, no numbered temp left behind.
    const auto m2jDir = dir / "midi2json_out";
    std::filesystem::create_directories(m2jDir);
    const auto m2jOut = m2jDir / "out.json";
    writeText(m2jDir / "out.json.tmp", "keep me");
    writeText(m2jDir / "out.json.1.tmp", "keep me 1");
    const CapturedOutput m2jRun = runCliCapturingBoth(
        {"daw_cli", "midi2json", birdMidiPath().string(), m2jOut.string()});
    CHECK(m2jRun.exitCode == 0);
    CHECK(readText(m2jOut).find("\"version\": 5,") != std::string::npos);
    CHECK(readText(m2jDir / "out.json.tmp") == "keep me");
    CHECK(readText(m2jDir / "out.json.1.tmp") == "keep me 1");
    CHECK(!std::filesystem::exists(m2jDir / "out.json.2.tmp"));
    CHECK(cliNumberedTempNames(m2jDir, "out.json") == std::vector<std::string>{"out.json.1.tmp"});
    CHECK(cliEntryCount(m2jDir) == 3U);

    // Non-ASCII target names exercise the Windows wide-path exclusive open.
    const std::filesystem::path nonAsciiJson =
        dir / std::filesystem::path(std::u8string(u8"鸟之诗.json"));
    const CapturedOutput nonAsciiM2j = runCliCapturingBoth(
        {"daw_cli", "midi2json", birdMidiPath().string(), cliUtf8Arg(nonAsciiJson)});
    CHECK(nonAsciiM2j.exitCode == 0);
    CHECK(std::filesystem::exists(nonAsciiJson));
    const std::filesystem::path nonAsciiWav =
        dir / std::filesystem::path(std::u8string(u8"鸟之诗.wav"));
    const CapturedOutput nonAsciiRender = runCliCapturingBoth(
        {"daw_cli", "render", projectPath.string(), cliUtf8Arg(nonAsciiWav)});
    CHECK(nonAsciiRender.exitCode == 0);
    CHECK(readBytes(nonAsciiWav).size() == 57644U);
    const std::filesystem::path nonAsciiMidi =
        dir / std::filesystem::path(std::u8string(u8"鸟之诗.mid"));
    const CapturedOutput nonAsciiJ2m = runCliCapturingBoth(
        {"daw_cli", "json2midi", projectPath.string(), cliUtf8Arg(nonAsciiMidi)});
    CHECK(nonAsciiJ2m.exitCode == 0);
    CHECK(readText(nonAsciiMidi).rfind("MThd", 0) == 0);
}

// FR-6 (docs/requirements.md v0.9.2, docs/data-models.md 17.6): a raw NUL byte in a
// project, command or query file fails with the layer's invalid JSON message and never
// runs commands or writes output.
TEST_CASE(cliRejectsRawNulBytesInProjectCommandAndQueryFiles) {
    const auto dir = tempDir() / "raw_nul_inputs";
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
    std::filesystem::create_directories(dir);

    const std::string validProject = daw::io::ProjectJson::serialize(makeProject());
    const auto nulProject = dir / "nul_project.json";
    writeText(nulProject, validProject + std::string(1, '\0'));
    const auto nulGarbageProject = dir / "nul_garbage_project.json";
    writeText(nulGarbageProject, validProject + std::string(1, '\0') + "garbage");

    const std::string projectNulError =
        "error: Project JSON: invalid JSON: raw NUL byte in input\n";

    // show: exit 1, stderr starts with the Project JSON invalid JSON prefix.
    for (const auto& input : {nulProject, nulGarbageProject}) {
        const CapturedOutput showRun = runCliCapturingBoth({"daw_cli", "show", input.string()});
        CHECK(showRun.exitCode == 1);
        CHECK(showRun.stdoutText.empty());
        CHECK(showRun.stderrText.rfind("error: Project JSON: invalid JSON:", 0) == 0);
        CHECK(showRun.stderrText == projectNulError);
    }

    // json2midi (the Project JSON export path): exit 1, no output written.
    const auto midiOut = dir / "nul_out.mid";
    std::filesystem::remove(midiOut);
    const CapturedOutput j2mRun = runCliCapturingBoth(
        {"daw_cli", "json2midi", nulProject.string(), midiOut.string()});
    CHECK(j2mRun.exitCode == 1);
    CHECK(j2mRun.stdoutText.empty());
    CHECK(j2mRun.stderrText == projectNulError);
    CHECK(!std::filesystem::exists(midiOut));

    // edit with a NUL project: exit 1, no output written.
    const auto commandsPath = dir / "valid_commands.json";
    writeText(commandsPath, R"({"schema":1,"baseVersion":0,"commands":[]})");
    const auto editOut = dir / "nul_edit_out.json";
    std::filesystem::remove(editOut);
    const CapturedOutput editProjectRun = runCliCapturingBoth(
        {"daw_cli", "edit", nulProject.string(), commandsPath.string(), editOut.string()});
    CHECK(editProjectRun.exitCode == 1);
    CHECK(editProjectRun.stdoutText.empty());
    CHECK(editProjectRun.stderrText == projectNulError);
    CHECK(!std::filesystem::exists(editOut));

    // edit with a NUL command file: exit 1, no command executes, no output written.
    const auto projectPath = dir / "valid_project.json";
    daw::io::ProjectJson::save(makeProject(), projectPath);
    const auto nulCommands = dir / "nul_commands.json";
    writeText(nulCommands,
              std::string(R"({"schema":1,"baseVersion":0,"commands":[)"
                          R"({"op":"set_track_name","args":{"trackId":"t1","name":"X"}}]})") +
                  std::string(1, '\0') + "garbage");
    const CapturedOutput editCommandsRun = runCliCapturingBoth(
        {"daw_cli", "edit", projectPath.string(), nulCommands.string(), editOut.string()});
    CHECK(editCommandsRun.exitCode == 1);
    CHECK(editCommandsRun.stdoutText.empty());
    CHECK(editCommandsRun.stderrText ==
          "error: Command JSON: invalid JSON: raw NUL byte in input\n");
    CHECK(!std::filesystem::exists(editOut));
    // The input project was not modified either.
    CHECK(readText(projectPath) == daw::io::ProjectJson::serialize(makeProject()));

    // query with a NUL query file: exit 1, exact Query JSON message, no stdout.
    const auto nulQuery = dir / "nul_query.json";
    writeText(nulQuery,
              std::string(R"({"schema":1,"queries":[{"op":"get_project_summary"}]})") +
                  std::string(1, '\0'));
    const CapturedOutput queryRun = runCliCapturingBoth(
        {"daw_cli", "query", projectPath.string(), nulQuery.string()});
    CHECK(queryRun.exitCode == 1);
    CHECK(queryRun.stdoutText.empty());
    CHECK(queryRun.stderrText == "error: Query JSON: invalid JSON: raw NUL byte in input\n");

    // Plain trailing garbage still reports nlohmann's existing invalid JSON message.
    const auto garbageProject = dir / "garbage_project.json";
    writeText(garbageProject, validProject + "garbage");
    const CapturedOutput garbageRun =
        runCliCapturingBoth({"daw_cli", "show", garbageProject.string()});
    CHECK(garbageRun.exitCode == 1);
    CHECK(garbageRun.stderrText.rfind("error: Project JSON: invalid JSON: ", 0) == 0);
    CHECK(garbageRun.stderrText != projectNulError);
}

// ---------------------------------------------------------------------------------------
// v0.9.2 FR-2 (docs/requirements.md FR-2, docs/data-models.md 17.2, ADR-0010 decision 3):
// edit and session save rebase relative audioSources[].path values from the project's old
// base directory to the new output directory so the saved project keeps reading the same
// source files.
// ---------------------------------------------------------------------------------------

namespace {

const char* kRenameAudioTrackBatch =
    R"({"schema":1,"baseVersion":0,"commands":[{"op":"set_track_name","args":{"trackId":"t1","name":"Renamed"}}]})";

// 16-bit PCM stereo 48 kHz WAV with `frameCount` frames of a constant `sampleValue` on
// both channels; the sign of the rendered sample identifies which file was read.
void writeConstantPcm16Wav(const std::filesystem::path& path, std::int16_t sampleValue,
                           std::size_t frameCount) {
    std::vector<std::uint8_t> bytes(44U + frameCount * 4U, 0);
    const auto putU16 = [&bytes](std::size_t offset, std::uint16_t value) {
        bytes[offset] = static_cast<std::uint8_t>(value & 0xFFU);
        bytes[offset + 1] = static_cast<std::uint8_t>((value >> 8) & 0xFFU);
    };
    const auto putU32 = [&bytes](std::size_t offset, std::uint32_t value) {
        for (std::size_t i = 0; i < 4U; ++i) {
            bytes[offset + i] = static_cast<std::uint8_t>((value >> (8U * i)) & 0xFFU);
        }
    };
    const auto putAscii = [&bytes](std::size_t offset, const char* text) {
        for (std::size_t i = 0; text[i] != '\0'; ++i) {
            bytes[offset + i] = static_cast<std::uint8_t>(text[i]);
        }
    };
    const std::uint32_t dataLength = static_cast<std::uint32_t>(frameCount * 4U);
    putAscii(0, "RIFF");
    putU32(4, 36U + dataLength);
    putAscii(8, "WAVE");
    putAscii(12, "fmt ");
    putU32(16, 16U);
    putU16(20, 1U);
    putU16(22, 2U);
    putU32(24, 48000U);
    putU32(28, 192000U);
    putU16(32, 4U);
    putU16(34, 16U);
    putAscii(36, "data");
    putU32(40, dataLength);
    const std::uint16_t raw = static_cast<std::uint16_t>(sampleValue);
    for (std::size_t frame = 0; frame < frameCount; ++frame) {
        putU16(44U + frame * 4U, raw);
        putU16(46U + frame * 4U, raw);
    }
    std::ofstream output(path, std::ios::binary);
    output.write(reinterpret_cast<const char*>(bytes.data()),
                 static_cast<std::streamsize>(bytes.size()));
}

struct CurrentPathGuard {
    std::filesystem::path previous;
    explicit CurrentPathGuard(const std::filesystem::path& next)
        : previous(std::filesystem::current_path()) {
        std::filesystem::current_path(next);
    }
    ~CurrentPathGuard() {
        std::error_code ec;
        std::filesystem::current_path(previous, ec);
    }
    CurrentPathGuard(const CurrentPathGuard&) = delete;
    CurrentPathGuard& operator=(const CurrentPathGuard&) = delete;
};

// Drives `daw_cli session <projectArgument>` through run() with stdin/stdout/stderr
// redirected, so the project path from the command line reaches the session context.
CapturedOutput runCliSessionScript(const std::string& projectArgument,
                                   const std::string& script) {
    std::istringstream input(script);
    std::ostringstream out;
    std::ostringstream err;
    std::streambuf* originalIn = std::cin.rdbuf(input.rdbuf());
    std::streambuf* originalOut = std::cout.rdbuf(out.rdbuf());
    std::streambuf* originalErr = std::cerr.rdbuf(err.rdbuf());
    int exitCode = 1;
    try {
        exitCode = runCli({"daw_cli", "session", projectArgument});
    } catch (...) {
        std::cin.rdbuf(originalIn);
        std::cout.rdbuf(originalOut);
        std::cerr.rdbuf(originalErr);
        throw;
    }
    std::cin.rdbuf(originalIn);
    std::cout.rdbuf(originalOut);
    std::cerr.rdbuf(originalErr);
    return CapturedOutput{exitCode, out.str(), err.str()};
}

std::string audioSourcePathOf(const std::filesystem::path& projectPath) {
    const daw::core::Project project = daw::io::ProjectJson::load(projectPath);
    CHECK(project.audioSources.size() == 1U);
    return project.audioSources[0].path;
}

void writeRebaseQueryFile(const std::filesystem::path& path) {
    writeText(path, R"({"schema":1,"queries":[{"op":"list_audio_sources"}]})");
}

}  // namespace

TEST_CASE(cliEditCrossDirectorySaveRebasesAudioSourcePaths) {
    const auto dir = tempDir() / "save_rebase_146_cross";
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
    std::filesystem::create_directories(dir / "a");
    std::filesystem::create_directories(dir / "b");
    writeConstantPcm16Wav(dir / "a" / "take.wav", 1000, 100);
    // A same-named file with the opposite sign in the target directory: if the saved
    // project still said "take.wav" it would silently render this one instead.
    writeConstantPcm16Wav(dir / "b" / "take.wav", -1000, 100);
    const auto projectPath = dir / "a" / "project.json";
    daw::io::ProjectJson::save(makeAudioClipProject("take.wav", 100), projectPath);
    const auto batchPath = dir / "batch.json";
    writeText(batchPath, kRenameAudioTrackBatch);

    const auto savedPath = dir / "b" / "edited.json";
    const CapturedOutput edit = runCliCapturingBoth(
        {"daw_cli", "edit", projectPath.string(), batchPath.string(), savedPath.string()});
    CHECK(edit.exitCode == 0);
    CHECK(edit.stderrText.empty());
    // The edit summary line is unchanged.
    CHECK(edit.stdoutText == "tracks=1 notes=0 controlEvents=0 created=\n");

    const daw::core::Project saved = daw::io::ProjectJson::load(savedPath);
    CHECK(saved.tracks[0].name == "Renamed");
    CHECK(saved.audioSources ==
          (std::vector<daw::core::AudioSource>{daw::core::AudioSource{"s3", "../a/take.wav", 48000, 2, 100}}));

    const auto outA = dir / "out_a.wav";
    const auto outB = dir / "out_b.wav";
    const CapturedOutput renderA = runCliCapturingBoth(
        {"daw_cli", "render", projectPath.string(), outA.string()});
    const CapturedOutput renderB = runCliCapturingBoth(
        {"daw_cli", "render", savedPath.string(), outB.string()});
    CHECK(renderA.exitCode == 0);
    CHECK(renderB.exitCode == 0);
    CHECK(renderA.stderrText.empty());
    CHECK(renderB.stderrText.empty());
    CHECK(renderA.stdoutText ==
          "rendered: sampleRate=48000 channels=2 frames=100 duration=0.002s\n");
    CHECK(renderB.stdoutText == renderA.stdoutText);
    CHECK(readBytes(outA) == readBytes(outB));
    checkWavHeader(outB, 100);
    // The saved project renders the +1000 source from a/, not b/take.wav's -1000.
    const std::vector<std::uint8_t> bytesB = readBytes(outB);
    CHECK(leI16At(bytesB, 44) == 1000);
    CHECK(leI16At(bytesB, 46) == 1000);
    CHECK(leI16At(bytesB, 44) > 0);

    // A second edit from b/ back into a/: the input b/edited.json stores "../a/take.wav",
    // which resolves against the input base b/ to a/take.wav, so the output in a/ stores
    // the plain "take.wav" again.
    const CapturedOutput backEdit = runCliCapturingBoth(
        {"daw_cli", "edit", savedPath.string(), batchPath.string(),
         (dir / "a" / "back.json").string()});
    CHECK(backEdit.exitCode == 0);
    CHECK(backEdit.stderrText.empty());
    CHECK(audioSourcePathOf(dir / "a" / "back.json") == "take.wav");

    // Editing a project from b/ whose own "take.wav" refers to b/take.wav into a/ stores
    // "../b/take.wav" and renders b/take.wav's -1000 source.
    daw::io::ProjectJson::save(makeAudioClipProject("take.wav", 100), dir / "b" / "project.json");
    const auto outFromB = dir / "a" / "from_b.json";
    const CapturedOutput editFromB = runCliCapturingBoth(
        {"daw_cli", "edit", (dir / "b" / "project.json").string(), batchPath.string(),
         outFromB.string()});
    CHECK(editFromB.exitCode == 0);
    CHECK(editFromB.stderrText.empty());
    CHECK(audioSourcePathOf(outFromB) == "../b/take.wav");
    const auto renderFromB = dir / "out_from_b.wav";
    const CapturedOutput renderB2 = runCliCapturingBoth(
        {"daw_cli", "render", outFromB.string(), renderFromB.string()});
    CHECK(renderB2.exitCode == 0);
    CHECK(renderB2.stderrText.empty());
    CHECK(leI16At(readBytes(renderFromB), 44) == -1000);
}

TEST_CASE(cliEditSameDirectorySaveKeepsAudioSourcePaths) {
    const auto dir = tempDir() / "save_rebase_146_same";
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
    std::filesystem::create_directories(dir / "a");
    std::filesystem::create_directories(dir / "b");
    std::filesystem::create_directories(dir / "a" / "nested");
    writeConstantPcm16Wav(dir / "a" / "take.wav", 1000, 100);
    const auto projectPath = dir / "a" / "project.json";
    daw::io::ProjectJson::save(makeAudioClipProject("take.wav", 100), projectPath);
    const auto batchPath = dir / "batch.json";
    writeText(batchPath, kRenameAudioTrackBatch);

    CurrentPathGuard cwd(dir);
    const std::string projectAbs = projectPath.string();
    const std::string outAbs = (dir / "a" / "out_abs.json").string();
    // Relative/absolute spellings of the same old and new directory: every pair below
    // resolves to dir/a on both sides, so the stored string must stay "take.wav".
    struct SameDirectoryCase {
        std::string inPath;
        std::string outPath;
    };
    const std::vector<SameDirectoryCase> cases = {
        {"a/project.json", "a/out_rel.json"},
        {"./a/project.json", "a/out_dot_in.json"},
        {"a/project.json", "./a/out_dot_out.json"},
        {"a/project.json", "b/../a/out_dotdot.json"},
        {"./a/../a/project.json", "a/./out_messy.json"},
        {projectAbs, outAbs},
    };
    for (const SameDirectoryCase& testCase : cases) {
        const CapturedOutput run = runCliCapturingBoth(
            {"daw_cli", "edit", testCase.inPath, batchPath.string(), testCase.outPath});
        CHECK(run.exitCode == 0);
        CHECK(run.stderrText.empty());
        const std::filesystem::path outPath =
            std::filesystem::path(testCase.outPath).is_absolute()
                ? std::filesystem::path(testCase.outPath)
                : dir / testCase.outPath;
        CHECK(audioSourcePathOf(outPath) == "take.wav");
        std::filesystem::remove(outPath, ignored);
    }

    // An output path without a parent compares equal against the input's parent only when
    // both resolve to the working directory (here dir/a).
    {
        CurrentPathGuard inProjectDir(dir / "a");
        const CapturedOutput same = runCliCapturingBoth(
            {"daw_cli", "edit", "project.json", batchPath.string(), "out_no_parent.json"});
        CHECK(same.exitCode == 0);
        CHECK(same.stderrText.empty());
        CHECK(audioSourcePathOf(dir / "a" / "out_no_parent.json") == "take.wav");

        // Output in a subdirectory: the input base is the working directory dir/a and the
        // new base is dir/a/nested, so the path is rebased to "../take.wav".
        const CapturedOutput nested = runCliCapturingBoth(
            {"daw_cli", "edit", "project.json", batchPath.string(), "nested/out.json"});
        CHECK(nested.exitCode == 0);
        CHECK(nested.stderrText.empty());
        CHECK(audioSourcePathOf(dir / "a" / "nested" / "out.json") == "../take.wav");
    }
}

TEST_CASE(cliEditSourcePathResolvingToNewBaseKeepsOriginalString) {
    // oldBase a/, stored "../b" -> abs = <dir>/b == newBase -> rel == "." -> keep "../b".
    const auto dir = tempDir() / "save_rebase_146_dot";
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
    std::filesystem::create_directories(dir / "a");
    std::filesystem::create_directories(dir / "b");
    const auto projectPath = dir / "a" / "project_dot.json";
    daw::io::ProjectJson::save(makeAudioClipProject("../b", 4), projectPath);
    const auto batchPath = dir / "batch.json";
    writeText(batchPath, kRenameAudioTrackBatch);

    const auto outPath = dir / "b" / "out_dot.json";
    const CapturedOutput run = runCliCapturingBoth(
        {"daw_cli", "edit", projectPath.string(), batchPath.string(), outPath.string()});
    CHECK(run.exitCode == 0);
    CHECK(run.stderrText.empty());
    CHECK(audioSourcePathOf(outPath) == "../b");
}

TEST_CASE(cliEditTargetDirectoryWithoutSourceStillResolvesToOriginalSource) {
    const auto dir = tempDir() / "save_rebase_146_no_same_name";
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
    std::filesystem::create_directories(dir / "a");
    std::filesystem::create_directories(dir / "c");
    writeConstantPcm16Wav(dir / "a" / "take.wav", 1000, 100);
    const auto projectPath = dir / "a" / "project.json";
    daw::io::ProjectJson::save(makeAudioClipProject("take.wav", 100), projectPath);
    const auto batchPath = dir / "batch.json";
    writeText(batchPath, kRenameAudioTrackBatch);

    const auto outPath = dir / "c" / "out.json";
    const CapturedOutput edit = runCliCapturingBoth(
        {"daw_cli", "edit", projectPath.string(), batchPath.string(), outPath.string()});
    CHECK(edit.exitCode == 0);
    CHECK(edit.stderrText.empty());
    CHECK(edit.stdoutText == "tracks=1 notes=0 controlEvents=0 created=\n");
    CHECK(audioSourcePathOf(outPath) == "../a/take.wav");

    const auto outA = dir / "out_a.wav";
    const auto outC = dir / "out_c.wav";
    const CapturedOutput renderA = runCliCapturingBoth(
        {"daw_cli", "render", projectPath.string(), outA.string()});
    const CapturedOutput renderC = runCliCapturingBoth(
        {"daw_cli", "render", outPath.string(), outC.string()});
    CHECK(renderA.exitCode == 0);
    CHECK(renderC.exitCode == 0);
    CHECK(renderA.stderrText.empty());
    CHECK(renderC.stderrText.empty());
    CHECK(renderC.stdoutText ==
          "rendered: sampleRate=48000 channels=2 frames=100 duration=0.002s\n");
    CHECK(readBytes(outC) == readBytes(outA));
    CHECK(leI16At(readBytes(outC), 44) == 1000);
}

TEST_CASE(cliEditAbsoluteAudioSourcePathIsUnchanged) {
    const auto dir = tempDir() / "save_rebase_146_abs";
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
    std::filesystem::create_directories(dir / "a");
    std::filesystem::create_directories(dir / "b");
    const auto wavPath = dir / "a" / "take.wav";
    writeConstantPcm16Wav(wavPath, 1000, 100);
    writeConstantPcm16Wav(dir / "b" / "take.wav", -1000, 100);
    const std::string absoluteSource = wavPath.string();
    CHECK(std::filesystem::path(absoluteSource).is_absolute());
    const auto projectPath = dir / "a" / "abs_project.json";
    daw::io::ProjectJson::save(makeAudioClipProject(absoluteSource, 100), projectPath);
    const auto batchPath = dir / "batch.json";
    writeText(batchPath, kRenameAudioTrackBatch);

    const auto outPath = dir / "b" / "abs_out.json";
    const CapturedOutput edit = runCliCapturingBoth(
        {"daw_cli", "edit", projectPath.string(), batchPath.string(), outPath.string()});
    CHECK(edit.exitCode == 0);
    CHECK(edit.stderrText.empty());
    CHECK(audioSourcePathOf(outPath) == absoluteSource);

    const auto outA = dir / "out_a.wav";
    const auto outB = dir / "out_b.wav";
    const CapturedOutput renderA = runCliCapturingBoth(
        {"daw_cli", "render", projectPath.string(), outA.string()});
    const CapturedOutput renderB = runCliCapturingBoth(
        {"daw_cli", "render", outPath.string(), outB.string()});
    CHECK(renderA.exitCode == 0);
    CHECK(renderB.exitCode == 0);
    CHECK(renderB.stdoutText == renderA.stdoutText);
    CHECK(readBytes(outB) == readBytes(outA));
    CHECK(leI16At(readBytes(outB), 44) == 1000);
}

TEST_CASE(cliSessionSaveRebasesAudioSourcePathsAcrossDirectories) {
    const auto dir = tempDir() / "save_rebase_146_session";
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
    std::filesystem::create_directories(dir / "a");
    std::filesystem::create_directories(dir / "b");
    std::filesystem::create_directories(dir / "c");
    writeConstantPcm16Wav(dir / "a" / "take.wav", 1000, 100);
    writeConstantPcm16Wav(dir / "b" / "take.wav", -1000, 100);
    const auto projectPath = dir / "a" / "project.json";
    daw::io::ProjectJson::save(makeAudioClipProject("take.wav", 100), projectPath);
    const auto queryPath = dir / "query_sources.json";
    writeRebaseQueryFile(queryPath);

    // The untouched project on disk still stores "take.wav".
    const CapturedOutput queryBefore = runCliCapturingBoth(
        {"daw_cli", "query", projectPath.string(), queryPath.string()});
    CHECK(queryBefore.exitCode == 0);
    CHECK(queryBefore.stderrText.empty());
    CHECK(queryBefore.stdoutText ==
          "[[{\"id\":\"s3\",\"path\":\"take.wav\",\"sampleRate\":48000,\"channels\":2,\"frameCount\":100}]]\n");

    // First save to b/: old base a/ -> "../a/take.wav"; the session's current base becomes
    // b/. A failed save to a directory under c/ leaves the base at b/, so the next save to
    // c/ still rebases from b/: in-memory "take.wav" resolves to b/take.wav and the path
    // relative to c/ is "../b/take.wav" (17.2: in-memory paths never change).
    const auto savedPath = dir / "b" / "saved.json";
    const auto secondPath = dir / "c" / "second.json";
    const auto cTargetDir = dir / "c" / "target_dir";
    std::filesystem::create_directories(cTargetDir);
    const CapturedOutput session = runCliSessionScript(
        projectPath.string(),
        "save " + savedPath.string() + "\n"
        "save " + cTargetDir.string() + "\n"
        "save " + secondPath.string() + "\n"
        "quit\n");
    CHECK(session.exitCode == 0);
    CHECK(session.stdoutText == "saved: " + savedPath.string() + "\n"
                                "saved: " + secondPath.string() + "\n");
    CHECK(session.stderrText ==
          "error: Project JSON: output path is a directory: " + cTargetDir.string() + "\n");
    CHECK(audioSourcePathOf(savedPath) == "../a/take.wav");
    CHECK(audioSourcePathOf(secondPath) == "../b/take.wav");

    // The session did not modify the in-memory or on-disk source strings of the project.
    const CapturedOutput queryAfter = runCliCapturingBoth(
        {"daw_cli", "query", projectPath.string(), queryPath.string()});
    CHECK(queryAfter.exitCode == 0);
    CHECK(queryAfter.stderrText.empty());
    CHECK(queryAfter.stdoutText == queryBefore.stdoutText);

    // saved.json keeps rendering the +1000 source from a/.
    const auto outA = dir / "out_a.wav";
    const auto outSaved = dir / "out_saved.wav";
    const CapturedOutput renderA = runCliCapturingBoth(
        {"daw_cli", "render", projectPath.string(), outA.string()});
    const CapturedOutput renderSaved = runCliCapturingBoth(
        {"daw_cli", "render", savedPath.string(), outSaved.string()});
    CHECK(renderA.exitCode == 0);
    CHECK(renderSaved.exitCode == 0);
    CHECK(renderSaved.stdoutText == renderA.stdoutText);
    CHECK(readBytes(outSaved) == readBytes(outA));
    CHECK(leI16At(readBytes(outSaved), 44) == 1000);

    // A failed save before any successful save does not move the initial base a/: the
    // following save to b/ still rebases from a/.
    const auto okPath = dir / "b" / "ok.json";
    const CapturedOutput afterFailure = runCliSessionScript(
        projectPath.string(),
        "save " + cTargetDir.string() + "\n"
        "save " + okPath.string() + "\n"
        "quit\n");
    CHECK(afterFailure.exitCode == 0);
    CHECK(afterFailure.stdoutText == "saved: " + okPath.string() + "\n");
    CHECK(afterFailure.stderrText ==
          "error: Project JSON: output path is a directory: " + cTargetDir.string() + "\n");
    CHECK(audioSourcePathOf(okPath) == "../a/take.wav");

    // Session project path without a parent: the base is the working directory it was
    // opened from, so saving to ../b/ rebases "take.wav" to "../a/take.wav".
    {
        const auto relOkPath = dir / "b" / "ok_rel.json";
        CurrentPathGuard inProjectDir(dir / "a");
        const CapturedOutput relative = runCliSessionScript(
            "project.json", "save " + relOkPath.string() + "\nquit\n");
        CHECK(relative.exitCode == 0);
        CHECK(relative.stderrText.empty());
        CHECK(relative.stdoutText == "saved: " + relOkPath.string() + "\n");
        CHECK(audioSourcePathOf(relOkPath) == "../a/take.wav");
    }
}

TEST_CASE(cliMidiToJsonReplacesNonUtf8TrackNameWithWarning) {
    const auto dir = tempDir();
    const auto midiPath = dir / "gbk_track_name.mid";
    const auto jsonPath = dir / "gbk_track_name.json";
    std::filesystem::remove(jsonPath);
    std::filesystem::remove(std::filesystem::path(jsonPath.string() + ".tmp"));

    // issue #128 item 3 (FR-3): 960 PPQ, format 0, single track named with GBK bytes
    // D2 F4 C9 AB, one note C4 (0x3C) velocity 100 held for 0x81 0x70 delta ticks.
    const auto midiBytes = bytes({
        0x4D, 0x54, 0x68, 0x64, 0x00, 0x00, 0x00, 0x06,
        0x00, 0x00, 0x00, 0x01, 0x03, 0xC0,
        0x4D, 0x54, 0x72, 0x6B, 0x00, 0x00, 0x00, 0x15,
        0x00, 0xFF, 0x03, 0x04, 0xD2, 0xF4, 0xC9, 0xAB,
        0x00, 0x90, 0x3C, 0x64,
        0x81, 0x70, 0x80, 0x3C, 0x00,
        0x00, 0xFF, 0x2F, 0x00,
    });
    writeBytes(midiPath, midiBytes);

    const CapturedOutput converted =
        runCliCapturingBoth({"daw_cli", "midi2json", midiPath.string(), jsonPath.string()});
    CHECK(converted.exitCode == 0);
    CHECK(std::filesystem::exists(jsonPath));
    CHECK(converted.stderrText ==
          "warning: SMF track 1: non-UTF-8 track name replaced with \"Track 1\"\n");

    // The written project is valid JSON and reads back with the default track name.
    const std::string jsonText = readText(jsonPath);
    CHECK(jsonText.find("\"name\": \"Track 1\"") != std::string::npos);
    const daw::io::LoadResult loaded = daw::io::ProjectJson::loadFile(jsonPath);
    CHECK(loaded.project.tracks.size() == 1U);
    CHECK(loaded.project.tracks[0].name == "Track 1");
    CHECK(loaded.project.tracks[0].clips.size() == 1U);
    CHECK(loaded.project.tracks[0].clips[0].notes.size() == 1U);
    CHECK(loaded.project.tracks[0].clips[0].notes[0].pitch == 60);
    CHECK(loaded.project.tracks[0].clips[0].notes[0].durationTicks == 240);

    const CapturedOutput shown =
        runCliCapturingBoth({"daw_cli", "show", jsonPath.string()});
    CHECK(shown.exitCode == 0);
    CHECK(shown.stderrText.empty());
    CHECK(shown.stdoutText.find("tracks=1") != std::string::npos);
    CHECK(shown.stdoutText == "ppq=960 tracks=1 clips=1 notes=1 controlEvents=0\n");
}

namespace {

// Device whose audio thread "exits on an error" immediately: start() succeeds, running()
// reports false right away, and the render callback is never invoked. Stop counts live in
// DeviceStats because runSession destroys the device before the test can read it.
class DeviceExitingAfterStart final : public daw::platform::AudioDevice {
public:
    explicit DeviceExitingAfterStart(DeviceStats* stats) : stats_(stats) {}

    daw::platform::AudioDeviceInfo info() const noexcept override {
        return daw::platform::AudioDeviceInfo{48000, 2, 512};
    }
    bool running() const noexcept override { return false; }
    void start(daw::platform::AudioRenderCallback callback, void* context) override {
        if (callback == nullptr) throw std::runtime_error("DeviceExitingAfterStart: null callback");
        (void)context;
        ++stats_->startCalls;
    }
    void stop() noexcept override { ++stats_->stopCalls; }

private:
    DeviceStats* stats_;
};

struct ExitingDeviceFactory {
    std::vector<DeviceStats> stats;
    int calls = 0;

    daw::cli::AudioDeviceFactory make() {
        return [this]() -> std::unique_ptr<daw::platform::AudioDevice> {
            ++calls;
            stats.emplace_back();
            return std::make_unique<DeviceExitingAfterStart>(&stats.back());
        };
    }
};

const char* kStatusLine =
    "version=0 undoDepth=0 redoDepth=0 tracks=1 clips=1 notes=1 controlEvents=0\n";

}  // namespace

TEST_CASE(cliSessionDeviceExitCleansUpBeforeNextCommand) {
    ExitingDeviceFactory factory;
    // Lines: 0 loop 0 1920, 1 metronome on, 2 play, 3 status, 4 play, 5 stop, 6 play, 7 quit.
    // The device never reports running, so every line after a play first cleans up silently
    // (docs/data-models.md 17.9): status is inactive, the second play starts a new device,
    // stop reports not playing, and the loop/metronome config survives each cleanup.
    const PlaybackRun run = runPlayback(makePlaybackProject(),
                                       "loop 0 1920\n"
                                       "metronome on\n"
                                       "play\n"
                                       "status\n"
                                       "play\n"
                                       "stop\n"
                                       "play\n"
                                       "quit\n",
                                       factory.make());
    CHECK(run.exitCode == 0);
    CHECK(run.errText.empty());
    CHECK(factory.calls == 3);
    CHECK(factory.stats.size() == 3U);
    for (const DeviceStats& stats : factory.stats) {
        CHECK(stats.startCalls == 1);
        CHECK(stats.stopCalls >= 1);
    }
    CHECK(run.outText ==
          std::string("loop: on 0..1920\n") +
              "metronome: on\n" +
              "playing: frames=14400 sampleRate=48000\n" +
              kStatusLine +
              "playback: inactive loop=on 0..1920 metronome=on\n" +
              "playing: frames=14400 sampleRate=48000\n" +
              "not playing\n" +
              "playing: frames=14400 sampleRate=48000\n");
}

TEST_CASE(cliSessionDeviceExitDoesNotPublishSnapshotOnEdit) {
    const auto dir = tempDir();
    const auto batchPath = writePlaybackBatch(
        dir, "session_device_exit_batch.json", 0,
        R"({"op":"set_track_name","args":{"trackId":"t1","name":"Renamed"}})" + std::string());
    ExitingDeviceFactory factory;
    // 0 play, 1 batch (device has exited: edit applies but no snapshot: updated),
    // 2 undo (same), 3 redo (same), 4 quit.
    const PlaybackRun run = runPlayback(makePlaybackProject(),
                                       "play\n"
                                       "batch " + batchPath.string() + "\n"
                                       "undo\n"
                                       "redo\n"
                                       "quit\n",
                                       factory.make());
    CHECK(run.exitCode == 0);
    CHECK(run.errText.empty());
    CHECK(factory.calls == 1);
    CHECK(factory.stats.size() == 1U);
    CHECK(factory.stats[0].stopCalls >= 1);
    CHECK(run.outText ==
          "playing: frames=14400 sampleRate=48000\n"
          "applied: tracks=1 notes=1 controlEvents=0 created=\n"
          "undo: ok\n"
          "redo: ok\n");
}

// ---------------------------------------------------------------------------------------
// v0.10.0 FR-3 (docs/data-models.md 18.6): `daw_cli autosave save <project.json> <slot>` and
// `daw_cli autosave recover <slot> <out.json>`.
// ---------------------------------------------------------------------------------------

namespace {

// Hand-written slot text with raw JSON fragments for the fixed top-level keys (18.3 order).
std::string autosaveSlotText(const std::string& format = "\"daw.autosave\"",
                             const std::string& version = "1",
                             const std::string& generation = "1",
                             const std::string& savedAt = "1798761600",
                             const std::string& project = "\"x\"") {
    return "{\"format\":" + format + ",\"version\":" + version + ",\"generation\":" +
           generation + ",\"savedAtEpochSeconds\":" + savedAt + ",\"project\":" + project + "}";
}

// Minimal JSON string escaping for embedding a project text as the slot's `project` field.
std::string autosaveSlotString(const std::string& text) {
    std::string out = "\"";
    for (const char ch : text) {
        switch (ch) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default: out.push_back(ch); break;
        }
    }
    out.push_back('"');
    return out;
}

}  // namespace

TEST_CASE(cliAutosaveSaveWritesGenerationAndIncrements) {
    const auto dir = tempDir() / "autosave_save";
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
    std::filesystem::create_directories(dir);
    const auto projectPath = dir / "project.json";
    const auto slotPath = dir / "project.autosave";
    daw::io::ProjectJson::save(makeProject(), projectPath);

    const CapturedOutput first =
        runCliCapturingBoth({"daw_cli", "autosave", "save", projectPath.string(), slotPath.string()});
    CHECK(first.exitCode == 0);
    CHECK(first.stdoutText == "autosave: generation=1\n");
    CHECK(first.stderrText.empty());
    CHECK(std::filesystem::exists(slotPath));
    CHECK(daw::io::AutoSave::read(slotPath).info.generation == 1U);

    // A changed project text saved into the same slot bumps the generation to 2.
    const daw::core::Project changed = makeAudioClipProject("take.wav");
    daw::io::ProjectJson::save(changed, projectPath);
    const CapturedOutput second =
        runCliCapturingBoth({"daw_cli", "autosave", "save", projectPath.string(), slotPath.string()});
    CHECK(second.exitCode == 0);
    CHECK(second.stdoutText == "autosave: generation=2\n");
    CHECK(second.stderrText.empty());
    const daw::io::AutoSaveLoad loaded = daw::io::AutoSave::read(slotPath);
    CHECK(loaded.info.generation == 2U);
    CHECK(loaded.project.audioSources.size() == 1U);
    CHECK(loaded.project.audioSources[0].path == "take.wav");
}

TEST_CASE(cliAutosaveSaveKeepsMigrationNoticeAndRejectsFailures) {
    const auto dir = tempDir() / "autosave_save_errors";
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
    std::filesystem::create_directories(dir);

    // A v1 project still migrates through loadProject: the notice goes to stderr, the slot gets v5.
    const auto v1Path = dir / "v1.json";
    writeText(v1Path, v1ProjectText());
    const auto v1Slot = dir / "v1.autosave";
    const CapturedOutput migrated =
        runCliCapturingBoth({"daw_cli", "autosave", "save", v1Path.string(), v1Slot.string()});
    CHECK(migrated.exitCode == 0);
    CHECK(migrated.stdoutText == "autosave: generation=1\n");
    CHECK(migrated.stderrText == kMigrationNotice);

    // Bad JSON reaches loadProject first: Project JSON error, no slot created.
    const auto badPath = dir / "bad.json";
    writeText(badPath, "{ not valid json");
    const auto badSlot = dir / "bad.autosave";
    const CapturedOutput badRun =
        runCliCapturingBoth({"daw_cli", "autosave", "save", badPath.string(), badSlot.string()});
    CHECK(badRun.exitCode == 1);
    CHECK(badRun.stdoutText.empty());
    CHECK(badRun.stderrText.rfind("error: Project JSON: ", 0) == 0);
    CHECK(!std::filesystem::exists(badSlot));

    // Structurally valid JSON that fails project validation: same Project JSON prefix, no slot.
    const auto invalidPath = dir / "invalid_project.json";
    const auto validText = daw::io::ProjectJson::serialize(makeProject());
    const std::string panField = "\"pan\": 0.0";
    const auto panPos = validText.find(panField);
    CHECK(panPos != std::string::npos);
    std::string invalidText = validText;
    invalidText.replace(panPos, panField.size(), "\"pan\": 2.0");
    writeText(invalidPath, invalidText);
    const auto invalidSlot = dir / "invalid.autosave";
    const CapturedOutput invalidRun = runCliCapturingBoth(
        {"daw_cli", "autosave", "save", invalidPath.string(), invalidSlot.string()});
    CHECK(invalidRun.exitCode == 1);
    CHECK(invalidRun.stdoutText.empty());
    CHECK(invalidRun.stderrText ==
          "error: Project JSON: track pan out of range at /tracks/0/pan\n");
    CHECK(!std::filesystem::exists(invalidSlot));

    // A failed save leaves an existing slot untouched (still generation 1, same text).
    const auto keepSlot = dir / "keep.autosave";
    const auto validPath = dir / "valid.json";
    daw::io::ProjectJson::save(makeProject(), validPath);
    const CapturedOutput okRun =
        runCliCapturingBoth({"daw_cli", "autosave", "save", validPath.string(), keepSlot.string()});
    CHECK(okRun.exitCode == 0);
    const std::string slotBefore = readText(keepSlot);
    const CapturedOutput failedOverwrite =
        runCliCapturingBoth({"daw_cli", "autosave", "save", invalidPath.string(), keepSlot.string()});
    CHECK(failedOverwrite.exitCode == 1);
    CHECK(failedOverwrite.stdoutText.empty());
    CHECK(failedOverwrite.stderrText.rfind("error: Project JSON: ", 0) == 0);
    CHECK(readText(keepSlot) == slotBefore);
    CHECK(daw::io::AutoSave::read(keepSlot).info.generation == 1U);

    // Missing project file: Project JSON cannot open, no slot created.
    const auto missingProject = dir / "missing.json";
    const auto missingSlot = dir / "missing.autosave";
    const CapturedOutput missingRun = runCliCapturingBoth(
        {"daw_cli", "autosave", "save", missingProject.string(), missingSlot.string()});
    CHECK(missingRun.exitCode == 1);
    CHECK(missingRun.stdoutText.empty());
    CHECK(missingRun.stderrText ==
          "error: Project JSON: cannot open file: " + missingProject.string() + "\n");
    CHECK(!std::filesystem::exists(missingSlot));

    // Slot path is a directory: AutoSave's directory message, directory stays empty.
    const auto slotDir = dir / "slot_dir";
    std::filesystem::create_directories(slotDir);
    const CapturedOutput dirRun =
        runCliCapturingBoth({"daw_cli", "autosave", "save", validPath.string(), slotDir.string()});
    CHECK(dirRun.exitCode == 1);
    CHECK(dirRun.stdoutText.empty());
    CHECK(dirRun.stderrText ==
          "error: AutoSave: output path is a directory: " + slotDir.string() + "\n");
    CHECK(std::filesystem::is_directory(slotDir));
    CHECK(std::filesystem::is_empty(slotDir));
}

TEST_CASE(cliAutosaveRecoverRestoresProjectAndKeepsRelativeAudioPaths) {
    const auto dir = tempDir() / "autosave_recover";
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
    std::filesystem::create_directories(dir / "a");
    std::filesystem::create_directories(dir / "b");

    // Audio-clip fixture: 1 track, 0 notes, 0 control events, one relative source "take.wav".
    const auto projectPath = dir / "a" / "project.json";
    daw::io::ProjectJson::save(makeProject(), projectPath);
    const auto slotPath = dir / "project.autosave";
    CHECK(runCliCapturingBoth({"daw_cli", "autosave", "save", projectPath.string(), slotPath.string()})
              .exitCode == 0);
    // Change the project text and save again so the recovered slot is generation 2.
    const daw::core::Project second = makeAudioClipProject("take.wav");
    daw::io::ProjectJson::save(second, projectPath);
    const CapturedOutput saved = runCliCapturingBoth(
        {"daw_cli", "autosave", "save", projectPath.string(), slotPath.string()});
    CHECK(saved.exitCode == 0);
    CHECK(saved.stdoutText == "autosave: generation=2\n");

    // Recovery into another directory keeps the relative audioSources[].path as stored
    // (no 17.2 rebase, unlike edit): it resolves against out.json's directory.
    const auto outPath = dir / "b" / "out.json";
    const CapturedOutput recovered = runCliCapturingBoth(
        {"daw_cli", "autosave", "recover", slotPath.string(), outPath.string()});
    CHECK(recovered.exitCode == 0);
    CHECK(recovered.stdoutText == "recovered: generation=2 tracks=1 notes=0 controlEvents=0\n");
    CHECK(recovered.stderrText.empty());
    CHECK(readText(outPath) == readText(projectPath));
    CHECK(audioSourcePathOf(outPath) == "take.wav");

    // The recovered file passes `show`.
    const CapturedOutput shown =
        runCliCapturingBoth({"daw_cli", "show", outPath.string()});
    CHECK(shown.exitCode == 0);
    CHECK(shown.stderrText.empty());
    CHECK(shown.stdoutText == "ppq=960 tracks=1 clips=1 notes=0 controlEvents=0\n");

    // Recovery of the note/control-event fixture: exact counts, identical text, show and edit.
    const auto notesProject = dir / "a" / "notes_project.json";
    daw::io::ProjectJson::save(makeProject(), notesProject);
    const auto notesSlot = dir / "notes.autosave";
    CHECK(runCliCapturingBoth(
              {"daw_cli", "autosave", "save", notesProject.string(), notesSlot.string()})
              .exitCode == 0);
    const auto notesOut = dir / "b" / "notes_out.json";
    const CapturedOutput notesRecovered = runCliCapturingBoth(
        {"daw_cli", "autosave", "recover", notesSlot.string(), notesOut.string()});
    CHECK(notesRecovered.exitCode == 0);
    CHECK(notesRecovered.stdoutText ==
          "recovered: generation=1 tracks=1 notes=2 controlEvents=2\n");
    CHECK(notesRecovered.stderrText.empty());
    CHECK(readText(notesOut) == readText(notesProject));
    const CapturedOutput notesShown =
        runCliCapturingBoth({"daw_cli", "show", notesOut.string()});
    CHECK(notesShown.exitCode == 0);
    CHECK(notesShown.stderrText.empty());
    CHECK(notesShown.stdoutText ==
          "ppq=960 tracks=1 clips=1 notes=2 controlEvents=2\n");

    const auto batchPath = dir / "rename.json";
    writeText(batchPath, kRenameAudioTrackBatch);
    const auto editedOut = dir / "b" / "edited.json";
    const CapturedOutput edited = runCliCapturingBoth(
        {"daw_cli", "edit", notesOut.string(), batchPath.string(), editedOut.string()});
    CHECK(edited.exitCode == 0);
    CHECK(edited.stderrText.empty());
    CHECK(daw::io::ProjectJson::load(editedOut).tracks[0].name == "Renamed");
}

TEST_CASE(cliAutosaveRecoverRejectsMissingDirectoryAndCorruptSlots) {
    const auto dir = tempDir() / "autosave_recover_errors";
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
    std::filesystem::create_directories(dir);
    const auto outPath = dir / "out.json";

    // Missing slot: cannot open, no output.
    const auto missingSlot = dir / "missing.autosave";
    const CapturedOutput missingRun = runCliCapturingBoth(
        {"daw_cli", "autosave", "recover", missingSlot.string(), outPath.string()});
    CHECK(missingRun.exitCode == 1);
    CHECK(missingRun.stdoutText.empty());
    CHECK(missingRun.stderrText ==
          "error: AutoSave: cannot open file: " + missingSlot.string() + "\n");
    CHECK(!std::filesystem::exists(outPath));

    // Slot path is a directory: same cannot-open message, no output.
    const auto slotDir = dir / "slot_dir";
    std::filesystem::create_directories(slotDir);
    const CapturedOutput dirRun = runCliCapturingBoth(
        {"daw_cli", "autosave", "recover", slotDir.string(), outPath.string()});
    CHECK(dirRun.exitCode == 1);
    CHECK(dirRun.stdoutText.empty());
    CHECK(dirRun.stderrText ==
          "error: AutoSave: cannot open file: " + slotDir.string() + "\n");
    CHECK(!std::filesystem::exists(outPath));

    // Corrupt slots: each error message is the AutoSave message with the `error: ` prefix and
    // no output is written.
    const auto expectCorrupt = [&](const std::string& name, const std::string& slotText,
                                   const std::string& expectedStderr, bool exact) {
        const auto slot = dir / (name + ".autosave");
        writeText(slot, slotText);
        const auto out = dir / (name + "_out.json");
        std::filesystem::remove(out);
        const CapturedOutput run =
            runCliCapturingBoth({"daw_cli", "autosave", "recover", slot.string(), out.string()});
        CHECK(run.exitCode == 1);
        CHECK(run.stdoutText.empty());
        if (exact) {
            CHECK(run.stderrText == expectedStderr);
        } else {
            CHECK(run.stderrText.rfind(expectedStderr, 0) == 0);
        }
        CHECK(!std::filesystem::exists(out));
    };
    expectCorrupt("bad_json", "not json",
                  "error: AutoSave: invalid JSON: ", false);
    expectCorrupt("non_object", "[1,2,3]",
                  "error: AutoSave: root must be an object\n", true);
    expectCorrupt("missing_format", "{\"version\":1}",
                  "error: AutoSave: format is required at /format\n", true);
    expectCorrupt("bad_format", autosaveSlotText("\"other\""),
                  "error: AutoSave: unsupported format\n", true);
    expectCorrupt("bad_version", autosaveSlotText("\"daw.autosave\"", "2"),
                  "error: AutoSave: unsupported version 2\n", true);
    expectCorrupt("zero_generation", autosaveSlotText("\"daw.autosave\"", "1", "0"),
                  "error: AutoSave: generation must be at least 1 at /generation\n", true);
    expectCorrupt("bad_project_field", autosaveSlotText("\"daw.autosave\"", "1", "1", "0", "1"),
                  "error: AutoSave: project must be a string at /project\n", true);
    expectCorrupt("invalid_project",
                  autosaveSlotText("\"daw.autosave\"", "1", "1", "0", autosaveSlotString("[]")),
                  "error: AutoSave: invalid project: Project JSON: root must be an object\n", true);
    expectCorrupt("invalid_project_json",
                  autosaveSlotText("\"daw.autosave\"", "1", "1", "0",
                                   autosaveSlotString("{bad")),
                  "error: AutoSave: invalid project: Project JSON: invalid JSON: ", false);
}

TEST_CASE(cliAutosaveRecoverRejectsDirectoryOutput) {
    const auto dir = tempDir() / "autosave_recover_outdir";
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
    std::filesystem::create_directories(dir);
    const auto projectPath = dir / "project.json";
    daw::io::ProjectJson::save(makeProject(), projectPath);
    const auto slotPath = dir / "project.autosave";
    CHECK(runCliCapturingBoth({"daw_cli", "autosave", "save", projectPath.string(), slotPath.string()})
              .exitCode == 0);
    const auto outDir = dir / "out_dir";
    std::filesystem::create_directories(outDir);

    const CapturedOutput run = runCliCapturingBoth(
        {"daw_cli", "autosave", "recover", slotPath.string(), outDir.string()});
    CHECK(run.exitCode == 1);
    CHECK(run.stdoutText.empty());
    CHECK(run.stderrText ==
          "error: Project JSON: output path is a directory: " + outDir.string() + "\n");
    CHECK(std::filesystem::is_directory(outDir));
    CHECK(std::filesystem::is_empty(outDir));
}

TEST_CASE(cliAutosaveRejectsBadArguments) {
    const std::string usageLine = "  daw_cli autosave save <project.json> <slot>\n"
                                  "  daw_cli autosave recover <slot> <out.json>\n";
    {
        const CapturedOutput run = runCliCapturingBoth({"daw_cli", "autosave"});
        CHECK(run.exitCode == 2);
        CHECK(run.stdoutText.empty());
        CHECK(run.stderrText.find("usage:") != std::string::npos);
        CHECK(run.stderrText.find(usageLine) != std::string::npos);
    }
    {
        // Subcommand check runs before the argument count: 3, 5 and 6 args with an unknown
        // subcommand all report the unknown subcommand first.
        for (const std::vector<std::string>& args :
             {std::vector<std::string>{"daw_cli", "autosave", "bogus"},
              std::vector<std::string>{"daw_cli", "autosave", "bogus", "a", "b"},
              std::vector<std::string>{"daw_cli", "autosave", "bogus", "a", "b", "c"}}) {
            const CapturedOutput run = runCliCapturingBoth(args);
            CHECK(run.exitCode == 2);
            CHECK(run.stdoutText.empty());
            CHECK(run.stderrText.rfind("unknown command: bogus\n", 0) == 0);
            CHECK(run.stderrText.find("usage:") != std::string::npos);
        }
    }
    {
        // Wrong argument counts for known subcommands: 3, 4 and 6 args all print usage.
        for (const std::vector<std::string>& args :
             {std::vector<std::string>{"daw_cli", "autosave", "save"},
              std::vector<std::string>{"daw_cli", "autosave", "save", "a"},
              std::vector<std::string>{"daw_cli", "autosave", "save", "a", "b", "c"},
              std::vector<std::string>{"daw_cli", "autosave", "recover"},
              std::vector<std::string>{"daw_cli", "autosave", "recover", "a"},
              std::vector<std::string>{"daw_cli", "autosave", "recover", "a", "b", "c"}}) {
            const CapturedOutput run = runCliCapturingBoth(args);
            CHECK(run.exitCode == 2);
            CHECK(run.stdoutText.empty());
            CHECK(run.stderrText.find("usage:") != std::string::npos);
            CHECK(run.stderrText.find("unknown command") == std::string::npos);
        }
    }
    {
        // The two autosave lines follow the session line in the usage text.
        const CapturedOutput run = runCliCapturingBoth({"daw_cli"});
        CHECK(run.exitCode == 2);
        CHECK(run.stdoutText.empty());
        const std::string sessionLine = "  daw_cli session <project.json>\n";
        const auto sessionPos = run.stderrText.find(sessionLine);
        CHECK(sessionPos != std::string::npos);
        CHECK(run.stderrText.find(usageLine) == sessionPos + sessionLine.size());
    }
}
