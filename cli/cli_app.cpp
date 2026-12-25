#include "cli_app.hpp"

#include "daw/core/editor.hpp"
#include "daw/core/query.hpp"
#include "daw/engine/playback.hpp"
#include "daw/engine/render_snapshot.hpp"
#include "daw/engine/renderer.hpp"
#include "daw/io/command_json.hpp"
#include "daw/io/midi_importer.hpp"
#include "daw/io/project_json.hpp"
#include "daw/io/query_json.hpp"
#include "daw/io/smf_reader.hpp"
#include "daw/io/wav_writer.hpp"
#include "daw/platform/audio_device.hpp"

#include <charconv>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif


namespace daw::cli {
namespace {

// The signal handler may only store a sig_atomic_t (async-signal-safe); the playback
// loop polls this flag and does all teardown on the control thread.
volatile std::sig_atomic_t gStopRequested = 0;

#ifndef _WIN32
void handleInterrupt(int) {
    gStopRequested = 1;
}
#endif

#ifdef _WIN32
// MinGW's std::signal(SIGINT, ...) only covers the console Ctrl+C dispatcher; a
// CTRL_BREAK sent to the process group (and console close) kills the process instead.
// A console control handler catches all three and writes the same sig_atomic_t flag.
BOOL WINAPI handleConsoleControl(DWORD controlType) {
    if (controlType == CTRL_C_EVENT || controlType == CTRL_BREAK_EVENT ||
        controlType == CTRL_CLOSE_EVENT) {
        gStopRequested = 1;
        return TRUE;
    }
    return FALSE;
}
#endif

std::string pathToUtf8(const std::filesystem::path& path) {
    const std::u8string utf8 = path.u8string();
    return std::string(reinterpret_cast<const char*>(utf8.data()), utf8.size());
}

std::filesystem::path pathFromUtf8(std::string_view text) {
    const auto* begin = reinterpret_cast<const char8_t*>(text.data());
    return std::filesystem::path(std::u8string(begin, begin + text.size()));
}

struct PlayOptions {
    std::filesystem::path projectPath;
    bool hasSeconds = false;
    double seconds = 0.0;
};

// Accepts `play <project> [--seconds N]` only: exactly 3 args, or 5 with args[3] equal
// to "--seconds" and N a finite positive number consumed in full (FR-8).
bool parsePlayArgs(const std::vector<std::string>& args, PlayOptions& options) {
    if (args.size() != 3 && args.size() != 5) return false;
    if (args.size() == 5) {
        if (args[3] != "--seconds") return false;
        const std::string& text = args[4];
        double seconds = 0.0;
        const char* end = text.data() + text.size();
        const auto result = std::from_chars(text.data(), end, seconds);
        if (result.ec != std::errc{} || result.ptr != end || !std::isfinite(seconds) ||
            !(seconds > 0.0)) {
            return false;
        }
        options.hasSeconds = true;
        options.seconds = seconds;
    }
    options.projectPath = pathFromUtf8(args[2]);
    return true;
}

void printUsage(std::ostream& out) {
    out << "usage:\n"
        << "  daw_cli midi2json <in.mid> <out.json>\n"
        << "  daw_cli json2midi <in.json> <out.mid>\n"
        << "  daw_cli edit <project.json> <commands.json> <output.json>\n"
        << "  daw_cli show <project.json>\n"
        << "  daw_cli notes <project.json> <clipId>\n"
        << "  daw_cli controls <project.json> <clipId>\n"
        << "  daw_cli render <project.json> <out.wav>\n"
        << "  daw_cli play <project.json> [--seconds N]\n"
        << "  daw_cli query <project.json> <query.json>\n"
        << "  daw_cli automation <project.json> <trackId>\n"
        << "  daw_cli session <project.json>\n";
}

// Every command that reads a project goes through loadProject so the v1 migration notice
// (docs/decisions/0001-model-v2-decisions.md decision 5) is printed consistently.
daw::core::Project loadProject(const std::filesystem::path& path) {
    daw::io::LoadResult loaded = daw::io::ProjectJson::loadFile(path);
    if (loaded.migratedFromV1) {
        std::cerr << "note: migrated project from version 1 to version 2\n";
    }
    return std::move(loaded.project);
}

// Paths are constructed from UTF-8 so non-ASCII names survive on any code page.
int midiToJson(const std::filesystem::path& inPath, const std::filesystem::path& outPath) {
    const daw::io::SmfFile smfFile = daw::io::SmfReader::readFile(inPath);
    const daw::io::ImportResult imported = daw::io::importSmf(smfFile);
    daw::io::ProjectJson::save(imported.project, outPath);

    std::cout << "tracks=" << imported.report.dawTracks
              << " notes=" << imported.report.notes
              << " controlEvents=" << imported.report.controlEvents << '\n';
    for (const auto& warning : imported.report.warnings) {
        std::cerr << "warning: " << warning << '\n';
    }
    std::cout << "saved: " << pathToUtf8(outPath) << '\n';
    return 0;
}

void writeBytesAtomically(const std::filesystem::path& path, const std::vector<std::uint8_t>& bytes) {
    std::filesystem::path tempPath = path;
    tempPath += ".tmp";
    {
        std::ofstream output(tempPath, std::ios::binary | std::ios::trunc);
        if (!output) throw std::runtime_error("cannot open output file: " + pathToUtf8(tempPath));
        output.write(
            reinterpret_cast<const char*>(bytes.data()),
            static_cast<std::streamsize>(bytes.size()));
        output.flush();
        if (!output) {
            output.close();
            std::error_code ignored;
            std::filesystem::remove(tempPath, ignored);
            throw std::runtime_error("failed to write output file: " + pathToUtf8(tempPath));
        }
    }
    std::error_code error;
    std::filesystem::rename(tempPath, path, error);
    if (error) {
        std::error_code removeError;
        std::filesystem::remove(path, removeError);
        error.clear();
        std::filesystem::rename(tempPath, path, error);
        if (error) {
            std::error_code ignored;
            std::filesystem::remove(tempPath, ignored);
            throw std::runtime_error("failed to replace output file: " + pathToUtf8(path));
        }
    }
}

int jsonToMidi(const std::filesystem::path& inPath, const std::filesystem::path& outPath) {
    const daw::core::Project project = loadProject(inPath);
    daw::io::ExportReport report;
    const std::vector<std::uint8_t> bytes = daw::io::exportSmf(project, report);
    writeBytesAtomically(outPath, bytes);

    std::cout << "tracks=" << report.tracks
              << " notes=" << report.notes
              << " controlEvents=" << report.controlEvents << '\n';
    std::cout << "saved: " << pathToUtf8(outPath) << '\n';
    return 0;
}

// The project JSON format has no version field, so one `edit` invocation is one editing
// session starting at Editor version 0: the command file's top-level baseVersion must be
// 0 unless a future format persists the version.
int editProject(const std::filesystem::path& inPath, const std::filesystem::path& commandsPath,
                const std::filesystem::path& outPath) {
    daw::core::Editor editor(loadProject(inPath));
    const daw::io::CommandBatch batch = daw::io::CommandJson::loadFile(commandsPath);
    const daw::core::CommandResult result =
        editor.executeBatch(batch.commands, batch.baseVersion);
    daw::io::ProjectJson::save(editor.project(), outPath);

    const daw::core::ProjectSummary summary = daw::core::summarizeProject(editor.project());
    std::cout << "tracks=" << summary.tracks
              << " notes=" << summary.notes
              << " controlEvents=" << summary.controlEvents
              << " created=";
    for (std::size_t i = 0; i < result.createdIds.size(); ++i) {
        if (i > 0) std::cout << ',';
        std::cout << result.createdIds[i];
    }
    std::cout << '\n';
    return 0;
}

int showProject(const std::filesystem::path& inPath) {
    const daw::core::Project project = loadProject(inPath);
    std::cout << daw::io::QueryJson::showLine(daw::core::summarizeProject(project)) << '\n';
    return 0;
}

// Unknown clipId is an explicit error (exit code non-zero), matching the query API's
// std::nullopt result (core/include/daw/core/query.hpp).
int printNotes(const std::filesystem::path& inPath, const std::string& clipId) {
    const daw::core::Project project = loadProject(inPath);
    const auto notes = daw::core::notesOfClip(project, clipId);
    if (!notes) throw std::runtime_error("clip '" + clipId + "' does not exist");
    std::cout << daw::io::QueryJson::notes(*notes) << '\n';
    return 0;
}

int printControls(const std::filesystem::path& inPath, const std::string& clipId) {
    const daw::core::Project project = loadProject(inPath);
    const auto events = daw::core::controlEventsOfClip(project, clipId);
    if (!events) throw std::runtime_error("clip '" + clipId + "' does not exist");
    std::cout << daw::io::QueryJson::controlEvents(*events) << '\n';
    return 0;
}

// Reads a daw.query file and prints its result array. The project is loaded first so a
// v1 migration notice is emitted even when the query file cannot be opened (docs/data-models.md
// 11.4); the open failure has no JSON prefix because the file is not a project or command file.
int runQueryFile(const std::filesystem::path& inPath, const std::filesystem::path& queryPath) {
    const daw::core::Project project = loadProject(inPath);
    std::ifstream input(queryPath, std::ios::binary);
    if (!input) throw std::runtime_error("cannot open file: " + pathToUtf8(queryPath));
    const std::string text((std::istreambuf_iterator<char>(input)),
                           std::istreambuf_iterator<char>());
    std::cout << daw::io::QueryJson::run(project, text) << '\n';
    return 0;
}

int printAutomation(const std::filesystem::path& inPath, const std::string& trackId) {
    const daw::core::Project project = loadProject(inPath);
    const auto lanes = daw::core::automationOfTrack(project, trackId);
    if (!lanes) throw std::runtime_error("track '" + trackId + "' does not exist");
    std::cout << daw::io::QueryJson::automation(*lanes) << '\n';
    return 0;
}

// The engine only sees a RenderSnapshot, so rendering a project is a straight pipeline:
// project -> snapshot -> offline render -> WAV writer (docs/decisions/0002 decision 4).
int renderProject(const std::filesystem::path& inPath, const std::filesystem::path& outPath) {
    const daw::core::Project project = loadProject(inPath);
    const daw::engine::RenderSnapshot snapshot = daw::engine::buildRenderSnapshot(project);
    const daw::engine::OfflineRenderResult result =
        daw::engine::renderOffline(snapshot, {48000, 512});
    daw::io::WavWriter::save(
        outPath, result.interleaved.data(), result.frameCount,
        daw::io::WavFormat{result.sampleRate, result.channels, 16});

    std::ostringstream duration;
    duration << std::fixed << std::setprecision(3)
             << static_cast<double>(result.frameCount) / static_cast<double>(result.sampleRate);
    std::cout << "rendered: sampleRate=" << result.sampleRate
              << " channels=" << result.channels
              << " frames=" << result.frameCount
              << " duration=" << duration.str() << "s\n";
    return 0;
}

// A local's destructor runs before locals declared earlier: C++ destroys locals in
// reverse declaration order, so the guard is declared after the session to stop the
// device (joining its audio thread) before the session the callback context points to
// is destroyed on an exception path.
struct DeviceStopGuard {
    daw::platform::AudioDevice* device = nullptr;
    ~DeviceStopGuard() {
        if (device != nullptr) device->stop();
    }
};

int playProject(const PlayOptions& options) {
    gStopRequested = 0;
    const daw::core::Project project = loadProject(options.projectPath);
    daw::engine::RenderSnapshot snapshot = daw::engine::buildRenderSnapshot(project);
    const auto device = daw::platform::createDefaultAudioDevice();

    // blockSize comes from the pre-start request value; the session only needs it for
    // split sizes, the rendered frames do not depend on it (FR-8).
    const daw::platform::AudioDeviceInfo before = device->info();
    const daw::engine::RenderConfig config{before.sampleRate, before.bufferFrames};
    daw::engine::PlaybackSession session(std::move(snapshot), config);
    // Declared after session so it is destroyed first: device->stop() then runs while
    // session is still alive (see DeviceStopGuard).
    const DeviceStopGuard stopGuard{device.get()};

    device->start(&daw::engine::PlaybackSession::renderCallback, &session);
    session.play();
    const daw::platform::AudioDeviceInfo after = device->info();

    const std::uint64_t totalFrames = session.totalFrames();
    std::ostringstream duration;
    duration << std::fixed << std::setprecision(3)
             << static_cast<double>(totalFrames) / static_cast<double>(after.sampleRate);
    std::cout << "device: sampleRate=" << after.sampleRate
              << " channels=" << after.channels
              << " bufferFrames=" << after.bufferFrames << '\n';
    std::cout << "playback: frames=" << totalFrames
              << " duration=" << duration.str() << "s\n";

#ifdef _WIN32
    const BOOL handlerInstalled = SetConsoleCtrlHandler(handleConsoleControl, TRUE);
#else
    const auto previousHandler = std::signal(SIGINT, handleInterrupt);
#endif
    const auto start = std::chrono::steady_clock::now();
    while (!session.finished() && gStopRequested == 0) {
        if (options.hasSeconds) {
            const std::chrono::duration<double> elapsed = std::chrono::steady_clock::now() - start;
            if (elapsed.count() >= options.seconds) break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }

    session.stop();
    device->stop();
#ifdef _WIN32
    if (handlerInstalled != FALSE) SetConsoleCtrlHandler(handleConsoleControl, FALSE);
#else
    if (previousHandler != SIG_ERR) std::signal(SIGINT, previousHandler);
#endif
    return 0;
}

// docs/data-models.md 11.5: fixed help text. Lines for play/stop/loop/metronome are
// part of the frozen text even before those commands are handled.
constexpr const char* kSessionHelp =
    "commands:\n"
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

// Session-level playback configuration; it lives outside the Project and survives
// stop/play (docs/data-models.md 11.5). No command in this build changes it yet.
struct SessionPlaybackConfig {
    bool loopEnabled = false;
    daw::core::Tick loopStart = 0;
    daw::core::Tick loopEnd = 0;
    bool metronomeEnabled = false;
};

// Second line of `status`: the inactive template of docs/data-models.md 11.5 rendered
// from the session-layer loop/metronome configuration.
std::string playbackStatusLine(const SessionPlaybackConfig& config) {
    std::ostringstream line;
    line << "playback: inactive loop=";
    if (config.loopEnabled) {
        line << "on " << config.loopStart << ".." << config.loopEnd;
    } else {
        line << "off";
    }
    line << " metronome=" << (config.metronomeEnabled ? "on" : "off");
    return line.str();
}

void writeError(std::ostream& err, const std::string& message) {
    err << "error: " << message << '\n';
}

// Splits one input line per docs/data-models.md 11.5: trim spaces/tabs and the CR of a
// CRLF line end, ignore blank lines, split name at the first space/tab, trim the argument
// again, and strip one pair of matching outer quotes. Returns false for blank lines.
bool parseSessionLine(const std::string& raw, std::string& name, std::string& argument) {
    const auto isTrimmed = [](char c) { return c == ' ' || c == '\t' || c == '\r'; };
    std::size_t begin = 0;
    std::size_t end = raw.size();
    while (begin < end && isTrimmed(raw[begin])) ++begin;
    while (end > begin && isTrimmed(raw[end - 1])) --end;
    if (begin == end) return false;

    std::size_t nameEnd = begin;
    while (nameEnd < end && !isTrimmed(raw[nameEnd])) ++nameEnd;
    name = raw.substr(begin, nameEnd - begin);
    std::size_t argBegin = nameEnd;
    while (argBegin < end && isTrimmed(raw[argBegin])) ++argBegin;
    std::size_t argEnd = end;
    while (argEnd > argBegin && isTrimmed(raw[argEnd - 1])) --argEnd;
    argument = raw.substr(argBegin, argEnd - argBegin);
    if (argument.size() >= 2 && argument.front() == argument.back() &&
        (argument.front() == '"' || argument.front() == '\'')) {
        argument = argument.substr(1, argument.size() - 2);
    }
    return true;
}

}  // namespace

int runSession(daw::core::Editor& editor, std::istream& in, std::ostream& out,
               std::ostream& err, AudioDeviceFactory deviceFactory) {
    (void)deviceFactory;  // Playback commands are not handled yet (FR-5).
    SessionPlaybackConfig playbackConfig;

    std::string line;
    while (std::getline(in, line)) {
        std::string name;
        std::string argument;
        if (!parseSessionLine(line, name, argument)) continue;

        if (name == "quit" || name == "exit") return 0;

        if (name == "status") {
            const daw::core::ProjectSummary summary =
                daw::core::summarizeProject(editor.project());
            out << "version=" << editor.version()
                << " undoDepth=" << editor.undoDepth()
                << " redoDepth=" << editor.redoDepth()
                << " tracks=" << summary.tracks
                << " clips=" << summary.clips
                << " notes=" << summary.notes
                << " controlEvents=" << summary.controlEvents << '\n';
            out << playbackStatusLine(playbackConfig) << '\n';
        } else if (name == "show") {
            out << daw::io::QueryJson::showLine(daw::core::summarizeProject(editor.project()))
                << '\n';
        } else if (name == "undo") {
            out << (editor.undo() ? "undo: ok\n" : "undo: nothing to undo\n");
        } else if (name == "redo") {
            out << (editor.redo() ? "redo: ok\n" : "redo: nothing to redo\n");
        } else if (name == "help") {
            out << kSessionHelp;
        } else if (name == "batch") {
            if (argument.empty()) {
                writeError(err, "batch requires a commands file");
                continue;
            }
            try {
                const daw::io::CommandBatch batch =
                    daw::io::CommandJson::loadFile(pathFromUtf8(argument));
                const daw::core::CommandResult result =
                    editor.executeBatch(batch.commands, batch.baseVersion);
                const daw::core::ProjectSummary summary =
                    daw::core::summarizeProject(editor.project());
                out << "applied: tracks=" << summary.tracks
                    << " notes=" << summary.notes
                    << " controlEvents=" << summary.controlEvents << " created=";
                for (std::size_t i = 0; i < result.createdIds.size(); ++i) {
                    if (i > 0) out << ',';
                    out << result.createdIds[i];
                }
                out << '\n';
            } catch (const std::exception& error) {
                writeError(err, error.what());
            }
        } else if (name == "notes") {
            if (argument.empty()) {
                writeError(err, "notes requires a clip id");
                continue;
            }
            const auto notes = daw::core::notesOfClip(editor.project(), argument);
            if (!notes) {
                writeError(err, "clip '" + argument + "' does not exist");
                continue;
            }
            out << daw::io::QueryJson::notes(*notes) << '\n';
        } else if (name == "controls") {
            if (argument.empty()) {
                writeError(err, "controls requires a clip id");
                continue;
            }
            const auto events = daw::core::controlEventsOfClip(editor.project(), argument);
            if (!events) {
                writeError(err, "clip '" + argument + "' does not exist");
                continue;
            }
            out << daw::io::QueryJson::controlEvents(*events) << '\n';
        } else if (name == "automation") {
            if (argument.empty()) {
                writeError(err, "automation requires a track id");
                continue;
            }
            const auto lanes = daw::core::automationOfTrack(editor.project(), argument);
            if (!lanes) {
                writeError(err, "track '" + argument + "' does not exist");
                continue;
            }
            out << daw::io::QueryJson::automation(*lanes) << '\n';
        } else if (name == "save") {
            if (argument.empty()) {
                writeError(err, "save requires a path");
                continue;
            }
            try {
                daw::io::ProjectJson::save(editor.project(), pathFromUtf8(argument));
                out << "saved: " << argument << '\n';
            } catch (const std::exception& error) {
                writeError(err, error.what());
            }
        } else {
            writeError(err, "unknown command: " + name);
        }
    }
    return 0;
}

int run(int argc, char** argv) {
    std::vector<std::string> args;
    args.reserve(static_cast<std::size_t>(argc));
    for (int i = 0; i < argc; ++i) args.emplace_back(argv[i]);

    if (args.size() < 2) {
        printUsage(std::cerr);
        return 2;
    }
    const std::string& command = args[1];
    const bool known = command == "midi2json" || command == "json2midi" || command == "edit" ||
                       command == "show" || command == "notes" || command == "controls" ||
                       command == "render" || command == "play" || command == "query" ||
                       command == "automation" || command == "session";
    if (!known) {
        std::cerr << "unknown command: " << command << '\n';
        printUsage(std::cerr);
        return 2;
    }
    PlayOptions playOptions;
    if (command == "play") {
        if (!parsePlayArgs(args, playOptions)) {
            printUsage(std::cerr);
            return 2;
        }
    } else {
        std::size_t expectedArgs = 4;
        if (command == "edit") {
            expectedArgs = 5;
        } else if (command == "show") {
            expectedArgs = 3;
        } else if (command == "session") {
            expectedArgs = 3;
        }
        if (args.size() != expectedArgs) {
            printUsage(std::cerr);
            return 2;
        }
    }

    try {
        if (command == "midi2json") {
            return midiToJson(pathFromUtf8(args[2]), pathFromUtf8(args[3]));
        }
        if (command == "json2midi") {
            return jsonToMidi(pathFromUtf8(args[2]), pathFromUtf8(args[3]));
        }
        if (command == "edit") {
            return editProject(pathFromUtf8(args[2]), pathFromUtf8(args[3]), pathFromUtf8(args[4]));
        }
        if (command == "show") {
            return showProject(pathFromUtf8(args[2]));
        }
        if (command == "notes") {
            return printNotes(pathFromUtf8(args[2]), args[3]);
        }
        if (command == "render") {
            return renderProject(pathFromUtf8(args[2]), pathFromUtf8(args[3]));
        }
        if (command == "play") {
            return playProject(playOptions);
        }
        if (command == "query") {
            return runQueryFile(pathFromUtf8(args[2]), pathFromUtf8(args[3]));
        }
        if (command == "automation") {
            return printAutomation(pathFromUtf8(args[2]), args[3]);
        }
        if (command == "session") {
            daw::core::Editor editor(loadProject(pathFromUtf8(args[2])));
            return runSession(editor, std::cin, std::cout, std::cerr,
                              &daw::platform::createDefaultAudioDevice);
        }
        return printControls(pathFromUtf8(args[2]), args[3]);
    } catch (const std::exception& error) {
        std::cerr << "error: " << error.what() << '\n';
        return 1;
    }
}

}  // namespace daw::cli
