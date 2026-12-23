#include "cli_app.hpp"
#include "smf_builder.hpp"
#include "test_framework.hpp"

#include "daw/core/document.hpp"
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

const char* kMigrationNotice = "note: migrated project from version 1 to version 2\n";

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
    CHECK(saved.find("\"version\": 2,") != std::string::npos);
    CHECK(saved.find("\"name\": \"New\"") != std::string::npos);

    // The saved v2 file no longer triggers the notice.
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
    CHECK(firstText.find("\"version\": 2,") != std::string::npos);
    CHECK(firstText == readText(secondJson));
}
