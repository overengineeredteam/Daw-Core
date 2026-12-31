#include "cli_app.hpp"

#include "daw/core/editor.hpp"
#include "daw/core/query.hpp"
#include "daw/engine/playback.hpp"
#include "daw/engine/render_snapshot.hpp"
#include "daw/engine/renderer.hpp"
#include "daw/io/autosave.hpp"
#include "daw/io/command_json.hpp"
#include "daw/io/midi_importer.hpp"
#include "daw/io/project_json.hpp"
#include "daw/io/query_json.hpp"
#include "daw/io/smf_reader.hpp"
#include "daw/io/wav_reader.hpp"
#include "daw/io/wav_writer.hpp"
#include "daw/platform/audio_device.hpp"

#include <charconv>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <string_view>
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
        << "  daw_cli session <project.json>\n"
        << "  daw_cli autosave save <project.json> <slot>\n"
        << "  daw_cli autosave recover <slot> <out.json>\n";
}

// Every command that reads a project goes through loadProject so the migration notice
// (docs/data-models.md 13.3) is printed consistently.
daw::core::Project loadProject(const std::filesystem::path& path) {
    daw::io::LoadResult loaded = daw::io::ProjectJson::loadFile(path);
    if (loaded.sourceVersion < daw::io::ProjectJson::kVersion) {
        std::cerr << "note: migrated project from version " << loaded.sourceVersion
                  << " to version " << daw::io::ProjectJson::kVersion << "\n";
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
    // Check the target before creating a temp file: a directory target must stay untouched,
    // and the replace step must never delete the old target.
    std::error_code ec;
    if (std::filesystem::is_directory(path, ec)) {
        throw std::runtime_error("output path is a directory: " + pathToUtf8(path));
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
        throw std::runtime_error("cannot open output file: " + pathToUtf8(tempPath));
    }
    bool wrote = std::fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size();
    if (wrote && std::fflush(file) != 0) wrote = false;
    if (std::fclose(file) != 0) wrote = false;
    if (!wrote) {
        std::error_code ignored;
        std::filesystem::remove(tempPath, ignored);
        throw std::runtime_error("failed to write output file: " + pathToUtf8(tempPath));
    }
    std::error_code error;
    std::filesystem::rename(tempPath, path, error);
    if (error) {
        // Remove only this call's temp file; the previous target stays in place.
        std::error_code ignored;
        std::filesystem::remove(tempPath, ignored);
        std::error_code typeError;
        if (std::filesystem::is_directory(path, typeError)) {
            throw std::runtime_error("output path is a directory: " + pathToUtf8(path));
        }
        throw std::runtime_error("failed to replace output file: " + pathToUtf8(path));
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

// docs/requirements.md v0.9.2 FR-2 (docs/data-models.md 17.2): relative audio source paths
// are resolved against the project file's directory. When a save moves the project to
// another directory, the stored relative paths are rewritten against the new directory so
// they keep pointing at the same files.
std::string genericPathToUtf8(const std::filesystem::path& path) {
    const std::u8string utf8 = path.generic_u8string();
    return std::string(reinterpret_cast<const char*>(utf8.data()), utf8.size());
}

// The base directory of a project file: its parent, or the process working directory when
// the file path has no parent (plain file name).
std::filesystem::path audioSourceBaseDirectory(const std::filesystem::path& projectPath) {
    const std::filesystem::path parent = projectPath.parent_path();
    if (parent.empty()) return std::filesystem::current_path();
    return parent;
}

// Returns a copy of `project` whose relative audioSources[].path values are recomputed
// from `oldBase` to `newBase`. The Editor's project is never modified (architecture red
// line 1: the document changes only through commands, and no command edits source paths).
daw::core::Project rebaseAudioSourcePathsForCopy(const daw::core::Project& project,
                                                 const std::filesystem::path& oldBase,
                                                 const std::filesystem::path& newBase) {
    daw::core::Project copy = project;
    const std::filesystem::path oldAbs = std::filesystem::absolute(oldBase).lexically_normal();
    const std::filesystem::path newAbs = std::filesystem::absolute(newBase).lexically_normal();
    // Same directory (including different spellings of it): nothing to rewrite.
    if (oldAbs == newAbs) return copy;
    for (daw::core::AudioSource& source : copy.audioSources) {
        const std::filesystem::path stored = pathFromUtf8(source.path);
        if (stored.is_absolute()) continue;
        const std::filesystem::path abs = (oldAbs / stored).lexically_normal();
        const std::filesystem::path rel = abs.lexically_relative(newAbs);
        if (rel.empty()) {
            // No relative path exists (e.g. different drives): store the absolute path.
            source.path = genericPathToUtf8(abs);
        } else if (rel == std::filesystem::path(".")) {
            // The source is the new base directory itself: keep the original spelling.
        } else {
            source.path = genericPathToUtf8(rel);
        }
    }
    return copy;
}

void saveProjectRebased(const daw::core::Project& project, const std::filesystem::path& oldBase,
                        const std::filesystem::path& outPath) {
    const daw::core::Project copy =
        rebaseAudioSourcePathsForCopy(project, oldBase, audioSourceBaseDirectory(outPath));
    daw::io::ProjectJson::save(copy, outPath);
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
    saveProjectRebased(editor.project(), audioSourceBaseDirectory(inPath), outPath);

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

// docs/data-models.md 18.6: thin wrappers over loadProject / AutoSave / ProjectJson::save.
// Errors propagate to run()'s catch, which prints `error: <message>` and returns 1.
int autosaveSave(const std::filesystem::path& projectPath, const std::filesystem::path& slotPath) {
    const daw::core::Project project = loadProject(projectPath);
    const daw::io::AutoSaveInfo info = daw::io::AutoSave::write(slotPath, project);
    std::cout << "autosave: generation=" << info.generation << '\n';
    return 0;
}

// The slot carries no original project directory, so relative audioSources[].path values are
// written as stored (no 17.2 rebase, unlike edit); they resolve against out.json's directory.
int autosaveRecover(const std::filesystem::path& slotPath, const std::filesystem::path& outPath) {
    const daw::io::AutoSaveLoad loaded = daw::io::AutoSave::read(slotPath);
    daw::io::ProjectJson::save(loaded.project, outPath);
    const daw::core::ProjectSummary summary = daw::core::summarizeProject(loaded.project);
    std::cout << "recovered: generation=" << loaded.info.generation
              << " tracks=" << summary.tracks
              << " notes=" << summary.notes
              << " controlEvents=" << summary.controlEvents << '\n';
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
    // Linux ifstream opens a directory and reads empty content; report it like a missing file.
    std::error_code ec;
    if (std::filesystem::is_directory(queryPath, ec)) {
        throw std::runtime_error("cannot open file: " + pathToUtf8(queryPath));
    }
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

// Decodes WAV files at the CLI boundary so the engine keeps reading only snapshots
// (docs/decisions/0007, decision 3). A stored path is either absolute (used as-is) or
// resolved against the project file's directory; an empty projectPath (session, which
// receives no project path) leaves relative paths for the process working directory.
std::filesystem::path resolveAudioSourcePath(const std::filesystem::path& projectPath,
                                             const std::string& stored) {
    const std::filesystem::path storedPath = pathFromUtf8(stored);
    if (storedPath.is_absolute() || projectPath.empty()) return storedPath;
    return projectPath.parent_path() / storedPath;
}

// Reads only sources referenced by an audio clip or a builtin.sampler track; unreferenced
// sources never touch the filesystem and the snapshot ignores them (data-models 14.6).
// WAV metadata is not checked against AudioSource here so metadata mismatches stay owned
// by buildRenderSnapshot(project, table).
daw::engine::AudioSourceTable loadAudioSources(const daw::core::Project& project,
                                                const std::filesystem::path& projectPath) {
    daw::engine::AudioSourceTable table;
    if (project.audioSources.empty()) return table;
    std::set<std::string> referenced;
    for (const daw::core::Track& track : project.tracks) {
        if (track.instrument.id == "builtin.sampler") referenced.insert(track.instrument.preset);
        for (const daw::core::Clip& clip : track.clips) {
            if (clip.kind == daw::core::ClipKind::Audio) referenced.insert(clip.sourceId);
        }
    }
    if (referenced.empty()) return table;
    for (const daw::core::AudioSource& source : project.audioSources) {
        if (referenced.find(source.id) == referenced.end()) continue;
        daw::io::WavData wav =
            daw::io::WavReader::readFile(resolveAudioSourcePath(projectPath, source.path));
        daw::engine::AudioSourceBuffer buffer;
        buffer.sampleRate = wav.sampleRate;
        buffer.frameCount = wav.frameCount;
        buffer.interleaved =
            std::make_shared<const std::vector<float>>(std::move(wav.interleaved));
        table.emplace(source.id, std::move(buffer));
    }
    return table;
}

// The engine only sees a RenderSnapshot, so rendering a project is a straight pipeline:
// project -> snapshot -> offline render -> WAV writer (docs/decisions/0002 decision 4).
int renderProject(const std::filesystem::path& inPath, const std::filesystem::path& outPath) {
    const daw::core::Project project = loadProject(inPath);
    const daw::engine::AudioSourceTable table = loadAudioSources(project, inPath);
    const daw::engine::RenderSnapshot snapshot = daw::engine::buildRenderSnapshot(project, table);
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
    void dismiss() noexcept { device = nullptr; }
};

// Installs the Ctrl+C stop handler around the play wait loop and restores the previous
// handler on every exit path (docs/data-models.md 16.6). Normal completion calls
// restore() explicitly after device->stop(); the destructor covers exception paths.
class SignalRestoreGuard {
public:
    SignalRestoreGuard() {
#ifdef _WIN32
        installed_ = SetConsoleCtrlHandler(handleConsoleControl, TRUE);
#else
        previousHandler_ = std::signal(SIGINT, handleInterrupt);
#endif
    }
    ~SignalRestoreGuard() { restore(); }
    SignalRestoreGuard(const SignalRestoreGuard&) = delete;
    SignalRestoreGuard& operator=(const SignalRestoreGuard&) = delete;

    void restore() noexcept {
#ifdef _WIN32
        if (installed_ != FALSE) {
            SetConsoleCtrlHandler(handleConsoleControl, FALSE);
            installed_ = FALSE;
        }
#else
        if (previousHandler_ != SIG_ERR) {
            std::signal(SIGINT, previousHandler_);
            previousHandler_ = SIG_ERR;
        }
#endif
    }

private:
#ifdef _WIN32
    BOOL installed_ = FALSE;
#else
    using Handler = void (*)(int);
    Handler previousHandler_ = SIG_ERR;
#endif
};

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
// stop/play (docs/data-models.md 11.5).
struct SessionPlaybackConfig {
    bool loopEnabled = false;
    daw::core::Tick loopStart = 0;
    daw::core::Tick loopEnd = 0;
    bool metronomeEnabled = false;
};

void writeError(std::ostream& err, const std::string& message) {
    err << "error: " << message << '\n';
}

// Session-layer playback state: `active` means the session holds a PlaybackSession whose
// device->start() has been called (not PlaybackSession::playing(), which is only true
// after the first render). Loop/metronome configuration stays in `config` so it survives
// stop/play and is re-applied to the next PlaybackSession.
struct SessionPlayback {
    daw::cli::AudioDeviceFactory deviceFactory;
    SessionPlaybackConfig config;
    bool active = false;
    std::unique_ptr<daw::platform::AudioDevice> device;
    std::unique_ptr<daw::engine::PlaybackSession> session;

    // Device first: stop() joins the audio thread before the PlaybackSession that the
    // render callback points to is destroyed.
    void stopPlayback() {
        if (device != nullptr) device->stop();
        session.reset();
        device.reset();
        active = false;
    }

    ~SessionPlayback() { stopPlayback(); }

    bool isActive() const { return active && session != nullptr; }
};

std::string_view trimSpaceTab(std::string_view text) {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) text.remove_prefix(1);
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) text.remove_suffix(1);
    return text;
}

// Loop ticks are decimal integers with an optional single leading '+': no '-' sign,
// no hex, no decimal point, no other characters (docs/data-models.md 11.5).
bool parseNonNegativeTick(std::string_view token, std::uint64_t& value) {
    if (!token.empty() && token.front() == '+') token.remove_prefix(1);
    if (token.empty()) return false;
    for (const char c : token) {
        if (c < '0' || c > '9') return false;
    }
    std::uint64_t parsed = 0;
    const auto result = std::from_chars(token.data(), token.data() + token.size(), parsed);
    if (result.ec != std::errc{} || result.ptr != token.data() + token.size()) return false;
    value = parsed;
    return true;
}

// Parses `loop <startTick> <endTick>` arguments: exactly two decimal tokens, then
// session-layer validation `start >= 0`, `end > start`, `end <= kMaxTick`. Oversized end
// ticks are rejected here instead of relying on PlaybackSession::setLoop's clamping.
bool parseLoopRegion(std::string_view text, daw::core::Tick& start, daw::core::Tick& end) {
    const std::string_view trimmed = trimSpaceTab(text);
    std::vector<std::string_view> tokens;
    std::size_t i = 0;
    while (i < trimmed.size()) {
        while (i < trimmed.size() && (trimmed[i] == ' ' || trimmed[i] == '\t')) ++i;
        if (i >= trimmed.size()) break;
        std::size_t j = i;
        while (j < trimmed.size() && trimmed[j] != ' ' && trimmed[j] != '\t') ++j;
        tokens.push_back(trimmed.substr(i, j - i));
        i = j;
    }
    if (tokens.size() != 2) return false;
    std::uint64_t parsedStart = 0;
    std::uint64_t parsedEnd = 0;
    if (!parseNonNegativeTick(tokens[0], parsedStart) ||
        !parseNonNegativeTick(tokens[1], parsedEnd)) {
        return false;
    }
    if (parsedEnd <= parsedStart ||
        parsedEnd > static_cast<std::uint64_t>(daw::core::kMaxTick)) {
        return false;
    }
    start = static_cast<daw::core::Tick>(parsedStart);
    end = static_cast<daw::core::Tick>(parsedEnd);
    return true;
}

std::string formatLoopState(bool enabled, daw::core::Tick start, daw::core::Tick end) {
    if (!enabled) return "off";
    return "on " + std::to_string(start) + ".." + std::to_string(end);
}

// Second line of `status`: the active template reads the live PlaybackSession getters,
// the inactive template reads the session-layer configuration (docs/data-models.md 11.5).
std::string playbackStatusLine(const SessionPlayback& playback) {
    bool loopEnabled = false;
    daw::core::Tick loopStart = 0;
    daw::core::Tick loopEnd = 0;
    bool metronomeEnabled = false;
    std::ostringstream line;
    if (playback.isActive()) {
        line << "playback: active position=" << playback.session->positionFrames()
             << '/' << playback.session->totalFrames() << " frames";
        if (playback.session->finished()) line << " finished";
        loopEnabled = playback.session->loopEnabled();
        loopStart = playback.session->loopStartTick();
        loopEnd = playback.session->loopEndTick();
        metronomeEnabled = playback.session->metronomeEnabled();
    } else {
        line << "playback: inactive";
        loopEnabled = playback.config.loopEnabled;
        loopStart = playback.config.loopStart;
        loopEnd = playback.config.loopEnd;
        metronomeEnabled = playback.config.metronomeEnabled;
    }
    line << " loop=" << formatLoopState(loopEnabled, loopStart, loopEnd)
         << " metronome=" << (metronomeEnabled ? "on" : "off");
    return line.str();
}

void startPlayback(SessionPlayback& playback, daw::core::Editor& editor, std::ostream& out,
                   std::ostream& err) {
    if (playback.isActive() && !playback.session->finished()) {
        writeError(err, "already playing");
        return;
    }
    // A finished session is replaced silently: stop/destroy the old one without `stopped`
    // and go through the normal start path again.
    if (playback.isActive()) playback.stopPlayback();

    std::unique_ptr<daw::platform::AudioDevice> device;
    std::unique_ptr<daw::engine::PlaybackSession> session;
    try {
        device = playback.deviceFactory();
        if (device == nullptr) {
            writeError(err, "audio device factory returned null");
            return;
        }
        const daw::platform::AudioDeviceInfo info = device->info();
        const daw::engine::AudioSourceTable table =
            loadAudioSources(editor.project(), std::filesystem::path{});
        daw::engine::RenderSnapshot snapshot =
            daw::engine::buildRenderSnapshot(editor.project(), table);
        // blockSize uses the pre-start request value, same as the top-level play command.
        const daw::engine::RenderConfig config{info.sampleRate, info.bufferFrames};
        session = std::make_unique<daw::engine::PlaybackSession>(std::move(snapshot), config);
        if (playback.config.loopEnabled) {
            session->setLoop(playback.config.loopStart, playback.config.loopEnd);
        }
        session->setMetronomeEnabled(playback.config.metronomeEnabled);
        device->start(&daw::engine::PlaybackSession::renderCallback, session.get());
        session->play();
        out << "playing: frames=" << session->totalFrames()
            << " sampleRate=" << info.sampleRate << '\n';
    } catch (const std::exception& error) {
        if (device != nullptr) device->stop();
        session.reset();
        device.reset();
        writeError(err, error.what());
        return;
    }
    playback.device = std::move(device);
    playback.session = std::move(session);
    playback.active = true;
}

// After a successful edit while playing: publish a new snapshot from the edited project
// and release programs retired at the switch (docs/data-models.md 11.5).
void refreshSnapshot(SessionPlayback& playback, daw::core::Editor& editor, std::ostream& out,
                     std::ostream& err) {
    if (!playback.isActive()) return;
    try {
        const daw::engine::AudioSourceTable table =
            loadAudioSources(editor.project(), std::filesystem::path{});
        playback.session->updateSnapshot(
            daw::engine::buildRenderSnapshot(editor.project(), table));
    } catch (const std::exception& error) {
        writeError(err, "snapshot: " + std::string(error.what()));
        return;
    }
    playback.session->collectRetired();
    out << "snapshot: updated\n";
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

int runPlay(const std::filesystem::path& projectPath, bool hasSeconds, double seconds,
            AudioDeviceFactory deviceFactory) {
    try {
        gStopRequested = 0;
        const daw::core::Project project = loadProject(projectPath);
        // Sources are read before the device exists so a WAV failure never opens hardware.
        const daw::engine::AudioSourceTable table = loadAudioSources(project, projectPath);
        daw::engine::RenderSnapshot snapshot = daw::engine::buildRenderSnapshot(project, table);
        std::unique_ptr<daw::platform::AudioDevice> device = deviceFactory();
        if (device == nullptr) {
            std::cerr << "error: audio device factory returned null\n";
            return 1;
        }

        // blockSize comes from the pre-start request value; the session only needs it for
        // split sizes, the rendered frames do not depend on it (FR-8).
        const daw::platform::AudioDeviceInfo before = device->info();
        const daw::engine::RenderConfig config{before.sampleRate, before.bufferFrames};
        daw::engine::PlaybackSession session(std::move(snapshot), config);
        // Declared after session so it is destroyed first: device->stop() then runs while
        // session is still alive (see DeviceStopGuard).
        DeviceStopGuard stopGuard{device.get()};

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

        SignalRestoreGuard signalGuard;
        const auto start = std::chrono::steady_clock::now();
        // running() is checked every iteration: it turns false when the device thread
        // exits on its own error, which ends playback the same way as the finished path
        // (docs/data-models.md 16.6).
        while (!session.finished() && gStopRequested == 0 && device->running()) {
            if (hasSeconds) {
                const std::chrono::duration<double> elapsed =
                    std::chrono::steady_clock::now() - start;
                if (elapsed.count() >= seconds) break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
        }

        session.stop();
        device->stop();
        // stop() already ran: dismiss the guard so teardown does not call it again.
        stopGuard.dismiss();
        signalGuard.restore();
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "error: " << error.what() << '\n';
        return 1;
    }
}

namespace {

// Internal overload used by `run()` and the CLI tests. `projectPath` is the project file
// named on the `session <project.json>` command line; the session's current audio source
// base starts at that file's directory and follows each successful `save`. Without a
// project path (the public runSession) relative audio source paths are left untouched
// (docs/requirements.md v0.9.2 FR-2).
int runSessionWithProjectPath(daw::core::Editor& editor, std::istream& in, std::ostream& out,
                              std::ostream& err, AudioDeviceFactory deviceFactory,
                              const std::optional<std::filesystem::path>& projectPath) {
    SessionPlayback playback;
    playback.deviceFactory = std::move(deviceFactory);
    // Empty when the session has no known project base: save then skips the rebase.
    std::filesystem::path currentBase;
    if (projectPath) currentBase = audioSourceBaseDirectory(*projectPath);

    std::string line;
    while (std::getline(in, line)) {
        std::string name;
        std::string argument;
        if (!parseSessionLine(line, name, argument)) continue;

        // The device thread can exit on its own (running() turns false, docs/data-models.md
        // 10.2). Clean up silently before this command so it runs under `inactive`
        // semantics; session loop/metronome config stays in playback.config
        // (docs/data-models.md 17.9). device->stop() before destroying the session, as in
        // stopPlayback().
        if (playback.isActive() && playback.device != nullptr && !playback.device->running()) {
            playback.stopPlayback();
        }

        if (name == "quit" || name == "exit") {
            playback.stopPlayback();
            return 0;
        }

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
            out << playbackStatusLine(playback) << '\n';
        } else if (name == "show") {
            out << daw::io::QueryJson::showLine(daw::core::summarizeProject(editor.project()))
                << '\n';
        } else if (name == "undo") {
            const bool undone = editor.undo();
            out << (undone ? "undo: ok\n" : "undo: nothing to undo\n");
            if (undone) refreshSnapshot(playback, editor, out, err);
        } else if (name == "redo") {
            const bool redone = editor.redo();
            out << (redone ? "redo: ok\n" : "redo: nothing to redo\n");
            if (redone) refreshSnapshot(playback, editor, out, err);
        } else if (name == "play") {
            startPlayback(playback, editor, out, err);
        } else if (name == "stop") {
            if (playback.isActive()) {
                playback.stopPlayback();
                out << "stopped\n";
            } else {
                out << "not playing\n";
            }
        } else if (name == "loop") {
            const std::string_view trimmed = trimSpaceTab(argument);
            if (trimmed.empty()) {
                out << "loop: "
                    << formatLoopState(playback.config.loopEnabled, playback.config.loopStart,
                                       playback.config.loopEnd)
                    << '\n';
            } else if (trimmed == "off") {
                playback.config.loopEnabled = false;
                playback.config.loopStart = 0;
                playback.config.loopEnd = 0;
                if (playback.isActive()) playback.session->clearLoop();
                out << "loop: off\n";
            } else {
                daw::core::Tick start = 0;
                daw::core::Tick end = 0;
                if (!parseLoopRegion(argument, start, end)) {
                    writeError(err, "invalid loop region");
                    continue;
                }
                // Saved first so a rejected setLoop (defensive: the session-layer checks
                // already satisfy setLoop's preconditions) leaves the old configuration.
                playback.config.loopEnabled = true;
                playback.config.loopStart = start;
                playback.config.loopEnd = end;
                if (playback.isActive() &&
                    !playback.session->setLoop(playback.config.loopStart,
                                               playback.config.loopEnd)) {
                    writeError(err, "invalid loop region");
                    continue;
                }
                out << "loop: on " << start << ".." << end << '\n';
            }
        } else if (name == "metronome") {
            const std::string_view trimmed = trimSpaceTab(argument);
            if (trimmed.empty()) {
                const bool enabled = playback.isActive()
                                         ? playback.session->metronomeEnabled()
                                         : playback.config.metronomeEnabled;
                out << "metronome: " << (enabled ? "on" : "off") << '\n';
            } else if (trimmed == "on" || trimmed == "off") {
                const bool enabled = trimmed == "on";
                playback.config.metronomeEnabled = enabled;
                if (playback.isActive()) playback.session->setMetronomeEnabled(enabled);
                out << "metronome: " << (enabled ? "on" : "off") << '\n';
            } else {
                writeError(err, "metronome requires on or off");
            }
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
                refreshSnapshot(playback, editor, out, err);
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
                const std::filesystem::path outPath = pathFromUtf8(argument);
                const std::filesystem::path newBase = audioSourceBaseDirectory(outPath);
                // The current base only moves after a successful write, so a failed save
                // leaves both the base and the in-memory project unchanged.
                if (currentBase.empty()) {
                    daw::io::ProjectJson::save(editor.project(), outPath);
                } else {
                    saveProjectRebased(editor.project(), currentBase, outPath);
                    currentBase = newBase;
                }
                out << "saved: " << argument << '\n';
            } catch (const std::exception& error) {
                writeError(err, error.what());
            }
        } else {
            writeError(err, "unknown command: " + name);
        }
    }
    playback.stopPlayback();
    return 0;
}

}  // namespace

int runSession(daw::core::Editor& editor, std::istream& in, std::ostream& out,
               std::ostream& err, AudioDeviceFactory deviceFactory) {
    return runSessionWithProjectPath(editor, in, out, err, std::move(deviceFactory),
                                     std::nullopt);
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
                       command == "automation" || command == "session" || command == "autosave";
    if (!known) {
        std::cerr << "unknown command: " << command << '\n';
        printUsage(std::cerr);
        return 2;
    }
    PlayOptions playOptions;
    if (command == "autosave") {
        // Fixed parse order (docs/data-models.md 18.6): bare `autosave`, then the subcommand
        // (same diagnostics as an unknown top-level command), then the argument count.
        if (args.size() < 3) {
            printUsage(std::cerr);
            return 2;
        }
        const std::string& subcommand = args[2];
        if (subcommand != "save" && subcommand != "recover") {
            std::cerr << "unknown command: " << subcommand << '\n';
            printUsage(std::cerr);
            return 2;
        }
        if (args.size() != 5) {
            printUsage(std::cerr);
            return 2;
        }
    } else if (command == "play") {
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
            return runPlay(playOptions.projectPath, playOptions.hasSeconds,
                           playOptions.seconds, &daw::platform::createDefaultAudioDevice);
        }
        if (command == "query") {
            return runQueryFile(pathFromUtf8(args[2]), pathFromUtf8(args[3]));
        }
        if (command == "automation") {
            return printAutomation(pathFromUtf8(args[2]), args[3]);
        }
        if (command == "session") {
            const std::filesystem::path projectPath = pathFromUtf8(args[2]);
            daw::core::Editor editor(loadProject(projectPath));
            return runSessionWithProjectPath(editor, std::cin, std::cout, std::cerr,
                                             &daw::platform::createDefaultAudioDevice,
                                             projectPath);
        }
        if (command == "autosave") {
            if (args[2] == "save") {
                return autosaveSave(pathFromUtf8(args[3]), pathFromUtf8(args[4]));
            }
            return autosaveRecover(pathFromUtf8(args[3]), pathFromUtf8(args[4]));
        }
        return printControls(pathFromUtf8(args[2]), args[3]);
    } catch (const std::exception& error) {
        std::cerr << "error: " << error.what() << '\n';
        return 1;
    }
}

}  // namespace daw::cli
