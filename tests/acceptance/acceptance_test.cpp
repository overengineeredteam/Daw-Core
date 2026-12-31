// Black-box acceptance tests for daw_cli (midi2json / json2midi / edit / show / notes / controls / render).
// Written only from docs/requirements.md, docs/data-models.md and observed CLI behavior.
// Build: g++ -std=c++20 -static -I third_party tests/acceptance/acceptance_test.cpp -o build/acceptance_test.exe
// Run:   build/acceptance_test.exe build/dev/bin/daw_cli.exe
// Run from the repository root: the real-file check resolves testdata/midi/ relative to the current directory.
// v0.3.0 render checks only use `daw_cli render <project.json> <out.wav>`, its stdout/stderr, exit code and the
// written WAV file. Block-size independence (32/64/512) cannot be specified through the CLI (fixed 512), so it is
// covered by the E-2 engine unit tests, not by this suite. Engine API-only behaviours (RenderConfig validation,
// voice pool exhaustion, filter bypass, exact sample math) are also covered by the E-1..E-4 unit tests.

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <iterator>
#include <sstream>
#include <string>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace fs = std::filesystem;
using json = nlohmann::json;
using ojson = nlohmann::ordered_json;

template <typename T>
std::ostream& operator<<(std::ostream& os, const std::vector<T>& values) {
    os << "[";
    for (std::size_t i = 0; i < values.size(); ++i) {
        if (i) os << ", ";
        os << values[i];
    }
    os << "]";
    return os;
}

namespace {

int gChecks = 0;
int gFailures = 0;
void reportFailure(const std::string& group, const std::string& what,
                   const std::string& expected, const std::string& actual) {
    ++gFailures;
    std::cout << "FAIL [" << group << "] " << what << "\n"
              << "  expected: " << expected << "\n"
              << "  actual:   " << actual << "\n";
}

void checkImpl(bool ok, const std::string& group, const std::string& what,
               const std::string& expected, const std::string& actual,
               const char* file, int line) {
    ++gChecks;
    if (!ok) {
        reportFailure(group + " @ " + fs::path(file).filename().string() + ":" + std::to_string(line),
                      what, expected, actual);
    }
}

#define CHECK_EQ(group, what, actual, expected)                                      \
    do {                                                                             \
        const auto& actualValue = (actual);                                          \
        const auto& expectedValue = (expected);                                      \
        std::ostringstream a;                                                        \
        std::ostringstream e;                                                        \
        a << actualValue;                                                            \
        e << expectedValue;                                                          \
        checkImpl(actualValue == expectedValue, group, what, e.str(), a.str(),       \
                  __FILE__, __LINE__);                                               \
    } while (false)

#define CHECK_TRUE(group, what, cond)                                                \
    do {                                                                             \
        const bool value = (cond);                                                   \
        checkImpl(value, group, what, "true", value ? "true" : "false", __FILE__,    \
                  __LINE__);                                                         \
    } while (false)

// ---------- SMF byte building ----------

using Bytes = std::vector<std::uint8_t>;

Bytes bytes(std::initializer_list<int> values) {
    Bytes out;
    for (int value : values) out.push_back(static_cast<std::uint8_t>(value));
    return out;
}

void appendU16(Bytes& out, std::uint16_t value) {
    out.push_back(static_cast<std::uint8_t>(value >> 8));
    out.push_back(static_cast<std::uint8_t>(value & 0xFF));
}

void appendU32(Bytes& out, std::uint32_t value) {
    out.push_back(static_cast<std::uint8_t>(value >> 24));
    out.push_back(static_cast<std::uint8_t>((value >> 16) & 0xFF));
    out.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFF));
    out.push_back(static_cast<std::uint8_t>(value & 0xFF));
}

void appendVlq(Bytes& out, std::uint32_t value) {
    std::uint8_t buffer[4] = {0, 0, 0, 0};
    int count = 0;
    do {
        buffer[count++] = static_cast<std::uint8_t>(value & 0x7F);
        value >>= 7;
    } while (value != 0);
    while (count > 0) {
        --count;
        std::uint8_t byte = buffer[count];
        if (count > 0) byte |= 0x80;
        out.push_back(byte);
    }
}

void appendTag(Bytes& out, const char* tag) {
    for (int i = 0; i < 4; ++i) out.push_back(static_cast<std::uint8_t>(tag[i]));
}

Bytes ascii(const std::string& text) {
    Bytes out;
    for (char ch : text) out.push_back(static_cast<std::uint8_t>(ch));
    return out;
}

Bytes chunk(const char* id, const Bytes& data) {
    Bytes out;
    appendTag(out, id);
    appendU32(out, static_cast<std::uint32_t>(data.size()));
    out.insert(out.end(), data.begin(), data.end());
    return out;
}

Bytes smf(int format, int division, const std::vector<Bytes>& tracks) {
    Bytes out;
    appendTag(out, "MThd");
    appendU32(out, 6);
    appendU16(out, static_cast<std::uint16_t>(format));
    appendU16(out, static_cast<std::uint16_t>(tracks.size()));
    appendU16(out, static_cast<std::uint16_t>(division));
    for (const auto& trackData : tracks) {
        const Bytes c = chunk("MTrk", trackData);
        out.insert(out.end(), c.begin(), c.end());
    }
    return out;
}

Bytes channelMessage(int status, int data1, int data2 = -1) {
    Bytes out;
    out.push_back(static_cast<std::uint8_t>(status));
    out.push_back(static_cast<std::uint8_t>(data1));
    if (data2 >= 0) out.push_back(static_cast<std::uint8_t>(data2));
    return out;
}

void addEvent(Bytes& out, std::uint32_t delta, const Bytes& event) {
    appendVlq(out, delta);
    out.insert(out.end(), event.begin(), event.end());
}

void addMeta(Bytes& out, std::uint32_t delta, int type, const Bytes& data) {
    appendVlq(out, delta);
    out.push_back(0xFF);
    out.push_back(static_cast<std::uint8_t>(type));
    appendVlq(out, static_cast<std::uint32_t>(data.size()));
    out.insert(out.end(), data.begin(), data.end());
}

void addEndOfTrack(Bytes& out, std::uint32_t delta = 0) {
    addMeta(out, delta, 0x2F, {});
}

Bytes tempoData(int microseconds) {
    return bytes({(microseconds >> 16) & 0xFF, (microseconds >> 8) & 0xFF, microseconds & 0xFF});
}

void addTempo(Bytes& out, std::uint32_t delta, int microseconds) {
    addMeta(out, delta, 0x51, tempoData(microseconds));
}

void addTimeSig(Bytes& out, std::uint32_t delta, int numerator, int denominatorExponent) {
    addMeta(out, delta, 0x58, bytes({numerator, denominatorExponent, 24, 8}));
}

void addKeySig(Bytes& out, std::uint32_t delta, int sharpsFlats, int minor) {
    addMeta(out, delta, 0x59, bytes({sharpsFlats & 0xFF, minor}));
}

// ---------- Process running ----------

struct RunResult {
    int exitCode = -1;
    std::string out;
    std::string err;
};

std::string readTextFile(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

Bytes readBytesFile(const fs::path& path) {
    const std::string text = readTextFile(path);
    return Bytes(text.begin(), text.end());
}

void writeBytesFile(const fs::path& path, const Bytes& data) {
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
}

void writeTextFile(const fs::path& path, const std::string& text) {
    std::ofstream out(path, std::ios::binary);
    out << text;
}

std::string normalizeNewlines(std::string text) {
    std::string out;
    out.reserve(text.size());
    for (char ch : text) {
        if (ch != '\r') out.push_back(ch);
    }
    return out;
}

fs::path gCliPath;
fs::path gTmpDir;

std::string shellQuote(const std::string& s) {
    // Paths are plain ASCII or UTF-8; double quotes keep spaces intact under cmd.exe.
    std::string out = "\"";
    for (char ch : s) {
        if (ch == '"') out.push_back('"');
        out.push_back(ch);
    }
    out.push_back('"');
    return out;
}

RunResult runCliRedirected(const std::vector<std::string>& args, const fs::path* stdinFile) {
    RunResult result;
    const fs::path outFile = gTmpDir / "_stdout.txt";
    const fs::path errFile = gTmpDir / "_stderr.txt";
    fs::remove(outFile);
    fs::remove(errFile);

    // Redirect through cmd.exe so both streams are captured without a console.
    // The working directory may contain non-ASCII characters, so build the
    // command line as UTF-16 and launch with CreateProcessW rather than passing
    // a narrow (ANSI) string to std::system.
    std::string cmd = shellQuote(gCliPath.string());
    for (const auto& arg : args) cmd += " " + shellQuote(arg);
    cmd += " > " + shellQuote(outFile.string()) + " 2> " + shellQuote(errFile.string());
    if (stdinFile != nullptr) cmd += " < " + shellQuote(stdinFile->string());
    std::string fullCommand = "cmd.exe /d /s /c \"" + cmd + "\"";

    int exitCode = -1;
#ifdef _WIN32
    const int wideLen = MultiByteToWideChar(CP_UTF8, 0, fullCommand.c_str(), -1, nullptr, 0);
    std::wstring wideCommand(static_cast<std::size_t>(wideLen > 0 ? wideLen : 0), L'\0');
    if (wideLen > 0) {
        MultiByteToWideChar(CP_UTF8, 0, fullCommand.c_str(), -1, wideCommand.data(), wideLen);
    }
    std::vector<wchar_t> mutableCommand(wideCommand.begin(), wideCommand.end());
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (CreateProcessW(nullptr, mutableCommand.data(), nullptr, nullptr, FALSE, 0, nullptr,
                       nullptr, &startup, &process)) {
        WaitForSingleObject(process.hProcess, INFINITE);
        DWORD code = 0;
        GetExitCodeProcess(process.hProcess, &code);
        exitCode = static_cast<int>(code);
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
    }
#else
    exitCode = std::system(fullCommand.c_str());
#endif
    result.exitCode = exitCode;
    result.out = normalizeNewlines(readTextFile(outFile));
    result.err = normalizeNewlines(readTextFile(errFile));
    return result;
}

RunResult runCli(const std::vector<std::string>& args) {
    return runCliRedirected(args, nullptr);
}

RunResult runCliWithStdin(const std::vector<std::string>& args, const std::string& stdinText) {
    const fs::path inFile = gTmpDir / "_stdin.txt";
    writeTextFile(inFile, stdinText);
    return runCliRedirected(args, &inFile);
}

// ---------- JSON helpers (v3 model: notes/controlEvents live in clips with relative ticks) ----------

const json* findTrack(const json& project, const std::string& trackName) {
    if (!project.contains("tracks") || !project["tracks"].is_array()) return nullptr;
    for (const auto& track : project["tracks"]) {
        if (track.is_object() && track.value("name", "") == trackName) return &track;
    }
    return nullptr;
}

const json* findClipInTrack(const json* track, const std::string& clipId) {
    if (track == nullptr || !track->contains("clips") || !(*track)["clips"].is_array()) return nullptr;
    for (const auto& clip : (*track)["clips"]) {
        if (clip.is_object() && clip.value("id", "") == clipId) return &clip;
    }
    return nullptr;
}

const json* findClip(const json& project, const std::string& clipId) {
    if (!project.contains("tracks") || !project["tracks"].is_array()) return nullptr;
    for (const auto& track : project["tracks"]) {
        if (const json* clip = findClipInTrack(&track, clipId)) return clip;
    }
    return nullptr;
}

// Notes are stored relative to Clip.startTick; this helper matches by absolute tick.
json findNoteAbs(const json& project, const std::string& trackName, int pitch, int velocity,
                 int channel, long long absStartTick, int durationTicks) {
    const json* track = findTrack(project, trackName);
    if (track == nullptr || !track->contains("clips") || !(*track)["clips"].is_array()) return json();
    for (const auto& clip : (*track)["clips"]) {
        const long long clipStart = clip.value("startTick", -1LL);
        if (!clip.contains("notes") || !clip["notes"].is_array()) continue;
        for (const auto& note : clip["notes"]) {
            if (note.value("pitch", -1) == pitch && note.value("velocity", -1) == velocity &&
                note.value("channel", -1) == channel &&
                clipStart + note.value("startTick", -1LL) == absStartTick &&
                note.value("durationTicks", -1) == durationTicks) {
                return note;
            }
        }
    }
    return json();
}

bool hasNote(const json& project, const std::string& trackName, int pitch, int velocity,
             int channel, long long absStartTick, int durationTicks) {
    return !findNoteAbs(project, trackName, pitch, velocity, channel, absStartTick, durationTicks)
                .is_null();
}

json findControlAbs(const json& project, const std::string& trackName, const std::string& type,
                    long long absTick, int channel) {
    const json* track = findTrack(project, trackName);
    if (track == nullptr || !track->contains("clips") || !(*track)["clips"].is_array()) return json();
    for (const auto& clip : (*track)["clips"]) {
        const long long clipStart = clip.value("startTick", -1LL);
        if (!clip.contains("controlEvents") || !clip["controlEvents"].is_array()) continue;
        for (const auto& control : clip["controlEvents"]) {
            if (control.value("type", "") == type &&
                clipStart + control.value("tick", -1LL) == absTick &&
                control.value("channel", -1) == channel) {
                return control;
            }
        }
    }
    return json();
}

// The first clip of a track (imported projects always have exactly one clip per track).
const json* firstClipOfTrack(const json& project, const std::string& trackName) {
    const json* track = findTrack(project, trackName);
    if (track == nullptr || !track->contains("clips") || !(*track)["clips"].is_array()) return nullptr;
    if ((*track)["clips"].empty()) return nullptr;
    return &(*track)["clips"][0];
}

std::vector<std::string> topLevelKeys(const std::string& text) {
    std::vector<std::string> keys;
    try {
        const ojson parsed = ojson::parse(text);
        for (auto it = parsed.begin(); it != parsed.end(); ++it) keys.push_back(it.key());
    } catch (...) {
    }
    return keys;
}

std::vector<std::string> objectKeys(const std::string& text, const std::string& pointerTokens) {
    std::vector<std::string> keys;
    try {
        const ojson parsed = ojson::parse(text);
        const ojson* node = &parsed;
        std::istringstream tokens(pointerTokens);
        std::string token;
        while (std::getline(tokens, token, '/')) {
            if (token.empty()) continue;
            if (node->is_array()) {
                node = &(*node)[std::stoul(token)];
            } else if (node->is_object()) {
                node = &(*node)[token];
            } else {
                return {};
            }
        }
        if (node->is_object()) {
            for (auto it = node->begin(); it != node->end(); ++it) keys.push_back(it.key());
        }
    } catch (...) {
    }
    return keys;
}

// Convert MIDI bytes to parsed JSON using the CLI. Returns nullopt-like empty json on failure.
json midiToJson(const std::string& name, const Bytes& midi, RunResult* outRun = nullptr) {
    const fs::path midPath = gTmpDir / (name + ".mid");
    const fs::path jsonPath = gTmpDir / (name + ".json");
    fs::remove(jsonPath);
    writeBytesFile(midPath, midi);
    const RunResult run = runCli({"midi2json", midPath.string(), jsonPath.string()});
    if (outRun) *outRun = run;
    if (run.exitCode != 0 || !fs::exists(jsonPath)) return json();
    try {
        return json::parse(readTextFile(jsonPath));
    } catch (...) {
        return json();
    }
}

json parseJsonOrNull(const std::string& text) {
    try {
        return json::parse(text);
    } catch (...) {
        return json();
    }
}

json cmd(const std::string& op, const json& args = json::object()) {
    return json{{"op", op}, {"args", args}};
}

json noteObj(int pitch, int velocity, int startTick, int durationTicks, int channel = -1) {
    json note{{"pitch", pitch}, {"velocity", velocity}, {"startTick", startTick}, {"durationTicks", durationTicks}};
    if (channel >= 0) note["channel"] = channel;
    return note;
}

template <typename... Ts>
json listOf(Ts... values) {
    json out = json::array();
    (out.push_back(values), ...);
    return out;
}

json commandFile(const json& commands) {
    return json{{"schema", 1}, {"baseVersion", 0}, {"commands", commands}};
}

RunResult runEditText(const std::string& name, const fs::path& projectPath,
                      const std::string& commandsText, const fs::path& outPath) {
    const fs::path cmdPath = gTmpDir / (name + ".commands.json");
    writeTextFile(cmdPath, commandsText);
    return runCli({"edit", projectPath.string(), cmdPath.string(), outPath.string()});
}

RunResult runEdit(const std::string& name, const fs::path& projectPath, const json& commands,
                  const fs::path& outPath) {
    return runEditText(name, projectPath, commandFile(commands).dump(), outPath);
}


// ---------- Test cases ----------

const char* kF1 = "FR-1 SMF parse";

// ---------- midi2json tests ----------

void testFormatAndDivisionErrors() {
    Bytes endTrack;
    addEndOfTrack(endTrack);

    {
        const Bytes file = smf(2, 480, {endTrack});
        const fs::path in = gTmpDir / "format2.mid";
        const fs::path out = gTmpDir / "format2.json";
        fs::remove(out);
        writeBytesFile(in, file);
        const RunResult run = runCli({"midi2json", in.string(), out.string()});
        CHECK_TRUE("FR-1 error", "format 2 returns non-zero", run.exitCode != 0);
        CHECK_TRUE("FR-1 error", "format 2 leaves no output", !fs::exists(out));
        CHECK_TRUE("FR-1 error", "format 2 prints error to stderr", !run.err.empty());
    }
    {
        const Bytes file = smf(0, 0xE728, {endTrack});  // -25 fps, 40 ticks/frame
        const fs::path in = gTmpDir / "smpte.mid";
        const fs::path out = gTmpDir / "smpte.json";
        fs::remove(out);
        writeBytesFile(in, file);
        const RunResult run = runCli({"midi2json", in.string(), out.string()});
        CHECK_TRUE("FR-1 error", "SMPTE division returns non-zero", run.exitCode != 0);
        CHECK_TRUE("FR-1 error", "SMPTE division leaves no output", !fs::exists(out));
        CHECK_TRUE("FR-1 error", "SMPTE division prints error to stderr", !run.err.empty());
    }
    {
        const Bytes file = smf(0, 0, {endTrack});
        const fs::path in = gTmpDir / "div0.mid";
        const fs::path out = gTmpDir / "div0.json";
        fs::remove(out);
        writeBytesFile(in, file);
        const RunResult run = runCli({"midi2json", in.string(), out.string()});
        CHECK_TRUE("FR-1 error", "division 0 returns non-zero", run.exitCode != 0);
        CHECK_TRUE("FR-1 error", "division 0 leaves no output", !fs::exists(out));
    }
    {
        const fs::path in = gTmpDir / "truncated.mid";
        const fs::path out = gTmpDir / "truncated.json";
        fs::remove(out);
        writeBytesFile(in, bytes({'M', 'T', 'h', 'd', 0, 0}));
        const RunResult run = runCli({"midi2json", in.string(), out.string()});
        CHECK_TRUE("FR-1 error", "truncated header returns non-zero", run.exitCode != 0);
        CHECK_TRUE("FR-1 error", "truncated header leaves no output", !fs::exists(out));
        CHECK_TRUE("FR-1 error", "truncated header prints error to stderr", !run.err.empty());
    }
    {
        // Data byte without status at track start.
        Bytes track;
        appendVlq(track, 0);
        track.push_back(0x3C);
        track.push_back(0x64);
        const fs::path in = gTmpDir / "nostatus.mid";
        const fs::path out = gTmpDir / "nostatus.json";
        fs::remove(out);
        writeBytesFile(in, smf(0, 480, {track}));
        const RunResult run = runCli({"midi2json", in.string(), out.string()});
        CHECK_TRUE("FR-1 error", "data byte without running status returns non-zero",
                   run.exitCode != 0);
        CHECK_TRUE("FR-1 error", "data byte without running status leaves no output",
                   !fs::exists(out));
    }
    {
        const fs::path in = gTmpDir / "does_not_exist.mid";
        const fs::path out = gTmpDir / "does_not_exist.json";
        fs::remove(out);
        const RunResult run = runCli({"midi2json", in.string(), out.string()});
        CHECK_TRUE("FR-1 error", "missing input returns non-zero", run.exitCode != 0);
        CHECK_TRUE("FR-1 error", "missing input leaves no output", !fs::exists(out));
    }
}

void testFormat0AndVlqRunningStatus() {
    Bytes track;
    // NoteOn 60 at tick 0; running status NoteOn 64 at tick 0; delta 0xFF (VLQ 0x81 0x7F).
    addEvent(track, 0, channelMessage(0x90, 60, 100));
    addEvent(track, 0, bytes({64, 90}));  // running status NoteOn 64
    appendVlq(track, 0xFF);               // 2-byte VLQ delta 255
    track.push_back(60);                  // running status NoteOn 60 vel 0 -> NoteOff
    track.push_back(0);
    appendVlq(track, 0x3FFF);
    track.push_back(64);
    track.push_back(0);
    addEndOfTrack(track, 0);

    const Bytes file = smf(0, 480, {track});
    const json project = midiToJson("format0_vlq", file);
    CHECK_TRUE(kF1, "format 0 with running status parses", project.is_object());
    if (!project.is_object()) return;
    // Single clip per track; earliest event tick 0 -> clip start 0, events relative.
    const json* clip = firstClipOfTrack(project, "Track 1");
    CHECK_TRUE("FR-2 clip", "import generates one clip per track", clip != nullptr);
    if (!clip) return;
    CHECK_EQ("FR-2 clip", "clip startTick is earliest event tick", clip->value("startTick", -1), 0);
    CHECK_EQ("FR-2 clip", "clip lengthTicks covers last note end", clip->value("lengthTicks", -1), (255 + 0x3FFF) * 2);
    CHECK_EQ("FR-2 clip", "one clip only", findTrack(project, "Track 1")->value("clips", json::array()).size(), 1U);
    CHECK_TRUE("FR-2 note pairing", "NoteOn 60 is present with tick-scaled duration",
               hasNote(project, "Track 1", 60, 100, 0, 0, 510));
    CHECK_TRUE("FR-2 note pairing", "running status NoteOn 64 is present",
               hasNote(project, "Track 1", 64, 90, 0, 0, (255 + 0x3FFF) * 2));
    const json note60 = findNoteAbs(project, "Track 1", 60, 100, 0, 0, 510);
    const json note64 = findNoteAbs(project, "Track 1", 64, 90, 0, 0, (255 + 0x3FFF) * 2);
    CHECK_EQ("FR-2 ids", "first note id n3 (global sequence after t1, c2)", note60.value("id", ""), std::string("n3"));
    CHECK_EQ("FR-2 ids", "second note id n4", note64.value("id", ""), std::string("n4"));
}

void testRunningStatusResetByMetaFails() {
    Bytes track;
    addEvent(track, 0, channelMessage(0x90, 60, 100));
    addMeta(track, 0, 0x01, ascii("lyric"));
    addEvent(track, 0, bytes({62, 100}));  // data bytes without status after meta
    addEndOfTrack(track, 0);
    const fs::path in = gTmpDir / "running_reset.mid";
    const fs::path out = gTmpDir / "running_reset.json";
    fs::remove(out);
    writeBytesFile(in, smf(0, 480, {track}));
    const RunResult run = runCli({"midi2json", in.string(), out.string()});
    CHECK_TRUE("FR-1 error", "meta resets running status (data byte without status errors)",
               run.exitCode != 0);
    CHECK_TRUE("FR-1 error", "meta resets running status leaves no output", !fs::exists(out));
}

void testEndOfTrackStopsParsing() {
    Bytes track;
    addEvent(track, 0, channelMessage(0x90, 60, 100));
    addMeta(track, 0, 0x2F, {});
    addEvent(track, 0, channelMessage(0x90, 64, 100));
    addEvent(track, 10, channelMessage(0x80, 64, 0));
    const json project = midiToJson("end_of_track", smf(0, 480, {track}));
    CHECK_TRUE("FR-1 meta", "events after 0x2F are not parsed", project.is_object());
    if (!project.is_object()) return;
    CHECK_TRUE("FR-1 meta", "NoteOn 60 still paired (EOF truncation handled)",
               hasNote(project, "Track 1", 60, 100, 0, 0, 0));
    CHECK_TRUE("FR-1 meta", "note after 0x2F is absent",
               !hasNote(project, "Track 1", 64, 100, 0, 0, 20));
    // Zero-length content at tick 0: lengthTicks from the formula is 0, leaving a valid 0-length clip.
    const json* clip = firstClipOfTrack(project, "Track 1");
    CHECK_TRUE("FR-2 clip", "EOF-truncated track clip present", clip != nullptr);
    if (clip) CHECK_EQ("FR-2 clip", "zero span clip length 0", clip->value("lengthTicks", -1), 0);
}

void testTrackNameLastWinsAndFallback() {
    Bytes named;
    addMeta(named, 0, 0x03, ascii("First"));
    addMeta(named, 10, 0x03, ascii("Second"));
    addEvent(named, 0, channelMessage(0x90, 60, 100));
    addEvent(named, 10, channelMessage(0x80, 60, 0));
    addEndOfTrack(named, 0);

    Bytes unnamed;
    addEvent(unnamed, 0, channelMessage(0x90, 61, 100));
    addEvent(unnamed, 10, channelMessage(0x80, 61, 0));
    addEndOfTrack(unnamed, 0);

    const json project = midiToJson("track_names", smf(1, 480, {named, unnamed}));
    CHECK_TRUE("FR-2 track", "two tracks generated", project.is_object());
    if (!project.is_object()) return;
    CHECK_TRUE("FR-1 meta", "repeated 0x03 takes last name", findTrack(project, "Second") != nullptr);
    CHECK_TRUE("FR-2 track", "unnamed first track stays unnamed Track 1 with source ordinal",
               findTrack(project, "Track 2") != nullptr);
    // ID order for the second track: previous track has t1, c2, n3 -> next track t4, c5, n6.
    CHECK_EQ("FR-2 ids", "ids follow document order", project["tracks"][1].value("id", ""), std::string("t4"));
    CHECK_EQ("FR-2 ids", "nextId after two tracks", project.value("nextId", -1), 7);
}

void testNotePairingSemantics() {
    Bytes track;
    addMeta(track, 0, 0x03, ascii("Piano"));
    // Overlapping same pitch: FIFO.
    addEvent(track, 0, channelMessage(0x90, 60, 100));
    addEvent(track, 96, channelMessage(0x90, 60, 70));
    addEvent(track, 96, channelMessage(0x80, 60, 0));
    addEvent(track, 96, channelMessage(0x80, 60, 0));
    // NoteOn vel 0 as NoteOff.
    addEvent(track, 0, channelMessage(0x90, 62, 80));
    addEvent(track, 240, channelMessage(0x90, 62, 0));
    // Same pitch on channel 1 overlaps channel 0 notes.
    addEvent(track, 0, channelMessage(0x91, 60, 90));
    addEvent(track, 192, channelMessage(0x81, 60, 0));
    // Unmatched NoteOff (pitch 64) is dropped.
    addEvent(track, 0, channelMessage(0x80, 64, 50));
    // Unmatched NoteOn (pitch 66) closes at track lastTick.
    addEvent(track, 48, channelMessage(0x90, 66, 110));
    addEndOfTrack(track, 48);

    const json project = midiToJson("pairing", smf(1, 480, {track}));
    CHECK_TRUE("FR-2 note pairing", "pairing project parsed", project.is_object());
    if (!project.is_object()) return;
    // Absolute source ticks (deltas accumulate): NoteOn60(100)@0, NoteOn60(70)@96,
    // NoteOff60@192, NoteOff60@288, NoteOn62(80)@288, NoteOn62(0)@528, NoteOn ch1 60(90)@528,
    // NoteOff ch1 60@720, unmatched NoteOff64@720, NoteOn66(110)@768, EOT@816 (lastTick).
    CHECK_TRUE("FR-2 note pairing", "FIFO first note (vel 100) ends at first NoteOff",
               hasNote(project, "Piano", 60, 100, 0, 0, 192 * 2));
    CHECK_TRUE("FR-2 note pairing", "FIFO second note (vel 70) ends at second NoteOff",
               hasNote(project, "Piano", 60, 70, 0, 96 * 2, 192 * 2));
    CHECK_TRUE("FR-2 note pairing", "NoteOn vel 0 acts as NoteOff",
               hasNote(project, "Piano", 62, 80, 0, 288 * 2, 240 * 2));
    CHECK_TRUE("FR-2 note pairing", "channel 1 note pairing independent of channel 0",
               hasNote(project, "Piano", 60, 90, 1, 528 * 2, 192 * 2));
    const json* piano = findTrack(project, "Piano");
    bool anyPitch64 = false;
    if (piano != nullptr && piano->contains("clips") && (*piano)["clips"].is_array()) {
        for (const auto& clip : (*piano)["clips"]) {
            for (const auto& note : clip["notes"]) {
                if (note.value("pitch", -1) == 64) anyPitch64 = true;
            }
        }
    }
    CHECK_TRUE("FR-2 note pairing", "unmatched NoteOff is dropped (no pitch 64 note)",
               !anyPitch64);
    CHECK_TRUE("FR-2 note pairing", "unmatched NoteOn closes at track lastTick (816-768)",
               hasNote(project, "Piano", 66, 110, 0, 768 * 2, 48 * 2));
    // Single clip starts at 0 (first note), length covers the last end (816*2).
    const json* clip = firstClipOfTrack(project, "Piano");
    CHECK_TRUE("FR-2 clip", "note pairing clip present", clip != nullptr);
    if (clip) CHECK_EQ("FR-2 clip", "clip length covers last note end", clip->value("lengthTicks", -1), 816 * 2);
}

void testAllControlEventsMapping() {
    Bytes track;
    addMeta(track, 0, 0x03, ascii("Mix"));
    addEvent(track, 0, channelMessage(0xB0, 64, 127));       // CC ch0
    addEvent(track, 10, channelMessage(0xC2, 5));            // program ch2
    addEvent(track, 10, channelMessage(0xE3, 0x7F, 0x7F));   // bend max ch3
    addEvent(track, 10, channelMessage(0xE3, 0x00, 0x40));   // bend center ch3
    addEvent(track, 0, channelMessage(0xA4, 60, 40));        // poly ch4
    addEvent(track, 0, channelMessage(0xD5, 50));            // chan pressure ch5
    addEvent(track, 0, channelMessage(0x90, 60, 100));
    addEvent(track, 0, channelMessage(0x80, 60, 0));
    addEvent(track, 480, channelMessage(0xB7, 7, 100));      // CC ch7 at scaled tick 960
    addEndOfTrack(track, 0);

    const json project = midiToJson("controls", smf(1, 480, {track}));
    CHECK_TRUE("FR-2 controls", "control track parsed", project.is_object());
    if (!project.is_object()) return;
    const json* tr = findTrack(project, "Mix");
    CHECK_TRUE("FR-2 controls", "track Mix exists", tr != nullptr);
    if (!tr) return;

    const json cc = findControlAbs(project, "Mix", "control_change", 0, 0);
    CHECK_TRUE("FR-2 controls", "CC event exists at tick 0 ch0", !cc.is_null());
    if (!cc.is_null()) {
        CHECK_EQ("FR-2 controls", "CC number", cc.value("number", -1), 64);
        CHECK_EQ("FR-2 controls", "CC value", cc.value("value", -1), 127);
    }
    const json prog = findControlAbs(project, "Mix", "program_change", 20, 2);
    CHECK_TRUE("FR-2 controls", "ProgramChange exists at scaled tick 20 ch2", !prog.is_null());
    if (!prog.is_null()) CHECK_EQ("FR-2 controls", "program value", prog.value("program", -1), 5);

    const json bendMax = findControlAbs(project, "Mix", "pitch_bend", 40, 3);
    CHECK_TRUE("FR-2 controls", "pitch_bend max exists at scaled tick 40", !bendMax.is_null());
    if (!bendMax.is_null()) {
        CHECK_EQ("FR-2 controls", "pitch_bend max (0x7F<<7)|0x7F", bendMax.value("value", -1), 16383);
    }
    const json bendCenter = findControlAbs(project, "Mix", "pitch_bend", 60, 3);
    CHECK_TRUE("FR-2 controls", "pitch_bend center exists at scaled tick 60", !bendCenter.is_null());
    if (!bendCenter.is_null()) {
        CHECK_EQ("FR-2 controls", "pitch_bend center (data2<<7)|data1", bendCenter.value("value", -1), 8192);
    }

    const json poly = findControlAbs(project, "Mix", "poly_pressure", 60, 4);
    CHECK_TRUE("FR-2 controls", "poly_pressure exists at tick 60 ch4", !poly.is_null());
    if (!poly.is_null()) {
        CHECK_EQ("FR-2 controls", "poly_pressure number", poly.value("number", -1), 60);
        CHECK_EQ("FR-2 controls", "poly_pressure value", poly.value("value", -1), 40);
    }
    const json chanPress = findControlAbs(project, "Mix", "channel_pressure", 60, 5);
    CHECK_TRUE("FR-2 controls", "channel_pressure exists at tick 60 ch5", !chanPress.is_null());
    if (!chanPress.is_null()) {
        CHECK_EQ("FR-2 controls", "channel_pressure value", chanPress.value("value", -1), 50);
    }
    const json lateCc = findControlAbs(project, "Mix", "control_change", 1020, 7);
    CHECK_TRUE("FR-2 controls", "late CC at scaled tick 1020 exists ch7", !lateCc.is_null());
    if (!lateCc.is_null()) {
        CHECK_EQ("FR-2 controls", "late CC number", lateCc.value("number", -1), 7);
        CHECK_EQ("FR-2 controls", "late CC value", lateCc.value("value", -1), 100);
    }
    // All events keep relative ticks inside the single clip (clip starts at absolute tick 0).
    const json* clip = firstClipOfTrack(project, "Mix");
    CHECK_TRUE("FR-2 clip", "Mix clip exists", clip != nullptr);
    if (clip) {
        CHECK_EQ("FR-2 clip", "clip start 0", clip->value("startTick", -1), 0);
        CHECK_EQ("FR-2 clip", "clip length 1021", clip->value("lengthTicks", -1), 1021);
    }
}

void testPitchBendCombinationExhaustive() {
    Bytes track;
    addMeta(track, 0, 0x03, ascii("Bend"));
    addEvent(track, 0, channelMessage(0xE0, 0x01, 0x40));   // 8193
    addEvent(track, 0, channelMessage(0xE0, 0x7F, 0x00));   // 127
    addEvent(track, 0, channelMessage(0xE0, 0x00, 0x00));   // 0
    addEvent(track, 0, channelMessage(0xE0, 0x7F, 0x7F));   // 16383
    addEvent(track, 0, channelMessage(0xE0, 0x55, 0x2A));   // (0x2A<<7)|0x55
    addEndOfTrack(track, 0);
    const json project = midiToJson("bend", smf(0, 480, {track}));
    CHECK_TRUE("FR-2 controls", "pitch bend track parsed", project.is_object());
    if (!project.is_object()) return;
    const json* tr = findTrack(project, "Bend");
    if (!tr) {
        CHECK_TRUE("FR-2 controls", "bend track exists", false);
        return;
    }
    const json* clip = firstClipOfTrack(project, "Bend");
    if (!clip) {
        CHECK_TRUE("FR-2 controls", "bend clip exists", false);
        return;
    }
    std::vector<int> values;
    for (const auto& ev : (*clip)["controlEvents"]) values.push_back(ev.value("value", -1));
    const std::vector<int> expected = {0, 127, (0x2A << 7) | 0x55, 8193, 16383};
    CHECK_EQ("FR-2 controls", "pitch bend values (sorted canonical order)", values, expected);
    // Control events all at tick 0: each control event occupies [tick, tick+1), so the import clip
    // length is max(note end, control tick + 1) - start = 1 (docs/requirements.md v0.9.2 FR-8).
    CHECK_EQ("FR-2 clip", "controls-only clip length is 1 when span is 0", clip->value("lengthTicks", -1), 1);
}

void testTimelineDefaultsAndScaling() {
    // No meta at all: defaults tempo 500000 and 4/4 appear.
    Bytes track;
    addMeta(track, 0, 0x03, ascii("Only"));
    addEvent(track, 0, channelMessage(0x90, 60, 100));
    addEvent(track, 240, channelMessage(0x80, 60, 0));
    addEndOfTrack(track, 0);

    const json project = midiToJson("defaults", smf(0, 480, {track}));
    CHECK_TRUE("FR-2 timeline", "defaults project parsed", project.is_object());
    if (!project.is_object()) return;
    CHECK_EQ("FR-2 timeline", "tempoMap size default 1", project["tempoMap"].size(), 1U);
    CHECK_EQ("FR-2 timeline", "default tempo tick", project["tempoMap"][0].value("tick", -1), 0);
    CHECK_EQ("FR-2 timeline", "default tempo value",
             project["tempoMap"][0].value("microsecondsPerQuarter", -1), 500000);
    CHECK_EQ("FR-2 timeline", "timeSignatures size default 1", project["timeSignatures"].size(), 1U);
    CHECK_EQ("FR-2 timeline", "default numerator", project["timeSignatures"][0].value("numerator", -1), 4);
    CHECK_EQ("FR-2 timeline", "default denominator", project["timeSignatures"][0].value("denominator", -1), 4);
    CHECK_EQ("FR-2 timeline", "keySignatures not defaulted", project["keySignatures"].size(), 0U);

    // PPQ 480 -> 960 doubling, with explicit timeline meta and same-tick later-wins.
    Bytes conductor;
    addMeta(conductor, 0, 0x03, ascii("Conductor"));
    addTempo(conductor, 0, 500000);
    addTimeSig(conductor, 0, 4, 2);
    addKeySig(conductor, 0, 0, 0);
    addTempo(conductor, 960, 400000);
    addKeySig(conductor, 0, -2, 0);
    addTimeSig(conductor, 1920, 3, 2);
    addEndOfTrack(conductor, 0);

    Bytes piano;
    addMeta(piano, 0, 0x03, ascii("Piano"));
    addEvent(piano, 0, channelMessage(0x90, 60, 100));
    addEvent(piano, 480, channelMessage(0x80, 60, 0));
    addEndOfTrack(piano, 0);

    Bytes overlay;
    addMeta(overlay, 0, 0x03, ascii("Overlay"));
    addTempo(overlay, 0, 600000);      // same tick 0 -> wins over 500000
    addKeySig(overlay, 0, 2, 1);       // same tick 0 -> wins over 0
    addEvent(overlay, 0, channelMessage(0x91, 72, 64));
    addEvent(overlay, 240, channelMessage(0x81, 72, 0));
    addEndOfTrack(overlay, 0);

    const json rich = midiToJson("rich", smf(1, 480, {conductor, piano, overlay}));
    CHECK_TRUE("FR-2 timeline", "rich project parsed", rich.is_object());
    if (!rich.is_object()) return;

    CHECK_EQ("FR-2 timeline", "tempoMap entries", rich["tempoMap"].size(), 2U);
    CHECK_EQ("FR-2 timeline", "tempo[0] tick", rich["tempoMap"][0].value("tick", -1), 0);
    CHECK_EQ("FR-2 timeline", "tempo[0] later track wins", rich["tempoMap"][0].value("microsecondsPerQuarter", -1), 600000);
    CHECK_EQ("FR-2 timeline", "tempo[1] tick scaled", rich["tempoMap"][1].value("tick", -1), 1920);
    CHECK_EQ("FR-2 timeline", "tempo[1] value", rich["tempoMap"][1].value("microsecondsPerQuarter", -1), 400000);

    CHECK_EQ("FR-2 timeline", "timeSignatures entries", rich["timeSignatures"].size(), 2U);
    CHECK_EQ("FR-2 timeline", "timeSig[0] numerator", rich["timeSignatures"][0].value("numerator", -1), 4);
    CHECK_EQ("FR-2 timeline", "timeSig[0] denominator from exponent", rich["timeSignatures"][0].value("denominator", -1), 4);
    CHECK_EQ("FR-2 timeline", "timeSig[1] tick scaled", rich["timeSignatures"][1].value("tick", -1), 2880 * 2);
    CHECK_EQ("FR-2 timeline", "timeSig[1] numerator 3", rich["timeSignatures"][1].value("numerator", -1), 3);

    CHECK_EQ("FR-2 timeline", "keySignatures entries", rich["keySignatures"].size(), 2U);
    CHECK_EQ("FR-2 timeline", "key[0] sharpsFlats same-tick later wins", rich["keySignatures"][0].value("sharpsFlats", -99), 2);
    CHECK_EQ("FR-2 timeline", "key[0] minor true", rich["keySignatures"][0].value("minor", false), true);
    CHECK_EQ("FR-2 timeline", "key[1] tick scaled", rich["keySignatures"][1].value("tick", -1), 960 * 2);
    CHECK_EQ("FR-2 timeline", "key[1] sharpsFlats negative two", rich["keySignatures"][1].value("sharpsFlats", -99), -2);
    CHECK_EQ("FR-2 timeline", "key[1] minor false", rich["keySignatures"][1].value("minor", true), false);

    CHECK_EQ("FR-2 tracks", "empty conductor skipped -> 2 tracks", rich["tracks"].size(), 2U);
    CHECK_TRUE("FR-2 scaling", "piano tick 480 scales to 960",
               hasNote(rich, "Piano", 60, 100, 0, 0, 960));
    CHECK_TRUE("FR-2 scaling", "overlay tick 240 scales to 480 duration",
               hasNote(rich, "Overlay", 72, 64, 1, 0, 480));
}

void testDefaultInsertedWhenFirstTempoAfterTickZero() {
    Bytes track;
    addMeta(track, 0, 0x03, ascii("Late"));
    addTimeSig(track, 0, 3, 2);   // tick 0 signature present
    addEvent(track, 0, channelMessage(0x90, 60, 100));
    addEvent(track, 480, channelMessage(0x80, 60, 0));
    addTempo(track, 480, 600000);
    addEndOfTrack(track, 0);

    const json project = midiToJson("late_tempo", smf(0, 480, {track}));
    CHECK_TRUE("FR-2 timeline", "late tempo parsed", project.is_object());
    if (!project.is_object()) return;
    CHECK_EQ("FR-2 timeline", "tempo size 2", project["tempoMap"].size(), 2U);
    CHECK_EQ("FR-2 timeline", "tick 0 tempo default 500000",
             project["tempoMap"][0].value("microsecondsPerQuarter", -1), 500000);
    CHECK_EQ("FR-2 timeline", "tempo[1] tick scaled 1920",
             project["tempoMap"][1].value("tick", -1), 1920);
    CHECK_EQ("FR-2 timeline", "tick 960 tempo 600000",
             project["tempoMap"][1].value("microsecondsPerQuarter", -1), 600000);
    CHECK_EQ("FR-2 timeline", "tick 0 signature kept 3/4", project["timeSignatures"][0].value("numerator", -1), 3);
}

void testNonDivisiblePpqRounding() {
    // 100 PPQ does not divide 960; 100-tick note -> 960 project ticks.
    Bytes track;
    addMeta(track, 0, 0x03, ascii("Round"));
    addEvent(track, 0, channelMessage(0x90, 60, 100));
    addEvent(track, 100, channelMessage(0x80, 60, 0));
    addEvent(track, 0, channelMessage(0x90, 62, 100));
    addEvent(track, 3, channelMessage(0x80, 62, 0));  // 3 * 9.6 = 28.8 -> llround -> 29
    addEndOfTrack(track, 0);
    const json project = midiToJson("round", smf(0, 100, {track}));
    CHECK_TRUE("FR-2 scaling", "non-divisible ppq parsed", project.is_object());
    if (!project.is_object()) return;
    CHECK_TRUE("FR-2 scaling", "100 ppq -> 960 ticks", hasNote(project, "Round", 60, 100, 0, 0, 960));
    CHECK_TRUE("FR-2 scaling", "3 ppq ticks rounds llround(28.8)=29",
               hasNote(project, "Round", 62, 100, 0, 960, 29));
}

void testArrangementRules() {
    // Empty track skipped, tracks keep source order, multi-channel kept in one track.
    Bytes empty;
    addMeta(empty, 0, 0x03, ascii("Empty"));
    addEndOfTrack(empty, 0);

    Bytes multi;
    addMeta(multi, 0, 0x03, ascii("Band"));
    addEvent(multi, 0, channelMessage(0x90, 60, 100));
    addEvent(multi, 0, channelMessage(0x91, 48, 90));
    addEvent(multi, 96, channelMessage(0x80, 60, 0));
    addEvent(multi, 0, channelMessage(0x81, 48, 0));
    addEndOfTrack(multi, 0);

    Bytes second;
    addMeta(second, 0, 0x03, ascii("Bass"));
    addEvent(second, 0, channelMessage(0x92, 36, 80));
    addEvent(second, 480, channelMessage(0x82, 36, 0));
    addEndOfTrack(second, 0);

    const json project = midiToJson("arrange", smf(1, 480, {empty, multi, second}));
    CHECK_TRUE("FR-2 tracks", "arrange parsed", project.is_object());
    if (!project.is_object()) return;
    CHECK_EQ("FR-2 tracks", "empty track produces no Track", project["tracks"].size(), 2U);
    if (project["tracks"].size() == 2U) {
        CHECK_EQ("FR-2 tracks", "first output track is Band", project["tracks"][0].value("name", ""), std::string("Band"));
        CHECK_EQ("FR-2 tracks", "second output track is Bass", project["tracks"][1].value("name", ""), std::string("Bass"));
        const json* bandClip = firstClipOfTrack(project, "Band");
        CHECK_TRUE("FR-2 tracks", "multi-channel notes stay in one track clip",
                   bandClip != nullptr && bandClip->value("notes", json::array()).size() == 2U);
    }
    // Canonical note order: startTick, pitch, channel, duration, velocity.
    const json* bandClip = firstClipOfTrack(project, "Band");
    if (bandClip && bandClip->contains("notes") && (*bandClip)["notes"].size() == 2U) {
        CHECK_EQ("FR-2 ordering", "notes sorted by pitch (48 before 60)",
                 (*bandClip)["notes"][0].value("pitch", -1), 48);
        CHECK_EQ("FR-2 ordering", "channel 1 note", (*bandClip)["notes"][0].value("channel", -1), 1);
        CHECK_EQ("FR-2 ordering", "second note pitch 60", (*bandClip)["notes"][1].value("pitch", -1), 60);
    } else {
        CHECK_TRUE("FR-2 ordering", "Band track has 2 notes", false);
    }
}

void testCanonicalControlOrder() {
    // Same tick: controls in fixed type order regardless of source order.
    Bytes track;
    addMeta(track, 0, 0x03, ascii("Order"));
    addEvent(track, 0, channelMessage(0xD0, 20));            // channel_pressure
    addEvent(track, 0, channelMessage(0xA0, 60, 30));        // poly_pressure
    addEvent(track, 0, channelMessage(0xE0, 0x00, 0x40));    // pitch_bend
    addEvent(track, 0, channelMessage(0xC0, 1));             // program_change
    addEvent(track, 0, channelMessage(0xB0, 7, 100));        // control_change
    addEvent(track, 0, channelMessage(0x90, 60, 100));       // note so clip length > 0
    addEvent(track, 480, channelMessage(0x80, 60, 0));
    addEndOfTrack(track, 0);
    const json project = midiToJson("control_order", smf(0, 480, {track}));
    CHECK_TRUE("FR-2 ordering", "control order parsed", project.is_object());
    if (!project.is_object()) return;
    const json* tr = findTrack(project, "Order");
    if (!tr) {
        CHECK_TRUE("FR-2 ordering", "control order track exists", false);
        return;
    }
    const json* clip = firstClipOfTrack(project, "Order");
    if (!clip) {
        CHECK_TRUE("FR-2 ordering", "control order clip exists", false);
        return;
    }
    std::vector<std::string> types;
    for (const auto& ev : (*clip)["controlEvents"]) types.push_back(ev.value("type", ""));
    const std::vector<std::string> expected = {
        "control_change", "program_change", "pitch_bend", "poly_pressure", "channel_pressure"};
    CHECK_EQ("FR-2 ordering", "canonical control event type order", types, expected);
    // Import assigns IDs after canonical ordering: t1, c2, n3, then e4..e8.
    std::vector<std::string> ids;
    for (const auto& ev : (*clip)["controlEvents"]) ids.push_back(ev.value("id", ""));
    const std::vector<std::string> expectedIds = {"e4", "e5", "e6", "e7", "e8"};
    CHECK_EQ("FR-2 ids", "control event ids follow canonical order", ids, expectedIds);
    CHECK_EQ("FR-2 ids", "nextId after control order import", project.value("nextId", -1), 9);
}

void testJsonShape() {
    Bytes track;
    addMeta(track, 0, 0x03, ascii("Shape"));
    addEvent(track, 0, channelMessage(0x90, 60, 100));
    addEvent(track, 0, channelMessage(0xC0, 3));
    addEvent(track, 480, channelMessage(0x80, 60, 0));
    addEvent(track, 0, channelMessage(0xB0, 64, 127));
    addEndOfTrack(track, 0);
    const fs::path jsonPath = gTmpDir / "shape.json";
    const json project = midiToJson("shape", smf(0, 480, {track}));
    CHECK_TRUE("FR-3 shape", "shape project parsed", project.is_object());
    if (!project.is_object()) return;
    CHECK_EQ("FR-3 shape", "format field", project.value("format", ""), std::string("daw.project"));
    CHECK_EQ("FR-3 shape", "version field", project.value("version", -1), 5);
    CHECK_EQ("FR-3 shape", "ppq field", project.value("ppq", -1), 960);
    CHECK_EQ("FR-3 shape", "nextId field", project.value("nextId", -1), 6);

    const std::string text = readTextFile(jsonPath);
    const std::vector<std::string> topKeys = {
        "format", "version", "ppq", "nextId", "tempoMap", "timeSignatures", "keySignatures", "markers", "audioSources",
        "tracks"};
    CHECK_EQ("FR-3 shape", "top-level key order", topLevelKeys(text), topKeys);
    CHECK_EQ("FR-3 shape", "tempo key order", objectKeys(text, "tempoMap/0"),
             (std::vector<std::string>{"tick", "microsecondsPerQuarter"}));
    CHECK_EQ("FR-3 shape", "time signature key order", objectKeys(text, "timeSignatures/0"),
             (std::vector<std::string>{"tick", "numerator", "denominator"}));

    const std::vector<std::string> trackKeys = {
        "id", "name", "channel", "gain", "pan", "mute", "solo", "route", "instrument", "effects", "clips",
        "automation"};
    CHECK_EQ("FR-3 shape", "track key order", objectKeys(text, "tracks/0"), trackKeys);
    CHECK_EQ("FR-3 shape", "instrument key order", objectKeys(text, "tracks/0/instrument"),
             (std::vector<std::string>{"id", "preset"}));
    CHECK_EQ("FR-3 shape", "clip key order", objectKeys(text, "tracks/0/clips/0"),
             (std::vector<std::string>{"id", "startTick", "lengthTicks", "notes", "controlEvents", "kind", "sourceId",
                                       "sourceOffsetTicks", "gain", "fadeInTicks", "fadeOutTicks", "loopEnabled",
                                       "loopTicks"}));

    const json* tr = findTrack(project, "Shape");
    CHECK_TRUE("FR-3 shape", "track present", tr != nullptr);
    if (!tr) return;
    CHECK_EQ("FR-3 shape", "track has exactly the required keys", tr->size(), 12U);
    CHECK_EQ("FR-3 shape", "track id", tr->value("id", ""), std::string("t1"));
    CHECK_EQ("FR-3 shape", "track name", tr->value("name", ""), std::string("Shape"));
    CHECK_EQ("FR-3 shape", "track channel default", tr->value("channel", -1), 0);
    CHECK_EQ("FR-3 shape", "track gain default", tr->value("gain", -1.0), 1.0);
    CHECK_EQ("FR-3 shape", "track pan default", tr->value("pan", -99.0), 0.0);
    CHECK_EQ("FR-3 shape", "track mute default", tr->value("mute", true), false);
    CHECK_EQ("FR-3 shape", "track solo default", tr->value("solo", true), false);
    CHECK_EQ("FR-3 shape", "track route default", tr->value("route", ""), std::string("master"));
    CHECK_EQ("FR-3 shape", "track instrument id", tr->value("instrument", json()).value("id", ""),
             std::string("builtin.synth"));
    CHECK_EQ("FR-3 shape", "track instrument preset", tr->value("instrument", json()).value("preset", ""),
             std::string("default"));
    CHECK_EQ("FR-3 shape", "track effects default empty", tr->value("effects", json::array()).size(), 0U);
    CHECK_EQ("FR-3 shape", "track automation default empty", tr->value("automation", json::array()).size(), 0U);
    CHECK_EQ("FR-3 shape", "track clips count", tr->value("clips", json::array()).size(), 1U);

    const json* clip = firstClipOfTrack(project, "Shape");
    CHECK_TRUE("FR-3 shape", "one clip", clip != nullptr);
    if (!clip) return;
    CHECK_EQ("FR-3 shape", "clip id", clip->value("id", ""), std::string("c2"));
    CHECK_EQ("FR-3 shape", "clip startTick", clip->value("startTick", -1), 0);
    CHECK_EQ("FR-3 shape", "clip lengthTicks", clip->value("lengthTicks", -1), 961);
    CHECK_EQ("FR-3 shape", "clip key count", clip->size(), 13U);

    const json* note = clip->contains("notes") && (*clip)["notes"].size() == 1 ? &(*clip)["notes"][0] : nullptr;
    CHECK_TRUE("FR-3 shape", "one note", note != nullptr);
    CHECK_EQ("FR-3 shape", "note key order", objectKeys(text, "tracks/0/clips/0/notes/0"),
             (std::vector<std::string>{"id", "pitch", "velocity", "channel", "startTick", "durationTicks"}));
    if (note) {
        CHECK_EQ("FR-3 shape", "note keys count", note->size(), 6U);
        CHECK_EQ("FR-3 shape", "note id", note->value("id", ""), std::string("n3"));
        CHECK_EQ("FR-3 shape", "note pitch", note->value("pitch", -1), 60);
        CHECK_EQ("FR-3 shape", "note velocity", note->value("velocity", -1), 100);
        CHECK_EQ("FR-3 shape", "note channel", note->value("channel", -1), 0);
        CHECK_EQ("FR-3 shape", "note startTick", note->value("startTick", -1), 0);
        CHECK_EQ("FR-3 shape", "note durationTicks", note->value("durationTicks", -1), 960);
    }

    // Control events live in the clip; both at relative tick 0 and 960.
    if (clip->contains("controlEvents") && (*clip)["controlEvents"].size() == 2U) {
        const json& prog = (*clip)["controlEvents"][0];
        CHECK_EQ("FR-3 shape", "program_change first at tick 0", prog.value("type", ""), std::string("program_change"));
        CHECK_EQ("FR-3 shape", "program_change keys count", prog.size(), 5U);
        CHECK_EQ("FR-3 shape", "program_change has no number key", prog.contains("number"), false);
        CHECK_EQ("FR-3 shape", "program_change key order", objectKeys(text, "tracks/0/clips/0/controlEvents/0"),
                 (std::vector<std::string>{"id", "tick", "type", "channel", "program"}));
        CHECK_EQ("FR-3 shape", "program_change id", prog.value("id", ""), std::string("e4"));
        const json& cc = (*clip)["controlEvents"][1];
        CHECK_EQ("FR-3 shape", "control_change second at tick 960", cc.value("type", ""), std::string("control_change"));
        CHECK_EQ("FR-3 shape", "control_change tick relative", cc.value("tick", -1), 960);
        CHECK_EQ("FR-3 shape", "control_change keys count", cc.size(), 6U);
        CHECK_EQ("FR-3 shape", "control_change has no program key", cc.contains("program"), false);
        CHECK_EQ("FR-3 shape", "control_change key order", objectKeys(text, "tracks/0/clips/0/controlEvents/1"),
                 (std::vector<std::string>{"id", "tick", "type", "channel", "number", "value"}));
        CHECK_EQ("FR-3 shape", "control_change id", cc.value("id", ""), std::string("e5"));
    } else if (clip->contains("controlEvents")) {
        CHECK_TRUE("FR-3 shape", "two control events in clip", (*clip)["controlEvents"].size() == 2U);
    }
    // The CLI's json2midi must accept its own output.
    const fs::path midOut = gTmpDir / "shape_rebuilt.mid";
    fs::remove(midOut);
    const RunResult r2 = runCli({"json2midi", jsonPath.string(), midOut.string()});
    CHECK_EQ("FR-3 shape", "json2midi accepts v2 output", r2.exitCode, 0);
    CHECK_TRUE("FR-3 shape", "json2midi writes output", fs::exists(midOut));
}

Bytes makeRichMidi() {
    Bytes conductor;
    addMeta(conductor, 0, 0x03, ascii("Conductor"));
    addTempo(conductor, 0, 500000);
    addTimeSig(conductor, 0, 4, 2);
    addKeySig(conductor, 0, 0, 0);
    addTempo(conductor, 960, 400000);
    addTimeSig(conductor, 1920, 3, 2);
    addKeySig(conductor, 0, -2, 0);
    addEndOfTrack(conductor, 0);

    Bytes piano;
    addMeta(piano, 0, 0x03, ascii("Piano"));
    addEvent(piano, 0, channelMessage(0xC0, 1));
    addEvent(piano, 0, channelMessage(0xB0, 7, 100));
    addEvent(piano, 0, channelMessage(0xB0, 64, 127));
    addEvent(piano, 0, channelMessage(0xE0, 0x00, 0x40));
    addEvent(piano, 0, channelMessage(0xA0, 60, 30));
    addEvent(piano, 0, channelMessage(0xD0, 20));
    // Overlapping same-pitch notes.
    addEvent(piano, 96, channelMessage(0x90, 60, 100));
    addEvent(piano, 96, channelMessage(0x90, 60, 70));
    addEvent(piano, 96, channelMessage(0x80, 60, 0));
    addEvent(piano, 96, channelMessage(0x80, 60, 0));
    // Second channel in same track.
    addEvent(piano, 0, channelMessage(0x91, 48, 80));
    addEvent(piano, 192, channelMessage(0x81, 48, 0));
    // Dropped meta.
    addMeta(piano, 0, 0x01, ascii("a lyric"));
    addMeta(piano, 0, 0x05, ascii("copyright"));
    addEndOfTrack(piano, 0);

    Bytes bass;
    addMeta(bass, 0, 0x03, ascii("Bass"));
    addEvent(bass, 0, channelMessage(0x92, 36, 90));
    addEvent(bass, 480, channelMessage(0x82, 36, 0));
    addEvent(bass, 0, channelMessage(0xE2, 0x7F, 0x7F));
    addEvent(bass, 0, channelMessage(0xB2, 64, 0));
    addEndOfTrack(bass, 0);

    return smf(1, 480, {conductor, piano, bass});
}

void testTrackNameEmptyFallsBackAndWarnings() {
    // Empty 0x03 name should fall back to "Track N"; SysEx and unknown meta are dropped
    // and still reported (exit 0, warning on stderr) while data survives.
    Bytes track;
    addMeta(track, 0, 0x03, {});                      // empty name
    addMeta(track, 0, 0x01, ascii("lyric"));          // unknown meta
    addMeta(track, 0, 0x06, ascii("marker"));         // unknown meta
    track.push_back(0x00);
    track.push_back(0xF0);
    track.push_back(0x02);
    track.push_back(0x7E);
    track.push_back(0xF7);
    addEvent(track, 0, channelMessage(0x90, 60, 100));
    addEvent(track, 480, channelMessage(0x80, 60, 0));
    addEndOfTrack(track, 0);

    RunResult run;
    const json project = midiToJson("warnings", smf(1, 480, {track}), &run);
    CHECK_EQ("FR-2 warnings", "midi2json with droppable events still exits 0", run.exitCode, 0);
    CHECK_TRUE("FR-2 warnings", "project parsed", project.is_object());
    if (!project.is_object()) return;
    CHECK_TRUE("FR-2 track", "empty 0x03 name falls back to Track 1",
               findTrack(project, "Track 1") != nullptr);
    CHECK_TRUE("FR-2 note pairing", "note survives dropped meta/SysEx",
               hasNote(project, "Track 1", 60, 100, 0, 0, 960));
    CHECK_TRUE("FR-2 warnings", "dropped SysEx/unknown meta produce warning on stderr",
               !run.err.empty());
}

void testFormatOtherThanZeroAndOneRejected() {
    Bytes endTrack;
    addEndOfTrack(endTrack);
    const Bytes file = smf(3, 480, {endTrack});
    const fs::path in = gTmpDir / "format3.mid";
    const fs::path out = gTmpDir / "format3.json";
    fs::remove(out);
    writeBytesFile(in, file);
    const RunResult run = runCli({"midi2json", in.string(), out.string()});
    CHECK_TRUE("FR-1 error", "format 3 returns non-zero", run.exitCode != 0);
    CHECK_TRUE("FR-1 error", "format 3 leaves no output", !fs::exists(out));
}

void testUnknownMetaAndSysExDoNotCreateTrack() {
    Bytes track;
    addMeta(track, 0, 0x03, ascii("MetaOnly"));
    addMeta(track, 0, 0x01, ascii("lyric"));
    addTempo(track, 0, 500000);
    addEndOfTrack(track, 0);
    const json project = midiToJson("meta_only", smf(0, 480, {track}));
    CHECK_TRUE("FR-2 tracks", "meta-only track parsed", project.is_object());
    if (!project.is_object()) return;
    CHECK_EQ("FR-2 tracks", "meta-only track creates no Track", project["tracks"].size(), 0U);
    CHECK_EQ("FR-2 tracks", "meta-only project nextId stays 1", project.value("nextId", -1), 1);
    CHECK_EQ("FR-2 tracks", "meta-only project has empty keySignatures", project["keySignatures"].size(), 0U);
}

void testJsonToMidiRejectsPartialOutputWhenInvalid() {
    // Existing output file must not be overwritten/left half-written on validation failure.
    const fs::path inJson = gTmpDir / "partial_in.json";
    const fs::path out = gTmpDir / "partial_out.mid";
    writeTextFile(inJson, "{ not valid json");
    fs::remove(out);
    const RunResult run = runCli({"json2midi", inJson.string(), out.string()});
    CHECK_TRUE("FR-5 CLI", "invalid JSON returns non-zero", run.exitCode != 0);
    CHECK_TRUE("FR-5 CLI", "invalid JSON does not create output", !fs::exists(out));
    // Existing output file with sentinel content must remain untouched.
    writeTextFile(out, "SENTINEL");
    const RunResult run2 = runCli({"json2midi", inJson.string(), out.string()});
    CHECK_TRUE("FR-5 CLI", "invalid JSON returns non-zero with existing output", run2.exitCode != 0);
    CHECK_EQ("FR-5 CLI", "existing output untouched on failure", readTextFile(out), std::string("SENTINEL"));
    // Same for midi2json on parse failure.
    const fs::path badMidi = gTmpDir / "partial_in.mid";
    writeBytesFile(badMidi, bytes({'M', 'T', 'h', 'd', 0, 0}));
    const fs::path outJson = gTmpDir / "partial_out.json";
    writeTextFile(outJson, "SENTINEL");
    const RunResult run3 = runCli({"midi2json", badMidi.string(), outJson.string()});
    CHECK_TRUE("FR-5 CLI", "midi2json invalid returns non-zero with existing output", run3.exitCode != 0);
    CHECK_EQ("FR-5 CLI", "existing json output untouched on failure", readTextFile(outJson), std::string("SENTINEL"));
}

void testRoundTripMidiJsonMidiJson() {
    const Bytes source = makeRichMidi();
    const fs::path inMid = gTmpDir / "rt_source.mid";
    const fs::path json1 = gTmpDir / "rt_1.json";
    const fs::path mid2 = gTmpDir / "rt_2.mid";
    const fs::path json2 = gTmpDir / "rt_3.json";
    for (const auto& p : {json1, mid2, json2}) fs::remove(p);
    writeBytesFile(inMid, source);

    const RunResult r1 = runCli({"midi2json", inMid.string(), json1.string()});
    CHECK_EQ("FR-4/FR-6 roundtrip", "midi2json #1 exit", r1.exitCode, 0);
    const RunResult r2 = runCli({"json2midi", json1.string(), mid2.string()});
    CHECK_EQ("FR-4/FR-6 roundtrip", "json2midi exit", r2.exitCode, 0);
    const RunResult r3 = runCli({"midi2json", mid2.string(), json2.string()});
    CHECK_EQ("FR-4/FR-6 roundtrip", "midi2json #2 exit", r3.exitCode, 0);

    CHECK_TRUE("FR-4/FR-6 roundtrip", "all round-trip outputs exist",
               fs::exists(json1) && fs::exists(mid2) && fs::exists(json2));
    if (!fs::exists(json1) || !fs::exists(mid2) || !fs::exists(json2)) return;
    const std::string text1 = readTextFile(json1);
    const std::string text2 = readTextFile(json2);
    CHECK_EQ("FR-6 roundtrip", "MIDI->JSON->MIDI->JSON JSON text identical", text2, text1);
    const json parsed1 = parseJsonOrNull(text1);
    CHECK_EQ("FR-6 roundtrip", "output version 5", parsed1.value("version", -1), 5);
    CHECK_EQ("FR-6 roundtrip", "two tracks (empty conductor dropped)", parsed1["tracks"].size(), 2U);

    // Determinism: running the same conversion on the same inputs yields byte-identical output.
    const fs::path json1b = gTmpDir / "rt_1b.json";
    const fs::path mid2b = gTmpDir / "rt_2b.mid";
    fs::remove(json1b);
    fs::remove(mid2b);
    runCli({"midi2json", inMid.string(), json1b.string()});
    runCli({"json2midi", json1.string(), mid2b.string()});
    CHECK_TRUE("NFR-1 determinism", "midi2json deterministic",
               fs::exists(json1b) && readTextFile(json1b) == text1);
    CHECK_TRUE("NFR-1 determinism", "json2midi deterministic",
               fs::exists(mid2b) && readTextFile(mid2b) == readTextFile(mid2));

    // Exported MIDI must parse back again (format 1, PPQ 960, two tracks).
    const json reloaded = midiToJson("rt_reload", readBytesFile(mid2));
    if (reloaded.is_object()) {
        CHECK_EQ("FR-4 export", "exported file has 2 tracks (empty conductor dropped)",
                 reloaded["tracks"].size(), 2U);
        CHECK_EQ("FR-4 export", "exported ppq 960", reloaded.value("ppq", -1), 960);
        CHECK_EQ("FR-4 export", "reloaded tracks have one clip each",
                 reloaded["tracks"][0]["clips"].size(), 1U);
        // Export converts relative ticks back to absolute: piano clip starts at 0; bass clip at 0.
        CHECK_EQ("FR-4 export", "piano note absolute start preserved",
                 reloaded["tracks"][0]["clips"][0].value("startTick", -1), 0);
    } else {
        CHECK_TRUE("FR-4 export", "exported MIDI parses via midi2json", false);
    }
}

// Canonical v4 project used for round-trip and query tests. Field order matches the
// documented JSON v4 field order, arrays are in canonical order, and IDs are globally
// unique with nextId greater than the largest sequence.
const std::string kCanonicalV2 =
    "{\n"
    "  \"format\": \"daw.project\",\n"
    "  \"version\": 5,\n"
    "  \"ppq\": 960,\n"
    "  \"nextId\": 14,\n"
    "  \"tempoMap\": [\n"
    "    { \"tick\": 0, \"microsecondsPerQuarter\": 500000 },\n"
    "    { \"tick\": 960, \"microsecondsPerQuarter\": 400000 }\n"
    "  ],\n"
    "  \"timeSignatures\": [\n"
    "    { \"tick\": 0, \"numerator\": 4, \"denominator\": 4 },\n"
    "    { \"tick\": 1920, \"numerator\": 3, \"denominator\": 8 }\n"
    "  ],\n"
    "  \"keySignatures\": [\n"
    "    { \"tick\": 0, \"sharpsFlats\": -2, \"minor\": false },\n"
    "    { \"tick\": 7680, \"sharpsFlats\": 3, \"minor\": true }\n"
    "  ],\n"
    "  \"markers\": [\n"
    "  ],\n"
    "  \"audioSources\": [\n"
    "  ],\n"
    "  \"tracks\": [\n"
    "    {\n"
    "      \"id\": \"t1\",\n"
    "      \"name\": \"Piano\",\n"
    "      \"channel\": 0,\n"
    "      \"gain\": 1.0,\n"
    "      \"pan\": 0.0,\n"
    "      \"mute\": false,\n"
    "      \"solo\": false,\n"
    "      \"route\": \"master\",\n"
    "      \"instrument\": { \"id\": \"builtin.synth\", \"preset\": \"default\" },\n"
    "      \"effects\": [],\n"
    "      \"clips\": [\n"
    "        {\n"
    "          \"id\": \"c2\",\n"
    "          \"startTick\": 0,\n"
    "          \"lengthTicks\": 1440,\n"
    "          \"notes\": [\n"
    "            { \"id\": \"n3\", \"pitch\": 60, \"velocity\": 100, \"channel\": 0, \"startTick\": 0, \"durationTicks\": 960 },\n"
    "            { \"id\": \"n4\", \"pitch\": 62, \"velocity\": 90, \"channel\": 1, \"startTick\": 960, \"durationTicks\": 480 },\n"
    "            { \"id\": \"n5\", \"pitch\": 64, \"velocity\": 80, \"channel\": 2, \"startTick\": 960, \"durationTicks\": 0 }\n"
    "          ],\n"
    "          \"controlEvents\": [\n"
    "            { \"id\": \"e6\", \"tick\": 0, \"type\": \"program_change\", \"channel\": 2, \"program\": 5 },\n"
    "            { \"id\": \"e7\", \"tick\": 480, \"type\": \"control_change\", \"channel\": 2, \"number\": 7, \"value\": 100 },\n"
    "            { \"id\": \"e8\", \"tick\": 720, \"type\": \"pitch_bend\", \"channel\": 2, \"value\": 8192 },\n"
    "            { \"id\": \"e9\", \"tick\": 840, \"type\": \"poly_pressure\", \"channel\": 2, \"number\": 60, \"value\": 40 },\n"
    "            { \"id\": \"e10\", \"tick\": 900, \"type\": \"channel_pressure\", \"channel\": 2, \"value\": 50 }\n"
    "          ],\n"
    "          \"kind\": \"midi\",\n"
    "          \"sourceId\": \"\",\n"
    "          \"sourceOffsetTicks\": 0,\n"
    "          \"gain\": 1.0,\n"
    "          \"fadeInTicks\": 0,\n"
    "          \"fadeOutTicks\": 0,\n"
    "          \"loopEnabled\": false,\n"
    "          \"loopTicks\": 0\n"
    "        }\n"
    "      ],\n"
    "      \"automation\": []\n"
    "    },\n"
    "    {\n"
    "      \"id\": \"t11\",\n"
    "      \"name\": \"Bass\",\n"
    "      \"channel\": 0,\n"
    "      \"gain\": 1.0,\n"
    "      \"pan\": 0.0,\n"
    "      \"mute\": false,\n"
    "      \"solo\": false,\n"
    "      \"route\": \"master\",\n"
    "      \"instrument\": { \"id\": \"builtin.synth\", \"preset\": \"default\" },\n"
    "      \"effects\": [],\n"
    "      \"clips\": [\n"
    "        {\n"
    "          \"id\": \"c12\",\n"
    "          \"startTick\": 0,\n"
    "          \"lengthTicks\": 960,\n"
    "          \"notes\": [\n"
    "            { \"id\": \"n13\", \"pitch\": 36, \"velocity\": 90, \"channel\": 2, \"startTick\": 0, \"durationTicks\": 960 }\n"
    "          ],\n"
    "          \"controlEvents\": [],\n"
    "          \"kind\": \"midi\",\n"
    "          \"sourceId\": \"\",\n"
    "          \"sourceOffsetTicks\": 0,\n"
    "          \"gain\": 1.0,\n"
    "          \"fadeInTicks\": 0,\n"
    "          \"fadeOutTicks\": 0,\n"
    "          \"loopEnabled\": false,\n"
    "          \"loopTicks\": 0\n"
    "        }\n"
    "      ],\n"
    "      \"automation\": []\n"
    "    }\n"
    "  ]\n"
    "}\n";

const std::string kEmptyV2 =
    "{\n"
    "  \"format\": \"daw.project\",\n"
    "  \"version\": 5,\n"
    "  \"ppq\": 960,\n"
    "  \"nextId\": 1,\n"
    "  \"tempoMap\": [\n"
    "    { \"tick\": 0, \"microsecondsPerQuarter\": 500000 }\n"
    "  ],\n"
    "  \"timeSignatures\": [\n"
    "    { \"tick\": 0, \"numerator\": 4, \"denominator\": 4 }\n"
    "  ],\n"
    "  \"keySignatures\": [\n"
    "  ],\n"
    "  \"markers\": [\n"
    "  ],\n"
    "  \"audioSources\": [\n"
    "  ],\n"
    "  \"tracks\": []\n"
    "}\n";

void testRoundTripJsonMidiJson() {
    const fs::path inJson = gTmpDir / "j2m_in.json";
    const fs::path mid = gTmpDir / "j2m.mid";
    const fs::path outJson = gTmpDir / "j2m_out.json";
    fs::remove(mid);
    fs::remove(outJson);
    writeTextFile(inJson, kCanonicalV2);

    const RunResult r1 = runCli({"json2midi", inJson.string(), mid.string()});
    CHECK_EQ("FR-4/FR-6 roundtrip", "json2midi exit", r1.exitCode, 0);
    CHECK_TRUE("FR-4/FR-6 roundtrip", "json2midi produced file", fs::exists(mid));
    if (!fs::exists(mid)) return;
    const RunResult r2 = runCli({"midi2json", mid.string(), outJson.string()});
    CHECK_EQ("FR-4/FR-6 roundtrip", "midi2json exit", r2.exitCode, 0);
    CHECK_TRUE("FR-4/FR-6 roundtrip", "midi2json produced file", fs::exists(outJson));
    if (!fs::exists(outJson)) return;

    const std::string outText = readTextFile(outJson);
    CHECK_EQ("FR-6 roundtrip", "JSON->MIDI->JSON text identical to canonical input", outText, kCanonicalV2);
    CHECK_EQ("FR-6 roundtrip", "JSON->MIDI->JSON project content identical",
             parseJsonOrNull(outText), parseJsonOrNull(kCanonicalV2));

    // Re-running json2midi on the re-imported JSON should reproduce identical bytes -> stable text.
    const fs::path midB = gTmpDir / "j2m_b.mid";
    const fs::path outJsonB = gTmpDir / "j2m_out_b.json";
    fs::remove(midB);
    fs::remove(outJsonB);
    runCli({"json2midi", outJson.string(), midB.string()});
    runCli({"midi2json", midB.string(), outJsonB.string()});
    CHECK_EQ("FR-6 roundtrip", "second round-trip JSON text identical",
             fs::exists(outJsonB) ? readTextFile(outJsonB) : std::string("<missing>"), outText);
}

void testJsonToMidiEmptyProjectAllowed() {
    // tracks may be empty; only tempoMap/timeSignatures must be non-empty.
    const fs::path inJson = gTmpDir / "empty_in.json";
    const fs::path mid = gTmpDir / "empty.mid";
    const fs::path backJson = gTmpDir / "empty_back.json";
    fs::remove(mid);
    fs::remove(backJson);
    writeTextFile(inJson, kEmptyV2);
    const RunResult r = runCli({"json2midi", inJson.string(), mid.string()});
    CHECK_EQ("FR-4 export", "empty project json2midi exit", r.exitCode, 0);
    CHECK_TRUE("FR-4 export", "empty project output exists", fs::exists(mid));
    if (fs::exists(mid)) {
        const RunResult r2 = runCli({"midi2json", mid.string(), backJson.string()});
        CHECK_EQ("FR-4 export", "empty project MIDI re-imports", r2.exitCode, 0);
        if (fs::exists(backJson)) {
            CHECK_EQ("FR-4 export", "empty project re-import text equals canonical",
                     readTextFile(backJson), kEmptyV2);
        } else {
            CHECK_TRUE("FR-4 export", "empty project re-import output exists", false);
        }
        const json back = midiToJson("empty_back", readBytesFile(mid));
        if (back.is_object()) {
            CHECK_EQ("FR-4 export", "empty project still has no tracks", back["tracks"].size(), 0U);
            CHECK_EQ("FR-4 export", "timeline survives", back["tempoMap"][0].value("microsecondsPerQuarter", -1), 500000);
            CHECK_EQ("FR-4 export", "empty project nextId 1", back.value("nextId", -1), 1);
        } else {
            CHECK_TRUE("FR-4 export", "empty project MIDI re-imports as JSON", false);
        }
    }
}

// ---------- v1 -> v2 migration ----------

const std::string kMigrationV1 =
    "{\n"
    "  \"format\": \"daw.project\",\n"
    "  \"version\": 1,\n"
    "  \"ppq\": 960,\n"
    "  \"tempoMap\": [\n"
    "    { \"tick\": 0, \"microsecondsPerQuarter\": 500000 },\n"
    "    { \"tick\": 960, \"microsecondsPerQuarter\": 400000 }\n"
    "  ],\n"
    "  \"timeSignatures\": [\n"
    "    { \"tick\": 0, \"numerator\": 4, \"denominator\": 4 },\n"
    "    { \"tick\": 1920, \"numerator\": 3, \"denominator\": 8 }\n"
    "  ],\n"
    "  \"keySignatures\": [\n"
    "    { \"tick\": 0, \"sharpsFlats\": -2, \"minor\": false },\n"
    "    { \"tick\": 7680, \"sharpsFlats\": 3, \"minor\": true }\n"
    "  ],\n"
    "  \"tracks\": [\n"
    "    {\n"
    "      \"name\": \"Piano\",\n"
    "      \"notes\": [\n"
    "        { \"pitch\": 62, \"velocity\": 90, \"channel\": 1, \"startTick\": 1440, \"durationTicks\": 480 },\n"
    "        { \"pitch\": 60, \"velocity\": 100, \"channel\": 0, \"startTick\": 960, \"durationTicks\": 480 }\n"
    "      ],\n"
    "      \"controlEvents\": [\n"
    "        { \"tick\": 1200, \"type\": \"control_change\", \"channel\": 2, \"number\": 7, \"value\": 100 },\n"
    "        { \"tick\": 960, \"type\": \"program_change\", \"channel\": 2, \"program\": 5 }\n"
    "      ]\n"
    "    },\n"
    "    {\n"
    "      \"name\": \"Bass\",\n"
    "      \"notes\": [\n"
    "        { \"pitch\": 36, \"velocity\": 90, \"channel\": 2, \"startTick\": 0, \"durationTicks\": 960 }\n"
    "      ],\n"
    "      \"controlEvents\": []\n"
    "    }\n"
    "  ]\n"
    "}\n";

const std::string kMigrationV3 =
    "{\n"
    "  \"format\": \"daw.project\",\n"
    "  \"version\": 5,\n"
    "  \"ppq\": 960,\n"
    "  \"nextId\": 10,\n"
    "  \"tempoMap\": [\n"
    "    { \"tick\": 0, \"microsecondsPerQuarter\": 500000 },\n"
    "    { \"tick\": 960, \"microsecondsPerQuarter\": 400000 }\n"
    "  ],\n"
    "  \"timeSignatures\": [\n"
    "    { \"tick\": 0, \"numerator\": 4, \"denominator\": 4 },\n"
    "    { \"tick\": 1920, \"numerator\": 3, \"denominator\": 8 }\n"
    "  ],\n"
    "  \"keySignatures\": [\n"
    "    { \"tick\": 0, \"sharpsFlats\": -2, \"minor\": false },\n"
    "    { \"tick\": 7680, \"sharpsFlats\": 3, \"minor\": true }\n"
    "  ],\n"
    "  \"markers\": [\n"
    "  ],\n"
    "  \"audioSources\": [\n"
    "  ],\n"
    "  \"tracks\": [\n"
    "    {\n"
    "      \"id\": \"t1\",\n"
    "      \"name\": \"Piano\",\n"
    "      \"channel\": 0,\n"
    "      \"gain\": 1.0,\n"
    "      \"pan\": 0.0,\n"
    "      \"mute\": false,\n"
    "      \"solo\": false,\n"
    "      \"route\": \"master\",\n"
    "      \"instrument\": { \"id\": \"builtin.synth\", \"preset\": \"default\" },\n"
    "      \"effects\": [],\n"
    "      \"clips\": [\n"
    "        {\n"
    "          \"id\": \"c2\",\n"
    "          \"startTick\": 960,\n"
    "          \"lengthTicks\": 960,\n"
    "          \"notes\": [\n"
    "            { \"id\": \"n3\", \"pitch\": 60, \"velocity\": 100, \"channel\": 0, \"startTick\": 0, \"durationTicks\": 480 },\n"
    "            { \"id\": \"n4\", \"pitch\": 62, \"velocity\": 90, \"channel\": 1, \"startTick\": 480, \"durationTicks\": 480 }\n"
    "          ],\n"
    "          \"controlEvents\": [\n"
    "            { \"id\": \"e5\", \"tick\": 0, \"type\": \"program_change\", \"channel\": 2, \"program\": 5 },\n"
    "            { \"id\": \"e6\", \"tick\": 240, \"type\": \"control_change\", \"channel\": 2, \"number\": 7, \"value\": 100 }\n"
    "          ],\n"
    "          \"kind\": \"midi\",\n"
    "          \"sourceId\": \"\",\n"
    "          \"sourceOffsetTicks\": 0,\n"
    "          \"gain\": 1.0,\n"
    "          \"fadeInTicks\": 0,\n"
    "          \"fadeOutTicks\": 0,\n"
    "          \"loopEnabled\": false,\n"
    "          \"loopTicks\": 0\n"
    "        }\n"
    "      ],\n"
    "      \"automation\": []\n"
    "    },\n"
    "    {\n"
    "      \"id\": \"t7\",\n"
    "      \"name\": \"Bass\",\n"
    "      \"channel\": 0,\n"
    "      \"gain\": 1.0,\n"
    "      \"pan\": 0.0,\n"
    "      \"mute\": false,\n"
    "      \"solo\": false,\n"
    "      \"route\": \"master\",\n"
    "      \"instrument\": { \"id\": \"builtin.synth\", \"preset\": \"default\" },\n"
    "      \"effects\": [],\n"
    "      \"clips\": [\n"
    "        {\n"
    "          \"id\": \"c8\",\n"
    "          \"startTick\": 0,\n"
    "          \"lengthTicks\": 960,\n"
    "          \"notes\": [\n"
    "            { \"id\": \"n9\", \"pitch\": 36, \"velocity\": 90, \"channel\": 2, \"startTick\": 0, \"durationTicks\": 960 }\n"
    "          ],\n"
    "          \"controlEvents\": [],\n"
    "          \"kind\": \"midi\",\n"
    "          \"sourceId\": \"\",\n"
    "          \"sourceOffsetTicks\": 0,\n"
    "          \"gain\": 1.0,\n"
    "          \"fadeInTicks\": 0,\n"
    "          \"fadeOutTicks\": 0,\n"
    "          \"loopEnabled\": false,\n"
    "          \"loopTicks\": 0\n"
    "        }\n"
    "      ],\n"
    "      \"automation\": []\n"
    "    }\n"
    "  ]\n"
    "}\n";

void testV1MigrationViaCli() {
    const fs::path inJson = gTmpDir / "mig_v1.json";
    const fs::path outJson = gTmpDir / "mig_v2.json";
    fs::remove(outJson);
    writeTextFile(inJson, kMigrationV1);

    // edit with an empty batch performs the migration and writes canonical v2 text.
    const RunResult run = runEdit("mig_empty", inJson, json::array(), outJson);
    CHECK_EQ("FR-7 migration", "edit v1 file exit 0", run.exitCode, 0);
    CHECK_TRUE("FR-7 migration", "edit v1 file prints migration notice to stderr",
               run.err.find("migrated project from version 1 to version 5") != std::string::npos);
    CHECK_EQ("FR-7 migration", "edit v1 stdout summary", run.out,
             std::string("tracks=2 notes=3 controlEvents=2 created=\n"));
    CHECK_TRUE("FR-7 migration", "migrated output written", fs::exists(outJson));
    if (!fs::exists(outJson)) return;
    const std::string migrated = readTextFile(outJson);
    CHECK_EQ("FR-7 migration", "migrated v2 text matches expected", migrated, kMigrationV3);

    const json parsed = parseJsonOrNull(migrated);
    CHECK_EQ("FR-7 migration", "migrated version 5", parsed.value("version", -1), 5);
    CHECK_EQ("FR-7 migration", "migrated nextId 10", parsed.value("nextId", -1), 10);
    CHECK_EQ("FR-7 migration", "migratedFromV1 is not written to JSON", parsed.contains("migratedFromV1"), false);
    CHECK_EQ("FR-7 migration", "timeline tempo preserved", parsed["tempoMap"].size(), 2U);
    CHECK_EQ("FR-7 migration", "timeline time signatures preserved", parsed["timeSignatures"].size(), 2U);
    CHECK_EQ("FR-7 migration", "timeline key signatures preserved", parsed["keySignatures"].size(), 2U);
    CHECK_EQ("FR-7 migration", "key signature value preserved", parsed["keySignatures"][1].value("sharpsFlats", -99), 3);

    // Per-track migration: one clip, start at earliest event, relative ticks, length formula.
    const json* pianoClip = findClip(parsed, "c2");
    CHECK_TRUE("FR-7 migration", "piano clip c2 exists", pianoClip != nullptr);
    if (pianoClip) {
        CHECK_EQ("FR-7 migration", "piano clip startTick = min event abs tick", pianoClip->value("startTick", -1), 960);
        CHECK_EQ("FR-7 migration", "piano clip lengthTicks = max end - start", pianoClip->value("lengthTicks", -1), 960);
        CHECK_EQ("FR-7 migration", "note absolute start: 960 + 0 = 960",
                 (*pianoClip)["notes"][0].value("startTick", -1), 0);
        CHECK_EQ("FR-7 migration", "second note absolute start: 960 + 480 = 1440",
                 (*pianoClip)["notes"][1].value("startTick", -1), 480);
        CHECK_EQ("FR-7 migration", "control relative tick 0", (*pianoClip)["controlEvents"][0].value("tick", -1), 0);
        CHECK_EQ("FR-7 migration", "control relative tick 240", (*pianoClip)["controlEvents"][1].value("tick", -1), 240);
    }
    // ID order: t1 c2 n3 n4 e5 e6 t7 c8 n9 -> nextId 10.
    CHECK_EQ("FR-7 migration", "track 1 id", parsed["tracks"][0].value("id", ""), std::string("t1"));
    CHECK_EQ("FR-7 migration", "track 2 id", parsed["tracks"][1].value("id", ""), std::string("t7"));
    CHECK_EQ("FR-7 migration", "piano notes ids", parsed["tracks"][0]["clips"][0]["notes"][0].value("id", ""), std::string("n3"));
    CHECK_EQ("FR-7 migration", "piano second note id", parsed["tracks"][0]["clips"][0]["notes"][1].value("id", ""), std::string("n4"));
    CHECK_EQ("FR-7 migration", "piano controls ids", parsed["tracks"][0]["clips"][0]["controlEvents"][0].value("id", ""), std::string("e5"));
    CHECK_EQ("FR-7 migration", "bass clip id", parsed["tracks"][1]["clips"][0].value("id", ""), std::string("c8"));
    CHECK_EQ("FR-7 migration", "bass note id", parsed["tracks"][1]["clips"][0]["notes"][0].value("id", ""), std::string("n9"));
    // Default fields on every track.
    for (const auto& track : parsed["tracks"]) {
        CHECK_EQ("FR-7 migration", "default gain 1.0", track.value("gain", -1.0), 1.0);
        CHECK_EQ("FR-7 migration", "default pan 0.0", track.value("pan", -99.0), 0.0);
        CHECK_EQ("FR-7 migration", "default mute false", track.value("mute", true), false);
        CHECK_EQ("FR-7 migration", "default solo false", track.value("solo", true), false);
        CHECK_EQ("FR-7 migration", "default route master", track.value("route", ""), std::string("master"));
        CHECK_EQ("FR-7 migration", "default instrument id", track["instrument"].value("id", ""), std::string("builtin.synth"));
        CHECK_EQ("FR-7 migration", "default instrument preset", track["instrument"].value("preset", ""), std::string("default"));
        CHECK_EQ("FR-7 migration", "default channel 0", track.value("channel", -1), 0);
        CHECK_EQ("FR-7 migration", "default automation empty", track["automation"].size(), 0U);
    }

    // show / notes / controls on a v1 file also migrate and print the notice.
    const RunResult showRun = runCli({"show", inJson.string()});
    CHECK_EQ("FR-7 migration", "show v1 exit 0", showRun.exitCode, 0);
    CHECK_EQ("FR-7 migration", "show v1 summary", showRun.out,
             std::string("ppq=960 tracks=2 clips=2 notes=3 controlEvents=2\n"));
    CHECK_TRUE("FR-7 migration", "show v1 prints migration notice",
               showRun.err.find("migrated project from version 1 to version 5") != std::string::npos);

    const RunResult notesRun = runCli({"notes", inJson.string(), "c2"});
    CHECK_EQ("FR-7 migration", "notes v1 exit 0", notesRun.exitCode, 0);
    CHECK_TRUE("FR-7 migration", "notes v1 prints migration notice",
               notesRun.err.find("migrated project from version 1 to version 5") != std::string::npos);
    CHECK_EQ("FR-7 migration", "notes v1 uses migrated relative ticks and ids", notesRun.out,
             std::string("[{\"id\":\"n3\",\"pitch\":60,\"velocity\":100,\"channel\":0,\"startTick\":0,\"durationTicks\":480},"
                         "{\"id\":\"n4\",\"pitch\":62,\"velocity\":90,\"channel\":1,\"startTick\":480,\"durationTicks\":480}]\n"));

    const RunResult controlsRun = runCli({"controls", inJson.string(), "c2"});
    CHECK_EQ("FR-7 migration", "controls v1 exit 0", controlsRun.exitCode, 0);
    CHECK_TRUE("FR-7 migration", "controls v1 prints migration notice",
               controlsRun.err.find("migrated project from version 1 to version 5") != std::string::npos);
    CHECK_EQ("FR-7 migration", "controls v1 uses migrated events", controlsRun.out,
             std::string("[{\"id\":\"e5\",\"tick\":0,\"type\":\"program_change\",\"channel\":2,\"program\":5},"
                         "{\"id\":\"e6\",\"tick\":240,\"type\":\"control_change\",\"channel\":2,\"number\":7,\"value\":100}]\n"));

    // v1 -> migrate -> export -> import: v2 JSON text stable.
    const fs::path mid1 = gTmpDir / "mig_v1.mid";
    const fs::path backJson = gTmpDir / "mig_back.json";
    fs::remove(mid1);
    fs::remove(backJson);
    const RunResult exp = runCli({"json2midi", outJson.string(), mid1.string()});
    CHECK_EQ("FR-7 migration", "migrated v2 export exit 0", exp.exitCode, 0);
    CHECK_EQ("FR-7 migration", "export of migrated v2 has no migration notice", exp.err, std::string());
    const RunResult imp = runCli({"midi2json", mid1.string(), backJson.string()});
    CHECK_EQ("FR-7 migration", "re-import of migrated export exit 0", imp.exitCode, 0);
    CHECK_EQ("FR-7 migration", "v1->migrate->export->import v2 text stable",
             fs::exists(backJson) ? readTextFile(backJson) : std::string("<missing>"), migrated);

    // Direct json2midi on v1 also migrates (notice on stderr) and gives same MIDI as migrated export.
    const fs::path midDirect = gTmpDir / "mig_direct.mid";
    fs::remove(midDirect);
    const RunResult direct = runCli({"json2midi", inJson.string(), midDirect.string()});
    CHECK_EQ("FR-7 migration", "json2midi v1 exit 0", direct.exitCode, 0);
    CHECK_TRUE("FR-7 migration", "json2midi v1 prints migration notice",
               direct.err.find("migrated project from version 1 to version 5") != std::string::npos);
    CHECK_EQ("FR-7 migration", "json2midi on v1 produces same bytes as migrated export",
             fs::exists(midDirect) ? readTextFile(midDirect) : std::string("<missing>"),
             fs::exists(mid1) ? readTextFile(mid1) : std::string("<missing>"));
    CHECK_EQ("FR-7 migration", "json2midi v1 stdout counts", direct.out,
             std::string("tracks=2 notes=3 controlEvents=2\nsaved: ") + midDirect.string() + "\n");
}

void testV1MigrationEdgeCases() {
    // Zero-span content: lengthTicks 0 -> 1. Each track gets exactly one clip; IDs assigned
    // in track order (t, c, canonical n, canonical e). Track with only control events is allowed.
    const std::string v1Zero =
        "{\"format\":\"daw.project\",\"version\":1,\"ppq\":960,"
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],"
        "\"tracks\":["
        "{\"name\":\"One\",\"notes\":[{\"pitch\":60,\"velocity\":100,\"channel\":0,\"startTick\":100,\"durationTicks\":0}],\"controlEvents\":[]},"
        "{\"name\":\"Two\",\"notes\":[],\"controlEvents\":[{\"tick\":200,\"type\":\"program_change\",\"channel\":0,\"program\":1},{\"tick\":600,\"type\":\"channel_pressure\",\"channel\":0,\"value\":5}]},"
        "{\"name\":\"Three\",\"notes\":[{\"pitch\":36,\"velocity\":90,\"channel\":2,\"startTick\":0,\"durationTicks\":960}],\"controlEvents\":[]}"
        "]}";
    const fs::path inJson = gTmpDir / "mig_zero.json";
    const fs::path outJson = gTmpDir / "mig_zero_out.json";
    fs::remove(outJson);
    writeTextFile(inJson, v1Zero);
    const RunResult run = runEdit("mig_zero", inJson, json::array(), outJson);
    CHECK_EQ("FR-7 migration", "zero-span migration exit 0", run.exitCode, 0);
    CHECK_EQ("FR-7 migration", "zero-span summary", run.out,
             std::string("tracks=3 notes=2 controlEvents=2 created=\n"));
    const json parsed = fs::exists(outJson) ? parseJsonOrNull(readTextFile(outJson)) : json();
    if (!parsed.is_object()) {
        CHECK_TRUE("FR-7 migration", "zero-span migration output parses", false);
        return;
    }
    CHECK_EQ("FR-7 migration", "zero-span nextId = max sequence + 1", parsed.value("nextId", -1), 11);
    // One: t1 c2 n3 (zero span length 1)
    CHECK_EQ("FR-7 migration", "zero-span ids t1", parsed["tracks"][0].value("id", ""), std::string("t1"));
    CHECK_EQ("FR-7 migration", "zero-span ids c2", parsed["tracks"][0]["clips"][0].value("id", ""), std::string("c2"));
    CHECK_EQ("FR-7 migration", "zero-span length 0 -> 1", parsed["tracks"][0]["clips"][0].value("lengthTicks", -1), 1);
    CHECK_EQ("FR-7 migration", "zero-span note relative start 0", parsed["tracks"][0]["clips"][0]["notes"][0].value("startTick", -1), 0);
    // Two: t4 c5 e6 e7 (no notes)
    CHECK_EQ("FR-7 migration", "control-only track id t4", parsed["tracks"][1].value("id", ""), std::string("t4"));
    CHECK_EQ("FR-7 migration", "control-only clip c5", parsed["tracks"][1]["clips"][0].value("id", ""), std::string("c5"));
    CHECK_EQ("FR-7 migration", "control-only clip start 200", parsed["tracks"][1]["clips"][0].value("startTick", -1), 200);
    CHECK_EQ("FR-7 migration", "control-only clip length 401", parsed["tracks"][1]["clips"][0].value("lengthTicks", -1), 401);
    CHECK_EQ("FR-7 migration", "control-only event ids", parsed["tracks"][1]["clips"][0]["controlEvents"][0].value("id", ""), std::string("e6"));
    CHECK_EQ("FR-7 migration", "control-only second event id", parsed["tracks"][1]["clips"][0]["controlEvents"][1].value("id", ""), std::string("e7"));
    // Three: t8 c9 n10 -> nextId 11.
    CHECK_EQ("FR-7 migration", "third track id t8", parsed["tracks"][2].value("id", ""), std::string("t8"));
    CHECK_EQ("FR-7 migration", "third clip id c9", parsed["tracks"][2]["clips"][0].value("id", ""), std::string("c9"));
    CHECK_EQ("FR-7 migration", "third note id n10", parsed["tracks"][2]["clips"][0]["notes"][0].value("id", ""), std::string("n10"));
    
    // Migration keeps timestamps capped at 0x0FFFFFFF - startTick; longest allowed content survives export/import.
    const std::string v1Span =
        "{\"format\":\"daw.project\",\"version\":1,\"ppq\":960,"
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],"
        "\"tracks\":[{\"name\":\"Long\",\"notes\":[{\"pitch\":60,\"velocity\":100,\"channel\":0,\"startTick\":0,\"durationTicks\":268435455}],\"controlEvents\":[]}]}";
    const fs::path spanIn = gTmpDir / "mig_span.json";
    const fs::path spanOut = gTmpDir / "mig_span_out.json";
    fs::remove(spanOut);
    writeTextFile(spanIn, v1Span);
    const RunResult spanRun = runEdit("mig_span", spanIn, json::array(), spanOut);
    CHECK_EQ("FR-7 migration", "max-span migration exit 0", spanRun.exitCode, 0);
    const json span = fs::exists(spanOut) ? parseJsonOrNull(readTextFile(spanOut)) : json();
    if (span.is_object()) {
        CHECK_EQ("FR-7 migration", "max-span start 0", span["tracks"][0]["clips"][0].value("startTick", -1), 0);
        CHECK_EQ("FR-7 migration", "max-span length capped at 0x0FFFFFFF", span["tracks"][0]["clips"][0].value("lengthTicks", -1), 0x0FFFFFFF);
    } else {
        CHECK_TRUE("FR-7 migration", "max-span output parses", false);
    }

    // 'migratedFromV1' must not leak into JSON, and unknown v1 fields are ignored.
    const std::string v1Unknown =
        "{\"format\":\"daw.project\",\"version\":1,\"ppq\":960,"
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],"
        "\"tracks\":[{\"id\":\"t99\",\"name\":\"T\",\"future\":true,\"notes\":[{\"pitch\":60,\"velocity\":100,\"channel\":0,\"startTick\":0,\"durationTicks\":10,\"x\":1}],\"controlEvents\":[]}]}";
    const fs::path unkIn = gTmpDir / "mig_unknown.json";
    const fs::path unkOut = gTmpDir / "mig_unknown_out.json";
    fs::remove(unkOut);
    writeTextFile(unkIn, v1Unknown);
    const RunResult unkRun = runEdit("mig_unknown", unkIn, json::array(), unkOut);
    CHECK_EQ("FR-7 migration", "v1 unknown fields accepted", unkRun.exitCode, 0);
    const json unk = fs::exists(unkOut) ? parseJsonOrNull(readTextFile(unkOut)) : json();
    if (unk.is_object()) {
        CHECK_EQ("FR-7 migration", "v1 id field ignored and re-assigned", unk["tracks"][0].value("id", ""), std::string("t1"));
        CHECK_EQ("FR-7 migration", "unknown fields dropped from output",
                 unk["tracks"][0].contains("future") || unk["tracks"][0]["clips"][0]["notes"][0].contains("x"), false);
        CHECK_EQ("FR-7 migration", "migratedFromV1 not emitted", unk.contains("migratedFromV1"), false);
    }

    // v1 without keySignatures: allowed, migrated to empty keySignatures.
    const std::string v1NoKey =
        "{\"format\":\"daw.project\",\"version\":1,\"ppq\":960,"
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],"
        "\"tracks\":[{\"name\":\"T\",\"notes\":[{\"pitch\":60,\"velocity\":100,\"channel\":0,\"startTick\":0,\"durationTicks\":10}],\"controlEvents\":[]}]}";
    const fs::path nkIn = gTmpDir / "mig_nokey.json";
    const fs::path nkOut = gTmpDir / "mig_nokey_out.json";
    fs::remove(nkOut);
    writeTextFile(nkIn, v1NoKey);
    const RunResult nkRun = runEdit("mig_nokey", nkIn, json::array(), nkOut);
    CHECK_EQ("FR-7 migration", "v1 without keySignatures exit 0", nkRun.exitCode, 0);
    const json nk = fs::exists(nkOut) ? parseJsonOrNull(readTextFile(nkOut)) : json();
    if (nk.is_object()) {
        CHECK_EQ("FR-7 migration", "migrated keySignatures empty array", nk["keySignatures"].size(), 0U);
    }
}

// Base v2 project used by validation and edit tests (already in canonical form).
const std::string kBaseV2 =
    "{\n"
    "  \"format\": \"daw.project\",\n"
    "  \"version\": 5,\n"
    "  \"ppq\": 960,\n"
    "  \"nextId\": 10,\n"
    "  \"tempoMap\": [\n"
    "    { \"tick\": 0, \"microsecondsPerQuarter\": 500000 },\n"
    "    { \"tick\": 960, \"microsecondsPerQuarter\": 400000 }\n"
    "  ],\n"
    "  \"timeSignatures\": [\n"
    "    { \"tick\": 0, \"numerator\": 4, \"denominator\": 4 }\n"
    "  ],\n"
    "  \"keySignatures\": [\n"
    "    { \"tick\": 0, \"sharpsFlats\": 0, \"minor\": false }\n"
    "  ],\n"
    "  \"markers\": [\n"
    "  ],\n"
    "  \"audioSources\": [\n"
    "  ],\n"
    "  \"tracks\": [\n"
    "    {\n"
    "      \"id\": \"t1\",\n"
    "      \"name\": \"Piano\",\n"
    "      \"channel\": 0,\n"
    "      \"gain\": 1.0,\n"
    "      \"pan\": 0.0,\n"
    "      \"mute\": false,\n"
    "      \"solo\": false,\n"
    "      \"route\": \"master\",\n"
    "      \"instrument\": { \"id\": \"builtin.synth\", \"preset\": \"default\" },\n"
    "      \"effects\": [],\n"
    "      \"clips\": [\n"
    "        {\n"
    "          \"id\": \"c2\",\n"
    "          \"startTick\": 100,\n"
    "          \"lengthTicks\": 1000,\n"
    "          \"notes\": [\n"
    "            { \"id\": \"n3\", \"pitch\": 60, \"velocity\": 100, \"channel\": 0, \"startTick\": 0, \"durationTicks\": 480 },\n"
    "            { \"id\": \"n4\", \"pitch\": 64, \"velocity\": 90, \"channel\": 1, \"startTick\": 480, \"durationTicks\": 200 }\n"
    "          ],\n"
    "          \"controlEvents\": [\n"
    "            { \"id\": \"e5\", \"tick\": 0, \"type\": \"control_change\", \"channel\": 0, \"number\": 7, \"value\": 100 },\n"
    "            { \"id\": \"e6\", \"tick\": 100, \"type\": \"program_change\", \"channel\": 0, \"program\": 3 }\n"
    "          ],\n"
    "          \"kind\": \"midi\",\n"
    "          \"sourceId\": \"\",\n"
    "          \"sourceOffsetTicks\": 0,\n"
    "          \"gain\": 1.0,\n"
    "          \"fadeInTicks\": 0,\n"
    "          \"fadeOutTicks\": 0,\n"
    "          \"loopEnabled\": false,\n"
    "          \"loopTicks\": 0\n"
    "        }\n"
    "      ],\n"
    "      \"automation\": []\n"
    "    },\n"
    "    {\n"
    "      \"id\": \"t7\",\n"
    "      \"name\": \"Bass\",\n"
    "      \"channel\": 2,\n"
    "      \"gain\": 1.0,\n"
    "      \"pan\": 0.0,\n"
    "      \"mute\": false,\n"
    "      \"solo\": false,\n"
    "      \"route\": \"master\",\n"
    "      \"instrument\": { \"id\": \"builtin.synth\", \"preset\": \"default\" },\n"
    "      \"effects\": [],\n"
    "      \"clips\": [\n"
    "        {\n"
    "          \"id\": \"c8\",\n"
    "          \"startTick\": 0,\n"
    "          \"lengthTicks\": 500,\n"
    "          \"notes\": [\n"
    "            { \"id\": \"n9\", \"pitch\": 36, \"velocity\": 80, \"channel\": 2, \"startTick\": 0, \"durationTicks\": 500 }\n"
    "          ],\n"
    "          \"controlEvents\": [],\n"
    "          \"kind\": \"midi\",\n"
    "          \"sourceId\": \"\",\n"
    "          \"sourceOffsetTicks\": 0,\n"
    "          \"gain\": 1.0,\n"
    "          \"fadeInTicks\": 0,\n"
    "          \"fadeOutTicks\": 0,\n"
    "          \"loopEnabled\": false,\n"
    "          \"loopTicks\": 0\n"
    "        }\n"
    "      ],\n"
    "      \"automation\": []\n"
    "    }\n"
    "  ]\n"
    "}\n";

void testV1JsonValidationErrors() {
    // version 1 files are still accepted (migrated) but still validated under the v1 rules.
    const std::string prefix =
        "{\"format\":\"daw.project\",\"version\":1,\"ppq\":960,"
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],\"tracks\":";
    struct Case {
        const char* name;
        std::string json;
    };
    const std::vector<Case> cases = {
        {"invalid json", "{ not json"},
        {"root not object", "[]"},
        {"wrong format",
         "{\"format\":\"other\",\"version\":1,\"ppq\":960,"
         "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
         "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],\"tracks\":[]}"},
        {"unsupported version 6",
         "{\"format\":\"daw.project\",\"version\":6,\"ppq\":960,"
         "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
         "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],\"tracks\":[]}"},
        {"unsupported version 0",
         "{\"format\":\"daw.project\",\"version\":0,\"ppq\":960,"
         "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
         "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],\"tracks\":[]}"},
        {"version non-integer",
         "{\"format\":\"daw.project\",\"version\":\"2\",\"ppq\":960,"
         "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
         "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],\"tracks\":[]}"},
        {"missing version",
         "{\"format\":\"daw.project\",\"ppq\":960,"
         "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
         "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],\"tracks\":[]}"},
        {"missing format",
         "{\"version\":1,\"ppq\":960,"
         "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
         "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],\"tracks\":[]}"},
        {"wrong ppq",
         "{\"format\":\"daw.project\",\"version\":1,\"ppq\":480,"
         "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
         "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],\"tracks\":[]}"},
        {"missing ppq",
         "{\"format\":\"daw.project\",\"version\":1,"
         "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
         "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],\"tracks\":[]}"},
        {"empty tempoMap",
         "{\"format\":\"daw.project\",\"version\":1,\"ppq\":960,"
         "\"tempoMap\":[],"
         "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],\"tracks\":[]}"},
        {"missing tempoMap",
         "{\"format\":\"daw.project\",\"version\":1,\"ppq\":960,"
         "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],\"tracks\":[]}"},
        {"empty timeSignatures",
         "{\"format\":\"daw.project\",\"version\":1,\"ppq\":960,"
         "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
         "\"timeSignatures\":[],\"tracks\":[]}"},
        {"unsorted tempoMap",
         "{\"format\":\"daw.project\",\"version\":1,\"ppq\":960,"
         "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000},"
         "{\"tick\":200,\"microsecondsPerQuarter\":400000},"
         "{\"tick\":100,\"microsecondsPerQuarter\":300000}],"
         "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],\"tracks\":[]}"},
        {"duplicate tempo ticks",
         "{\"format\":\"daw.project\",\"version\":1,\"ppq\":960,"
         "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000},"
         "{\"tick\":0,\"microsecondsPerQuarter\":400000}],"
         "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],\"tracks\":[]}"},
        {"unsorted timeSignatures",
         "{\"format\":\"daw.project\",\"version\":1,\"ppq\":960,"
         "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
         "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4},"
         "{\"tick\":300,\"numerator\":3,\"denominator\":4},"
         "{\"tick\":100,\"numerator\":2,\"denominator\":4}],\"tracks\":[]}"},
        {"tempo first tick not 0",
         "{\"format\":\"daw.project\",\"version\":1,\"ppq\":960,"
         "\"tempoMap\":[{\"tick\":10,\"microsecondsPerQuarter\":500000}],"
         "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],\"tracks\":[]}"},
        {"timeSignature first tick not 0",
         "{\"format\":\"daw.project\",\"version\":1,\"ppq\":960,"
         "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
         "\"timeSignatures\":[{\"tick\":5,\"numerator\":4,\"denominator\":4}],\"tracks\":[]}"},
        {"tempo microseconds 0",
         "{\"format\":\"daw.project\",\"version\":1,\"ppq\":960,"
         "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":0}],"
         "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],\"tracks\":[]}"},
        {"tempo microseconds > 0xFFFFFF",
         "{\"format\":\"daw.project\",\"version\":1,\"ppq\":960,"
         "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":16777216}],"
         "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],\"tracks\":[]}"},
        {"numerator 0",
         "{\"format\":\"daw.project\",\"version\":1,\"ppq\":960,"
         "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
         "\"timeSignatures\":[{\"tick\":0,\"numerator\":0,\"denominator\":4}],\"tracks\":[]}"},
        {"numerator 256",
         "{\"format\":\"daw.project\",\"version\":1,\"ppq\":960,"
         "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
         "\"timeSignatures\":[{\"tick\":0,\"numerator\":256,\"denominator\":4}],\"tracks\":[]}"},
        {"denominator not power of two",
         "{\"format\":\"daw.project\",\"version\":1,\"ppq\":960,"
         "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
         "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":3}],\"tracks\":[]}"},
        {"denominator 65536 too large",
         "{\"format\":\"daw.project\",\"version\":1,\"ppq\":960,"
         "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
         "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":65536}],\"tracks\":[]}"},
        {"key sharpsFlats 8",
         "{\"format\":\"daw.project\",\"version\":1,\"ppq\":960,"
         "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
         "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],"
         "\"keySignatures\":[{\"tick\":0,\"sharpsFlats\":8,\"minor\":false}],\"tracks\":[]}"},
        {"key sharpsFlats -8",
         "{\"format\":\"daw.project\",\"version\":1,\"ppq\":960,"
         "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
         "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],"
         "\"keySignatures\":[{\"tick\":0,\"sharpsFlats\":-8,\"minor\":false}],\"tracks\":[]}"},
        {"note pitch 128",
         prefix + "[{\"name\":\"T\",\"notes\":[{\"pitch\":128,\"velocity\":100,\"channel\":0,"
                  "\"startTick\":0,\"durationTicks\":10}],\"controlEvents\":[]}]}"},
        {"note pitch -1",
         prefix + "[{\"name\":\"T\",\"notes\":[{\"pitch\":-1,\"velocity\":100,\"channel\":0,"
                  "\"startTick\":0,\"durationTicks\":10}],\"controlEvents\":[]}]}"},
        {"note velocity 0",
         prefix + "[{\"name\":\"T\",\"notes\":[{\"pitch\":60,\"velocity\":0,\"channel\":0,"
                  "\"startTick\":0,\"durationTicks\":10}],\"controlEvents\":[]}]}"},
        {"note velocity 128",
         prefix + "[{\"name\":\"T\",\"notes\":[{\"pitch\":60,\"velocity\":128,\"channel\":0,"
                  "\"startTick\":0,\"durationTicks\":10}],\"controlEvents\":[]}]}"},
        {"note channel 16",
         prefix + "[{\"name\":\"T\",\"notes\":[{\"pitch\":60,\"velocity\":100,\"channel\":16,"
                  "\"startTick\":0,\"durationTicks\":10}],\"controlEvents\":[]}]}"},
        {"note negative startTick",
         prefix + "[{\"name\":\"T\",\"notes\":[{\"pitch\":60,\"velocity\":100,\"channel\":0,"
                  "\"startTick\":-1,\"durationTicks\":10}],\"controlEvents\":[]}]}"},
        {"note negative durationTicks",
         prefix + "[{\"name\":\"T\",\"notes\":[{\"pitch\":60,\"velocity\":100,\"channel\":0,"
                  "\"startTick\":0,\"durationTicks\":-1}],\"controlEvents\":[]}]}"},
        {"note end tick exceeds 0x0FFFFFFF",
         prefix + "[{\"name\":\"T\",\"notes\":[{\"pitch\":60,\"velocity\":100,\"channel\":0,"
                  "\"startTick\":268435455,\"durationTicks\":1}],\"controlEvents\":[]}]}"},
        {"note start tick exceeds 0x0FFFFFFF",
         prefix + "[{\"name\":\"T\",\"notes\":[{\"pitch\":60,\"velocity\":100,\"channel\":0,"
                  "\"startTick\":268435456,\"durationTicks\":0}],\"controlEvents\":[]}]}"},
        {"note missing velocity",
         prefix + "[{\"name\":\"T\",\"notes\":[{\"pitch\":60,\"channel\":0,"
                  "\"startTick\":0,\"durationTicks\":10}],\"controlEvents\":[]}]}"},
        {"unknown control type",
         prefix + "[{\"name\":\"T\",\"notes\":[],\"controlEvents\":[{\"tick\":0,\"type\":\"bogus\","
                  "\"channel\":0,\"number\":7,\"value\":100}]}]}"},
        {"CC number 128",
         prefix + "[{\"name\":\"T\",\"notes\":[],\"controlEvents\":[{\"tick\":0,\"type\":\"control_change\","
                  "\"channel\":0,\"number\":128,\"value\":100}]}]}"},
        {"CC value 128",
         prefix + "[{\"name\":\"T\",\"notes\":[],\"controlEvents\":[{\"tick\":0,\"type\":\"control_change\","
                  "\"channel\":0,\"number\":7,\"value\":128}]}]}"},
        {"program 128",
         prefix + "[{\"name\":\"T\",\"notes\":[],\"controlEvents\":[{\"tick\":0,\"type\":\"program_change\","
                  "\"channel\":0,\"program\":128}]}]}"},
        {"program missing",
         prefix + "[{\"name\":\"T\",\"notes\":[],\"controlEvents\":[{\"tick\":0,\"type\":\"program_change\","
                  "\"channel\":0}]}]}"},
        {"pitch_bend 16384",
         prefix + "[{\"name\":\"T\",\"notes\":[],\"controlEvents\":[{\"tick\":0,\"type\":\"pitch_bend\","
                  "\"channel\":0,\"value\":16384}]}]}"},
        {"poly_pressure missing value",
         prefix + "[{\"name\":\"T\",\"notes\":[],\"controlEvents\":[{\"tick\":0,\"type\":\"poly_pressure\","
                  "\"channel\":0,\"number\":60}]}]}"},
        {"channel_pressure missing value",
         prefix + "[{\"name\":\"T\",\"notes\":[],\"controlEvents\":[{\"tick\":0,\"type\":\"channel_pressure\","
                  "\"channel\":0}]}]}"},
        {"control channel 16",
         prefix + "[{\"name\":\"T\",\"notes\":[],\"controlEvents\":[{\"tick\":0,\"type\":\"channel_pressure\","
                  "\"channel\":16,\"value\":10}]}]}"},
        {"control tick negative",
         prefix + "[{\"name\":\"T\",\"notes\":[],\"controlEvents\":[{\"tick\":-1,\"type\":\"channel_pressure\","
                  "\"channel\":0,\"value\":10}]}]}"},
        {"control tick exceeds 0x0FFFFFFF",
         prefix + "[{\"name\":\"T\",\"notes\":[],\"controlEvents\":[{\"tick\":268435456,\"type\":\"channel_pressure\","
                  "\"channel\":0,\"value\":10}]}]}"},
        {"empty track",
         prefix + "[{\"name\":\"T\",\"notes\":[],\"controlEvents\":[]}]}"},
        {"empty track name",
         prefix + "[{\"name\":\"\",\"notes\":[{\"pitch\":60,\"velocity\":100,\"channel\":0,"
                  "\"startTick\":0,\"durationTicks\":10}],\"controlEvents\":[]}]}"},
        {"missing tracks",
         "{\"format\":\"daw.project\",\"version\":1,\"ppq\":960,"
         "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
         "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}]}"},
        {"chord symbol key top level format",
         "{\"format\":\"other\",\"version\":1,\"ppq\":960,"
         "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
         "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],\"tracks\":[]}"},
    };

    for (const auto& c : cases) {
        const fs::path inJson = gTmpDir / "invalid_v1.json";
        const fs::path out = gTmpDir / "invalid_v1_out.mid";
        fs::remove(out);
        writeTextFile(inJson, c.json);
        const RunResult run = runCli({"json2midi", inJson.string(), out.string()});
        const std::string group = "FR-7 invalid v1 JSON";
        CHECK_TRUE(group, std::string(c.name) + ": returns non-zero", run.exitCode != 0);
        CHECK_TRUE(group, std::string(c.name) + ": leaves no output file", !fs::exists(out));
        CHECK_TRUE(group, std::string(c.name) + ": prints error to stderr",
                   run.err.rfind("error:", 0) == 0);
    }
}

void testV2JsonValidationErrors() {
    using Mutator = void (*)(json&);
    struct Case {
        const char* name;
        Mutator mutate;
    };
    const std::vector<Case> invalid = {
        {"unknown version 6", [](json& o) { o["version"] = 6; }},
        {"version non-integer", [](json& o) { o["version"] = "2"; }},
        {"missing version", [](json& o) { o.erase("version"); }},
        {"wrong format", [](json& o) { o["format"] = "other"; }},
        {"missing format", [](json& o) { o.erase("format"); }},
        {"wrong ppq", [](json& o) { o["ppq"] = 480; }},
        {"missing ppq", [](json& o) { o.erase("ppq"); }},
        {"missing nextId", [](json& o) { o.erase("nextId"); }},
        {"nextId 0", [](json& o) { o["nextId"] = 0; }},
        {"nextId float", [](json& o) { o["nextId"] = 10.5; }},
        {"nextId string", [](json& o) { o["nextId"] = "10"; }},
        {"nextId bool", [](json& o) { o["nextId"] = true; }},
        {"nextId too small (9)", [](json& o) { o["nextId"] = 9; }},
        {"nextId too big", [](json& o) { o["nextId"] = 4294967296LL; }},
        {"clips unsorted by startTick", [](json& o) {
             o["tracks"][0]["clips"].push_back({{"id", "c10"}, {"startTick", 50}, {"lengthTicks", 1},
                                                {"notes", json::array()}, {"controlEvents", json::array()}});
             o["nextId"] = 11;
         }},
        {"clips same startTick wrong id order", [](json& o) {
             o["tracks"][0]["clips"].push_back({{"id", "c10"}, {"startTick", 100}, {"lengthTicks", 1},
                                                {"notes", json::array()}, {"controlEvents", json::array()}});
             o["nextId"] = 11;
         }},
        {"v2 track with v1-shaped notes/controlEvents", [](json& o) {
             o["tracks"][0].erase("clips");
             o["tracks"][0]["notes"] = json::array();
             o["tracks"][0]["controlEvents"] = json::array();
         }},
        {"track missing clips", [](json& o) { o["tracks"][0].erase("clips"); }},
        {"track missing id", [](json& o) { o["tracks"][0].erase("id"); }},
        {"track missing name", [](json& o) { o["tracks"][0].erase("name"); }},
        {"track missing channel", [](json& o) { o["tracks"][0].erase("channel"); }},
        {"track missing gain", [](json& o) { o["tracks"][0].erase("gain"); }},
        {"track missing pan", [](json& o) { o["tracks"][0].erase("pan"); }},
        {"track missing mute", [](json& o) { o["tracks"][0].erase("mute"); }},
        {"track missing solo", [](json& o) { o["tracks"][0].erase("solo"); }},
        {"track missing route", [](json& o) { o["tracks"][0].erase("route"); }},
        {"track missing instrument", [](json& o) { o["tracks"][0].erase("instrument"); }},
        {"track missing automation", [](json& o) { o["tracks"][0].erase("automation"); }},
        {"track name empty", [](json& o) { o["tracks"][0]["name"] = ""; }},
        {"track id non-string", [](json& o) { o["tracks"][0]["id"] = 5; }},
        {"track channel 16", [](json& o) { o["tracks"][0]["channel"] = 16; }},
        {"track channel float", [](json& o) { o["tracks"][0]["channel"] = 1.5; }},
        {"track gain string", [](json& o) { o["tracks"][0]["gain"] = "1"; }},
        {"track gain bool", [](json& o) { o["tracks"][0]["gain"] = false; }},
        {"track pan 1.01", [](json& o) { o["tracks"][0]["pan"] = 1.01; }},
        {"track pan bool", [](json& o) { o["tracks"][0]["pan"] = true; }},
        {"track mute non-bool", [](json& o) { o["tracks"][0]["mute"] = 1; }},
        {"track solo non-bool", [](json& o) { o["tracks"][0]["solo"] = 0; }},
        {"track route not master", [](json& o) { o["tracks"][0]["route"] = "bus"; }},
        {"instrument id empty", [](json& o) { o["tracks"][0]["instrument"]["id"] = ""; }},
        {"instrument preset empty", [](json& o) { o["tracks"][0]["instrument"]["preset"] = ""; }},
        {"instrument missing preset", [](json& o) { o["tracks"][0]["instrument"].erase("preset"); }},
        {"clip missing id", [](json& o) { o["tracks"][0]["clips"][0].erase("id"); }},
        {"clip missing startTick", [](json& o) { o["tracks"][0]["clips"][0].erase("startTick"); }},
        {"clip missing lengthTicks", [](json& o) { o["tracks"][0]["clips"][0].erase("lengthTicks"); }},
        {"clip missing notes", [](json& o) { o["tracks"][0]["clips"][0].erase("notes"); }},
        {"clip missing controlEvents", [](json& o) { o["tracks"][0]["clips"][0].erase("controlEvents"); }},
        {"clip negative lengthTicks", [](json& o) { o["tracks"][0]["clips"][0]["lengthTicks"] = -1; }},
        {"clip float lengthTicks", [](json& o) { o["tracks"][0]["clips"][0]["lengthTicks"] = 100.5; }},
        {"clip start+length exceeds max", [](json& o) {
             o["tracks"][0]["clips"][0]["startTick"] = 268435455;
             o["tracks"][0]["clips"][0]["lengthTicks"] = 1;
         }},
        {"clip startTick exceeds max", [](json& o) {
             o["tracks"][0]["clips"][0]["startTick"] = 268435456;
             o["tracks"][0]["clips"][0]["lengthTicks"] = 0;
         }},
        {"note missing id", [](json& o) { o["tracks"][0]["clips"][0]["notes"][0].erase("id"); }},
        {"note id non-string", [](json& o) { o["tracks"][0]["clips"][0]["notes"][0]["id"] = 3; }},
        {"note missing pitch", [](json& o) { o["tracks"][0]["clips"][0]["notes"][0].erase("pitch"); }},
        {"note missing velocity", [](json& o) { o["tracks"][0]["clips"][0]["notes"][0].erase("velocity"); }},
        {"note missing channel", [](json& o) { o["tracks"][0]["clips"][0]["notes"][0].erase("channel"); }},
        {"note missing startTick", [](json& o) { o["tracks"][0]["clips"][0]["notes"][0].erase("startTick"); }},
        {"note missing durationTicks", [](json& o) { o["tracks"][0]["clips"][0]["notes"][0].erase("durationTicks"); }},
        {"note pitch 128", [](json& o) { o["tracks"][0]["clips"][0]["notes"][0]["pitch"] = 128; }},
        {"note pitch -1", [](json& o) { o["tracks"][0]["clips"][0]["notes"][0]["pitch"] = -1; }},
        {"note pitch float", [](json& o) { o["tracks"][0]["clips"][0]["notes"][0]["pitch"] = 60.5; }},
        {"note velocity 0", [](json& o) { o["tracks"][0]["clips"][0]["notes"][0]["velocity"] = 0; }},
        {"note velocity 128", [](json& o) { o["tracks"][0]["clips"][0]["notes"][0]["velocity"] = 128; }},
        {"note channel 16", [](json& o) { o["tracks"][0]["clips"][0]["notes"][0]["channel"] = 16; }},
        {"note negative startTick", [](json& o) { o["tracks"][0]["clips"][0]["notes"][0]["startTick"] = -1; }},
        {"note float startTick", [](json& o) { o["tracks"][0]["clips"][0]["notes"][0]["startTick"] = 0.5; }},
        {"note negative durationTicks", [](json& o) { o["tracks"][0]["clips"][0]["notes"][0]["durationTicks"] = -1; }},
        {"note float durationTicks", [](json& o) { o["tracks"][0]["clips"][0]["notes"][0]["durationTicks"] = 1.5; }},
        {"note abs start+duration exceeds max", [](json& o) {
             o["tracks"][0]["clips"][0]["notes"][0]["startTick"] = 268435455;
         }},
        {"note abs start+duration within max but clip starts at 100 invalid", [](json& o) {
             o["tracks"][0]["clips"][0]["notes"][0]["startTick"] = 268435355;
             o["tracks"][0]["clips"][0]["notes"][0]["durationTicks"] = 0;
         }},
        {"control missing id", [](json& o) { o["tracks"][0]["clips"][0]["controlEvents"][0].erase("id"); }},
        {"control missing tick", [](json& o) { o["tracks"][0]["clips"][0]["controlEvents"][0].erase("tick"); }},
        {"control missing type", [](json& o) { o["tracks"][0]["clips"][0]["controlEvents"][0].erase("type"); }},
        {"control missing channel", [](json& o) { o["tracks"][0]["clips"][0]["controlEvents"][0].erase("channel"); }},
        {"control missing number", [](json& o) { o["tracks"][0]["clips"][0]["controlEvents"][0].erase("number"); }},
        {"control missing value", [](json& o) { o["tracks"][0]["clips"][0]["controlEvents"][0].erase("value"); }},
        {"control type non-string", [](json& o) { o["tracks"][0]["clips"][0]["controlEvents"][0]["type"] = 5; }},
        {"control unknown type", [](json& o) { o["tracks"][0]["clips"][0]["controlEvents"][0]["type"] = "bogus"; }},
        {"control CC number 128", [](json& o) { o["tracks"][0]["clips"][0]["controlEvents"][0]["number"] = 128; }},
        {"control CC value 128", [](json& o) { o["tracks"][0]["clips"][0]["controlEvents"][0]["value"] = 128; }},
        {"control program 128", [](json& o) { o["tracks"][0]["clips"][0]["controlEvents"][1]["program"] = 128; }},
        {"control program missing", [](json& o) { o["tracks"][0]["clips"][0]["controlEvents"][1].erase("program"); }},
        {"control channel 16", [](json& o) { o["tracks"][0]["clips"][0]["controlEvents"][0]["channel"] = 16; }},
        {"control tick negative", [](json& o) { o["tracks"][0]["clips"][0]["controlEvents"][0]["tick"] = -1; }},
        {"control abs tick exceeds max", [](json& o) { o["tracks"][0]["clips"][0]["controlEvents"][0]["tick"] = 268435455; }},
        {"automation parameter invalid", [](json& o) {
             o["tracks"][0]["automation"] = {{{"id", "a10"}, {"parameter", "vol"}, {"points", json::array()}}};
             o["nextId"] = 11;
         }},
        {"automation unsorted lanes", [](json& o) {
             o["tracks"][0]["automation"] = {{{"id", "a10"}, {"parameter", "pan"}, {"points", json::array()}},
                                              {{"id", "a11"}, {"parameter", "gain"}, {"points", json::array()}}};
             o["nextId"] = 12;
         }},
        {"automation lane missing id", [](json& o) {
             o["tracks"][0]["automation"] = {{{"parameter", "gain"}, {"points", json::array()}}};
             o["nextId"] = 11;
         }},
        {"automation lane missing parameter", [](json& o) {
             o["tracks"][0]["automation"] = {{{"id", "a10"}, {"points", json::array()}}};
             o["nextId"] = 11;
         }},
        {"automation lane missing points", [](json& o) {
             o["tracks"][0]["automation"] = {{{"id", "a10"}, {"parameter", "gain"}}};
             o["nextId"] = 11;
         }},
        {"automation point missing tick", [](json& o) {
             o["tracks"][0]["automation"] = {{{"id", "a10"}, {"parameter", "gain"}, {"points", {{{"value", 0.5}}}}}};
             o["nextId"] = 11;
         }},
        {"automation point missing value", [](json& o) {
             o["tracks"][0]["automation"] = {{{"id", "a10"}, {"parameter", "gain"}, {"points", {{{"tick", 0}}}}}};
             o["nextId"] = 11;
         }},
        {"automation point tick negative", [](json& o) {
             o["tracks"][0]["automation"] = {{{"id", "a10"}, {"parameter", "gain"}, {"points", {{{"tick", -1}, {"value", 0.5}}}}}};
             o["nextId"] = 11;
         }},
        {"automation point tick exceeds max", [](json& o) {
             o["tracks"][0]["automation"] = {{{"id", "a10"}, {"parameter", "gain"}, {"points", {{{"tick", 268435456}, {"value", 0.5}}}}}};
             o["nextId"] = 11;
         }},
        {"automation point value string", [](json& o) {
             o["tracks"][0]["automation"] = {{{"id", "a10"}, {"parameter", "gain"}, {"points", {{{"tick", 0}, {"value", "x"}}}}}};
             o["nextId"] = 11;
         }},
        {"automation points descending", [](json& o) {
             o["tracks"][0]["automation"] = {{{"id", "a10"}, {"parameter", "gain"}, {"points", {{{"tick", 5}, {"value", 1.0}}, {{"tick", 1}, {"value", 2.0}}}}}};
             o["nextId"] = 11;
         }},
        {"automation points duplicate tick", [](json& o) {
             o["tracks"][0]["automation"] = {{{"id", "a10"}, {"parameter", "gain"}, {"points", {{{"tick", 5}, {"value", 1.0}}, {{"tick", 5}, {"value", 2.0}}}}}};
             o["nextId"] = 11;
         }},
        {"notes unsorted", [](json& o) { std::swap(o["tracks"][0]["clips"][0]["notes"][0], o["tracks"][0]["clips"][0]["notes"][1]); }},
        {"controlEvents unsorted", [](json& o) { std::swap(o["tracks"][0]["clips"][0]["controlEvents"][0], o["tracks"][0]["clips"][0]["controlEvents"][1]); }},
        {"duplicate sequence across types (n2)", [](json& o) { o["tracks"][0]["clips"][0]["notes"][0]["id"] = "n2"; }},
        {"duplicate track id", [](json& o) { o["tracks"][1]["id"] = "t1"; }},
        {"wrong prefix (analog note id e3)", [](json& o) { o["tracks"][0]["clips"][0]["notes"][0]["id"] = "e3"; }},
        {"analog id t0", [](json& o) { o["tracks"][0]["id"] = "t0"; }},
        {"analog id t01", [](json& o) { o["tracks"][0]["id"] = "t01"; }},
        {"analog id T1", [](json& o) { o["tracks"][0]["id"] = "T1"; }},
        {"analog id t-1", [](json& o) { o["tracks"][0]["id"] = "t-1"; }},
        {"analog id t", [](json& o) { o["tracks"][0]["id"] = "t"; }},
        {"empty tempoMap", [](json& o) { o["tempoMap"] = json::array(); }},
        {"missing tempoMap", [](json& o) { o.erase("tempoMap"); }},
        {"tempo first tick not 0", [](json& o) { o["tempoMap"] = {{{"tick", 960}, {"microsecondsPerQuarter", 400000}}}; }},
        {"tempo tick negative", [](json& o) { o["tempoMap"] = {{{"tick", -1}, {"microsecondsPerQuarter", 500000}}}; }},
        {"tempo unsorted", [](json& o) {
             o["tempoMap"] = {{{"tick", 0}, {"microsecondsPerQuarter", 500000}},
                              {{"tick", 960}, {"microsecondsPerQuarter", 400000}},
                              {{"tick", 500}, {"microsecondsPerQuarter", 300000}}};
         }},
        {"tempo duplicate ticks", [](json& o) {
             o["tempoMap"] = {{{"tick", 0}, {"microsecondsPerQuarter", 500000}},
                              {{"tick", 960}, {"microsecondsPerQuarter", 400000}},
                              {{"tick", 960}, {"microsecondsPerQuarter", 300000}}};
         }},
        {"tempo microseconds 0", [](json& o) { o["tempoMap"] = {{{"tick", 0}, {"microsecondsPerQuarter", 0}}}; }},
        {"tempo float tick", [](json& o) { o["tempoMap"] = {{{"tick", 0.5}, {"microsecondsPerQuarter", 500000}}}; }},
        {"empty timeSignatures", [](json& o) { o["timeSignatures"] = json::array(); }},
        {"missing timeSignatures", [](json& o) { o.erase("timeSignatures"); }},
        {"time signature first tick not 0", [](json& o) { o["timeSignatures"] = {{{"tick", 5}, {"numerator", 4}, {"denominator", 4}}}; }},
        {"time signature unsorted", [](json& o) {
             o["timeSignatures"] = {{{"tick", 0}, {"numerator", 4}, {"denominator", 4}},
                                    {{"tick", 960}, {"numerator", 3}, {"denominator", 4}},
                                    {{"tick", 500}, {"numerator", 2}, {"denominator", 4}}};
         }},
        {"time signature duplicate ticks", [](json& o) {
             o["timeSignatures"] = {{{"tick", 0}, {"numerator", 4}, {"denominator", 4}},
                                    {{"tick", 0}, {"numerator", 3}, {"denominator", 4}}};
         }},
        {"time signature numerator 0", [](json& o) { o["timeSignatures"] = {{{"tick", 0}, {"numerator", 0}, {"denominator", 4}}}; }},
        {"time signature numerator 256", [](json& o) { o["timeSignatures"] = {{{"tick", 0}, {"numerator", 256}, {"denominator", 4}}}; }},
        {"time signature denominator 3", [](json& o) { o["timeSignatures"] = {{{"tick", 0}, {"numerator", 4}, {"denominator", 3}}}; }},
        {"time signature denominator 65536", [](json& o) { o["timeSignatures"] = {{{"tick", 0}, {"numerator", 4}, {"denominator", 65536}}}; }},
        {"key signature sharpsFlats 8", [](json& o) { o["keySignatures"] = {{{"tick", 0}, {"sharpsFlats", 8}, {"minor", false}}}; }},
        {"key signature sharpsFlats -8", [](json& o) { o["keySignatures"] = {{{"tick", 0}, {"sharpsFlats", -8}, {"minor", false}}}; }},
        {"key signature unsorted", [](json& o) {
             o["keySignatures"] = {{{"tick", 10}, {"sharpsFlats", 0}, {"minor", false}},
                                   {{"tick", 0}, {"sharpsFlats", 0}, {"minor", false}}};
         }},
        {"key signature minor non-bool", [](json& o) { o["keySignatures"] = {{{"tick", 0}, {"sharpsFlats", 0}, {"minor", 0}}}; }},
        {"key signature missing minor", [](json& o) { o["keySignatures"] = {{{"tick", 0}, {"sharpsFlats", 0}}}; }},
        {"missing tracks", [](json& o) { o.erase("tracks"); }},
        {"root not object", [](json& o) { o = json::array(); }},
    };

    for (const auto& c : invalid) {
        json obj = parseJsonOrNull(kBaseV2);
        c.mutate(obj);
        const fs::path inJson = gTmpDir / "invalid_v2.json";
        const fs::path outMid = gTmpDir / "invalid_v2.mid";
        fs::remove(outMid);
        writeTextFile(inJson, obj.dump());
        const RunResult showRun = runCli({"show", inJson.string()});
        const std::string group = "FR-7 invalid v2 JSON";
        CHECK_TRUE(group, std::string(c.name) + ": show returns non-zero", showRun.exitCode != 0);
        CHECK_TRUE(group, std::string(c.name) + ": show error on stderr",
                   showRun.err.rfind("error:", 0) == 0);
        const RunResult midiRun = runCli({"json2midi", inJson.string(), outMid.string()});
        CHECK_TRUE(group, std::string(c.name) + ": json2midi returns non-zero", midiRun.exitCode != 0);
        CHECK_TRUE(group, std::string(c.name) + ": json2midi leaves no output", !fs::exists(outMid));
    }

    // Invalid raw text still rejected.
    {
        const fs::path inJson = gTmpDir / "invalid_v2_text.json";
        writeTextFile(inJson, "{ not json");
        const RunResult run = runCli({"show", inJson.string()});
        CHECK_TRUE("FR-7 invalid v2 JSON", "invalid JSON text returns non-zero", run.exitCode != 0);
        CHECK_TRUE("FR-7 invalid v2 JSON", "invalid JSON text error on stderr", run.err.rfind("error:", 0) == 0);
    }

    // Valid variants accepted: keySignatures optional, unknown fields ignored, empty clips/tracks ok,
    // nextId at max bound, global ID numbers up to uint32 max, clip same tick ordered by id string.
    struct ValidCase {
        const char* name;
        Mutator mutate;
    };
    const std::vector<ValidCase> valid = {
        {"keySignatures omitted", [](json& o) { o.erase("keySignatures"); }},
        {"unknown fields ignored", [](json& o) {
             o["extra"] = 1;
             o["tracks"][0]["future"] = true;
             o["tracks"][0]["clips"][0]["notes"][0]["x"] = 1;
             o["tracks"][0]["clips"][0]["controlEvents"][0]["y"] = 2;
         }},
        {"clips empty allowed", [](json& o) { o["tracks"][0]["clips"] = json::array(); }},
        {"tracks empty allowed", [](json& o) {
             o["tracks"] = json::array();
             o["nextId"] = 1;
         }},
        {"nextId at max bound", [](json& o) { o["nextId"] = 4294967295LL; }},
        {"large id sequence allowed", [](json& o) {
             o["tracks"][0]["id"] = "t4294967294";
             o["nextId"] = 4294967295LL;
         }},
        {"same tick clips ordered by id string (c10 before c2)", [](json& o) {
             o["tracks"][0]["clips"].insert(
                 o["tracks"][0]["clips"].begin(),
                 json{{"id", "c10"}, {"startTick", 100}, {"lengthTicks", 1},
                      {"notes", json::array()}, {"controlEvents", json::array()}});
             o["nextId"] = 11;
         }},
        {"automation lanes sorted by parameter", [](json& o) {
             o["tracks"][0]["automation"] = {
                 {{"id", "a10"}, {"parameter", "gain"}, {"points", {{{"tick", 0}, {"value", 0.5}}}}},
                 {{"id", "a11"}, {"parameter", "pan"}, {"points", json::array()}}};
             o["nextId"] = 12;
         }},
    };
    for (const auto& c : valid) {
        json obj = parseJsonOrNull(kBaseV2);
        c.mutate(obj);
        const fs::path inJson = gTmpDir / "valid_v2.json";
        writeTextFile(inJson, obj.dump());
        const RunResult run = runCli({"show", inJson.string()});
        CHECK_EQ("FR-7 valid v2 JSON", std::string(c.name) + ": show exit 0", run.exitCode, 0);
        CHECK_EQ("FR-7 valid v2 JSON", std::string(c.name) + ": no stderr", run.err, std::string());
    }
}

// ---------- v0.2.0 CLI query commands: show / notes / controls ----------

void testCliShowSummary() {
    const fs::path projectPath = gTmpDir / "show_canon.json";
    writeTextFile(projectPath, kCanonicalV2);

    const RunResult run = runCli({"show", projectPath.string()});
    CHECK_EQ("FR-5 show", "show exit 0", run.exitCode, 0);
    CHECK_EQ("FR-5 show", "show prints exact summary line", run.out,
             std::string("ppq=960 tracks=2 clips=2 notes=4 controlEvents=5\n"));
    CHECK_EQ("FR-5 show", "show v2 project has no stderr", run.err, std::string());

    const fs::path basePath = gTmpDir / "show_base.json";
    writeTextFile(basePath, kBaseV2);
    const RunResult baseRun = runCli({"show", basePath.string()});
    CHECK_EQ("FR-5 show", "show base exit 0", baseRun.exitCode, 0);
    CHECK_EQ("FR-5 show", "show base exact line", baseRun.out,
             std::string("ppq=960 tracks=2 clips=2 notes=3 controlEvents=2\n"));

    const fs::path emptyPath = gTmpDir / "show_empty.json";
    writeTextFile(emptyPath, kEmptyV2);
    const RunResult emptyRun = runCli({"show", emptyPath.string()});
    CHECK_EQ("FR-5 show", "show empty exit 0", emptyRun.exitCode, 0);
    CHECK_EQ("FR-5 show", "show empty exact line", emptyRun.out,
             std::string("ppq=960 tracks=0 clips=0 notes=0 controlEvents=0\n"));

    const fs::path missing = gTmpDir / "show_missing.json";
    fs::remove(missing);
    const RunResult missingRun = runCli({"show", missing.string()});
    CHECK_TRUE("FR-5 show", "show missing file non-zero", missingRun.exitCode != 0);
    CHECK_TRUE("FR-5 show", "show missing file error prefix",
               missingRun.err.rfind("error:", 0) == 0);
    CHECK_EQ("FR-5 show", "show missing file no stdout", missingRun.out, std::string());

    const fs::path bad = gTmpDir / "show_bad.json";
    writeTextFile(bad, "{not json");
    const RunResult badRun = runCli({"show", bad.string()});
    CHECK_TRUE("FR-5 show", "show invalid JSON non-zero", badRun.exitCode != 0);
    CHECK_TRUE("FR-5 show", "show invalid JSON error prefix",
               badRun.err.rfind("error:", 0) == 0);
    CHECK_EQ("FR-5 show", "show invalid JSON no stdout", badRun.out, std::string());
}

void testCliNotesOutput() {
    const fs::path projectPath = gTmpDir / "query_canon.json";
    writeTextFile(projectPath, kCanonicalV2);

    const RunResult run = runCli({"notes", projectPath.string(), "c2"});
    CHECK_EQ("FR-5 notes", "notes exit 0", run.exitCode, 0);
    CHECK_EQ("FR-5 notes", "notes stderr empty for v2", run.err, std::string());
    CHECK_EQ("FR-5 notes", "notes c2 exact compact JSON",
             run.out,
             std::string("[{\"id\":\"n3\",\"pitch\":60,\"velocity\":100,\"channel\":0,\"startTick\":0,\"durationTicks\":960},"
                         "{\"id\":\"n4\",\"pitch\":62,\"velocity\":90,\"channel\":1,\"startTick\":960,\"durationTicks\":480},"
                         "{\"id\":\"n5\",\"pitch\":64,\"velocity\":80,\"channel\":2,\"startTick\":960,\"durationTicks\":0}]\n"));

    const RunResult runBass = runCli({"notes", projectPath.string(), "c12"});
    CHECK_EQ("FR-5 notes", "notes c12 exit 0", runBass.exitCode, 0);
    CHECK_EQ("FR-5 notes", "notes c12 exact compact JSON", runBass.out,
             std::string("[{\"id\":\"n13\",\"pitch\":36,\"velocity\":90,\"channel\":2,\"startTick\":0,\"durationTicks\":960}]\n"));

    // Element key order is fixed: id, pitch, velocity, channel, startTick, durationTicks.
    std::vector<std::string> firstNoteKeys;
    try {
        const ojson parsed = ojson::parse(run.out);
        for (auto it = parsed.at(0).begin(); it != parsed.at(0).end(); ++it) firstNoteKeys.push_back(it.key());
    } catch (...) {
    }
    CHECK_EQ("FR-5 notes", "notes element key order", firstNoteKeys,
             (std::vector<std::string>{"id", "pitch", "velocity", "channel", "startTick", "durationTicks"}));

    // Clip with no notes: empty JSON array, exit 0.
    const fs::path emptyClipProj = gTmpDir / "query_empty_clip.json";
    json withEmptyClip = parseJsonOrNull(kCanonicalV2);
    withEmptyClip["tracks"][1]["clips"].push_back(
        {{"id", "c14"}, {"startTick", 1000}, {"lengthTicks", 10}, {"notes", json::array()}, {"controlEvents", json::array()}});
    withEmptyClip["nextId"] = 15;
    writeTextFile(emptyClipProj, withEmptyClip.dump());
    const RunResult notesEmpty = runCli({"notes", emptyClipProj.string(), "c14"});
    CHECK_EQ("FR-5 notes", "notes on empty clip exit 0", notesEmpty.exitCode, 0);
    CHECK_EQ("FR-5 notes", "notes on empty clip prints []", notesEmpty.out, std::string("[]\n"));
    const RunResult controlsEmpty = runCli({"controls", emptyClipProj.string(), "c14"});
    CHECK_EQ("FR-5 controls", "controls on empty clip exit 0", controlsEmpty.exitCode, 0);
    CHECK_EQ("FR-5 controls", "controls on empty clip prints []", controlsEmpty.out, std::string("[]\n"));

    // Unknown clip id: exact message, exit non-zero, nothing on stdout.
    const RunResult unknown = runCli({"notes", projectPath.string(), "c999"});
    CHECK_TRUE("FR-5 notes", "notes unknown clip non-zero", unknown.exitCode != 0);
    CHECK_EQ("FR-5 notes", "notes unknown clip exact stderr", unknown.err,
             std::string("error: clip 'c999' does not exist\n"));
    CHECK_EQ("FR-5 notes", "notes unknown clip no stdout", unknown.out, std::string());
}

void testCliControlsOutput() {
    const fs::path projectPath = gTmpDir / "query_controls.json";
    writeTextFile(projectPath, kCanonicalV2);

    const RunResult run = runCli({"controls", projectPath.string(), "c2"});
    CHECK_EQ("FR-5 controls", "controls exit 0", run.exitCode, 0);
    CHECK_EQ("FR-5 controls", "controls stderr empty for v2", run.err, std::string());
    CHECK_EQ("FR-5 controls", "controls c2 exact compact JSON", run.out,
             std::string("[{\"id\":\"e6\",\"tick\":0,\"type\":\"program_change\",\"channel\":2,\"program\":5},"
                         "{\"id\":\"e7\",\"tick\":480,\"type\":\"control_change\",\"channel\":2,\"number\":7,\"value\":100},"
                         "{\"id\":\"e8\",\"tick\":720,\"type\":\"pitch_bend\",\"channel\":2,\"value\":8192},"
                         "{\"id\":\"e9\",\"tick\":840,\"type\":\"poly_pressure\",\"channel\":2,\"number\":60,\"value\":40},"
                         "{\"id\":\"e10\",\"tick\":900,\"type\":\"channel_pressure\",\"channel\":2,\"value\":50}]\n"));

    const RunResult empty = runCli({"controls", projectPath.string(), "c12"});
    CHECK_EQ("FR-5 controls", "controls empty clip exit 0", empty.exitCode, 0);
    CHECK_EQ("FR-5 controls", "controls empty clip output", empty.out, std::string("[]\n"));

    const RunResult unknown = runCli({"controls", projectPath.string(), "c999"});
    CHECK_TRUE("FR-5 controls", "controls unknown clip non-zero", unknown.exitCode != 0);
    CHECK_EQ("FR-5 controls", "controls unknown clip exact stderr", unknown.err,
             std::string("error: clip 'c999' does not exist\n"));
    CHECK_EQ("FR-5 controls", "controls unknown clip no stdout", unknown.out, std::string());

    // Per-type key order in control event JSON.
    const std::string text = readTextFile(projectPath);
    CHECK_EQ("FR-5 controls", "program_change keys", objectKeys(text, "tracks/0/clips/0/controlEvents/0"),
             (std::vector<std::string>{"id", "tick", "type", "channel", "program"}));
    CHECK_EQ("FR-5 controls", "control_change keys", objectKeys(text, "tracks/0/clips/0/controlEvents/1"),
             (std::vector<std::string>{"id", "tick", "type", "channel", "number", "value"}));
    CHECK_EQ("FR-5 controls", "pitch_bend keys", objectKeys(text, "tracks/0/clips/0/controlEvents/2"),
             (std::vector<std::string>{"id", "tick", "type", "channel", "value"}));
    CHECK_EQ("FR-5 controls", "poly_pressure keys", objectKeys(text, "tracks/0/clips/0/controlEvents/3"),
             (std::vector<std::string>{"id", "tick", "type", "channel", "number", "value"}));
    CHECK_EQ("FR-5 controls", "channel_pressure keys", objectKeys(text, "tracks/0/clips/0/controlEvents/4"),
             (std::vector<std::string>{"id", "tick", "type", "channel", "value"}));
}

// ---------- v0.2.0 CLI edit ----------

void testCliEditEmptyBatchAndSummary() {
    const fs::path basePath = gTmpDir / "edit_base.json";
    const fs::path outPath = gTmpDir / "edit_base_out.json";
    fs::remove(outPath);
    writeTextFile(basePath, kBaseV2);

    const json cmds = listOf(cmd("set_track_name", json{{"trackId", "t1"}, {"name", "Keys"}}));
    const RunResult run = runEdit("edit_simple", basePath, cmds, outPath);
    CHECK_EQ("FR-5 edit", "edit exit 0", run.exitCode, 0);
    CHECK_EQ("FR-5 edit", "edit stdout summary line", run.out,
             std::string("tracks=2 notes=3 controlEvents=2 created=\n"));
    CHECK_EQ("FR-5 edit", "edit v2 project has no stderr", run.err, std::string());
    CHECK_TRUE("FR-5 edit", "edit writes output file", fs::exists(outPath));
    if (!fs::exists(outPath)) return;
    const json out = parseJsonOrNull(readTextFile(outPath));
    CHECK_EQ("FR-5 edit", "output track renamed", out["tracks"][0].value("name", ""), std::string("Keys"));
    CHECK_EQ("FR-5 edit", "output version 5", out.value("version", -1), 5);
    CHECK_EQ("FR-5 edit", "nextId unchanged when no created ids", out.value("nextId", -1), 10);
    const RunResult showRun = runCli({"show", outPath.string()});
    CHECK_EQ("FR-5 show", "show edited output", showRun.out,
             std::string("ppq=960 tracks=2 clips=2 notes=3 controlEvents=2\n"));
    const RunResult notesRun = runCli({"notes", outPath.string(), "c2"});
    CHECK_EQ("FR-5 notes", "notes edited output", notesRun.out,
             std::string("[{\"id\":\"n3\",\"pitch\":60,\"velocity\":100,\"channel\":0,\"startTick\":0,\"durationTicks\":480},"
                         "{\"id\":\"n4\",\"pitch\":64,\"velocity\":90,\"channel\":1,\"startTick\":480,\"durationTicks\":200}]\n"));
    const RunResult controlsRun = runCli({"controls", outPath.string(), "c2"});
    CHECK_EQ("FR-5 controls", "controls edited output", controlsRun.out,
             std::string("[{\"id\":\"e5\",\"tick\":0,\"type\":\"control_change\",\"channel\":0,\"number\":7,\"value\":100},"
                         "{\"id\":\"e6\",\"tick\":100,\"type\":\"program_change\",\"channel\":0,\"program\":3}]\n"));

    // Empty batch is a valid no-op transaction; output text equals canonical input.
    const fs::path outEmpty = gTmpDir / "edit_empty_out.json";
    fs::remove(outEmpty);
    const RunResult runEmpty = runEdit("edit_empty", basePath, json::array(), outEmpty);
    CHECK_EQ("FR-5 edit", "empty batch exit 0", runEmpty.exitCode, 0);
    CHECK_EQ("FR-5 edit", "empty batch summary", runEmpty.out,
             std::string("tracks=2 notes=3 controlEvents=2 created=\n"));
    CHECK_EQ("FR-5 edit", "empty batch output equals canonical input",
             fs::exists(outEmpty) ? readTextFile(outEmpty) : std::string("<missing>"), kBaseV2);
}

void testCliEditAllCommandsBatch() {
    // One batch exercising all 31 ops of FR-3 in a dependency-valid order.
    const fs::path basePath = gTmpDir / "all31_base.json";
    const fs::path outPath = gTmpDir / "all31_out.json";
    fs::remove(outPath);
    writeTextFile(basePath, kBaseV2);
    const json instrumentPad = json{{"id", "builtin.synth"}, {"preset", "pad"}};
    const json instrumentLead = json{{"id", "builtin.synth"}, {"preset", "lead"}};
    const json points = listOf(json{{"tick", 0}, {"value", 0.25}}, json{{"tick", 960}, {"value", 1.0}});
    const json cmds = listOf(
        cmd("add_track", json{{"name", "Lead"}, {"channel", 3}, {"gain", 0.5}, {"pan", -0.25}, {"instrument", instrumentPad}}),
        cmd("set_track_name", json{{"trackId", "t10"}, {"name", "Lead2"}}),
        cmd("set_track_channel", json{{"trackId", "t10"}, {"channel", 4}}),
        cmd("set_track_instrument", json{{"trackId", "t10"}, {"instrument", instrumentLead}}),
        cmd("set_track_gain", json{{"trackId", "t10"}, {"value", 0.75}}),
        cmd("set_track_pan", json{{"trackId", "t10"}, {"value", 0.5}}),
        cmd("set_track_mute", json{{"trackId", "t10"}, {"value", true}}),
        cmd("set_track_solo", json{{"trackId", "t10"}, {"value", true}}),
        cmd("add_clip", json{{"trackId", "t10"}, {"startTick", 480}, {"lengthTicks", 1920}}),
        cmd("add_notes", json{{"clipId", "c11"}, {"notes", listOf(noteObj(60, 100, 0, 480), noteObj(64, 90, 480, 240, 5))}}),
        cmd("add_control_events", json{{"clipId", "c11"}, {"events", listOf(
            json{{"tick", 10}, {"type", "control_change"}, {"channel", 3}, {"number", 7}, {"value", 90}},
            json{{"tick", 20}, {"type", "pitch_bend"}, {"channel", 3}, {"value", 8192}})}}),
        cmd("set_control_event", json{{"clipId", "c11"}, {"eventId", "e14"}, {"value", 80}}),
        cmd("remove_control_events", json{{"clipId", "c11"}, {"eventIds", json::array({"e15"})}}),
        cmd("remove_notes", json{{"clipId", "c11"}, {"noteIds", json::array({"n12"})}}),
        cmd("move_notes", json{{"clipId", "c11"}, {"noteIds", json::array({"n13"})}, {"deltaTicks", 10}}),
        cmd("set_note_velocity", json{{"clipId", "c11"}, {"noteIds", json::array({"n13"})}, {"value", 120}}),
        cmd("set_note_duration", json{{"clipId", "c11"}, {"noteIds", json::array({"n13"})}, {"durationTicks", 240}}),
        cmd("move_clip", json{{"clipId", "c11"}, {"startTick", 960}}),
        cmd("resize_clip", json{{"clipId", "c11"}, {"lengthTicks", 1000}}),
        cmd("set_tempo", json{{"tick", 0}, {"microsecondsPerQuarter", 480000}}),
        cmd("remove_tempo", json{{"tick", 960}}),
        cmd("set_time_signature", json{{"tick", 960}, {"numerator", 3}, {"denominator", 4}}),
        cmd("remove_time_signature", json{{"tick", 960}}),
        cmd("set_key_signature", json{{"tick", 0}, {"sharpsFlats", 2}, {"minor", false}}),
        cmd("remove_key_signature", json{{"tick", 0}}),
        cmd("add_automation_points", json{{"trackId", "t10"}, {"parameter", "gain"}, {"points", points}}),
        cmd("set_automation_point", json{{"trackId", "t10"}, {"parameter", "gain"}, {"tick", 500}, {"value", 0.5}}),
        cmd("remove_automation_points", json{{"trackId", "t10"}, {"parameter", "gain"}, {"ticks", json::array({0})}}),
        cmd("remove_automation_lane", json{{"trackId", "t10"}, {"parameter", "gain"}}),
        cmd("remove_clip", json{{"clipId", "c8"}}),
        cmd("remove_track", json{{"trackId", "t7"}}));
    CHECK_EQ("FR-3 commands", "batch covers all 31 ops", cmds.size(), 31U);
    const RunResult run = runEdit("all31", basePath, cmds, outPath);
    CHECK_EQ("FR-3 commands", "all-31 batch exit 0", run.exitCode, 0);
    CHECK_EQ("FR-3 commands", "all-31 batch stderr empty", run.err, std::string());
    CHECK_EQ("FR-3 commands", "all-31 batch summary includes created ids", run.out,
             std::string("tracks=2 notes=3 controlEvents=3 created=t10,c11,n12,n13,e14,e15,a16\n"));
    if (!fs::exists(outPath)) {
        CHECK_TRUE("FR-3 commands", "all-31 output exists", false);
        return;
    }
    const json out = parseJsonOrNull(readTextFile(outPath));
    CHECK_EQ("FR-3 commands", "nextId after batch", out.value("nextId", -1), 17);
    CHECK_EQ("FR-3 commands", "two tracks remain", out["tracks"].size(), 2U);
    if (out["tracks"].size() != 2U) return;
    CHECK_EQ("FR-3 commands", "t1 preserved", out["tracks"][0].value("id", ""), std::string("t1"));
    CHECK_EQ("FR-3 commands", "t10 appended after t1", out["tracks"][1].value("id", ""), std::string("t10"));

    const json& t10 = out["tracks"][1];
    CHECK_EQ("FR-3 commands", "t10 name", t10.value("name", ""), std::string("Lead2"));
    CHECK_EQ("FR-3 commands", "t10 channel", t10.value("channel", -1), 4);
    CHECK_EQ("FR-3 commands", "t10 gain", t10.value("gain", -1.0), 0.75);
    CHECK_EQ("FR-3 commands", "t10 pan", t10.value("pan", -99.0), 0.5);
    CHECK_EQ("FR-3 commands", "t10 mute", t10.value("mute", false), true);
    CHECK_EQ("FR-3 commands", "t10 solo", t10.value("solo", false), true);
    CHECK_EQ("FR-3 commands", "t10 instrument id", t10["instrument"].value("id", ""), std::string("builtin.synth"));
    CHECK_EQ("FR-3 commands", "t10 instrument preset", t10["instrument"].value("preset", ""), std::string("lead"));
    CHECK_EQ("FR-3 commands", "t10 automation removed", t10["automation"].size(), 0U);
    CHECK_EQ("FR-3 commands", "t10 one clip", t10["clips"].size(), 1U);
    if (t10["clips"].size() == 1U) {
        const json& clip = t10["clips"][0];
        CHECK_EQ("FR-3 commands", "clip id c11", clip.value("id", ""), std::string("c11"));
        CHECK_EQ("FR-3 commands", "clip moved to 960", clip.value("startTick", -1), 960);
        CHECK_EQ("FR-3 commands", "clip resized to 1000", clip.value("lengthTicks", -1), 1000);
        CHECK_EQ("FR-3 commands", "one note remains after removal", clip["notes"].size(), 1U);
        if (clip["notes"].size() == 1U) {
            const json& note = clip["notes"][0];
            CHECK_EQ("FR-3 commands", "note id n13", note.value("id", ""), std::string("n13"));
            CHECK_EQ("FR-3 commands", "note moved by +10 relative", note.value("startTick", -1), 490);
            CHECK_EQ("FR-3 commands", "note velocity set 120", note.value("velocity", -1), 120);
            CHECK_EQ("FR-3 commands", "note duration set 240", note.value("durationTicks", -1), 240);
            CHECK_EQ("FR-3 commands", "note keeps explicit channel 5", note.value("channel", -1), 5);
        }
        CHECK_EQ("FR-3 commands", "one control remains", clip["controlEvents"].size(), 1U);
        if (clip["controlEvents"].size() == 1U) {
            const json& ce = clip["controlEvents"][0];
            CHECK_EQ("FR-3 commands", "control id e14", ce.value("id", ""), std::string("e14"));
            CHECK_EQ("FR-3 commands", "control value updated", ce.value("value", -1), 80);
            CHECK_EQ("FR-3 commands", "control number kept", ce.value("number", -1), 7);
        }
    }
    CHECK_EQ("FR-3 commands", "tempoMap only tick 0", out["tempoMap"].size(), 1U);
    if (out["tempoMap"].size() == 1U) {
        CHECK_EQ("FR-3 commands", "tempo tick 0 upserted", out["tempoMap"][0].value("microsecondsPerQuarter", -1), 480000);
    }
    CHECK_EQ("FR-3 commands", "timeSignatures only tick 0", out["timeSignatures"].size(), 1U);
    if (out["timeSignatures"].size() == 1U) {
        CHECK_EQ("FR-3 commands", "time signature unchanged", out["timeSignatures"][0].value("numerator", -1), 4);
    }
    CHECK_EQ("FR-3 commands", "keySignatures emptied", out["keySignatures"].size(), 0U);

    const RunResult showRun = runCli({"show", outPath.string()});
    CHECK_EQ("FR-5 show", "show after all-31 batch", showRun.out,
             std::string("ppq=960 tracks=2 clips=2 notes=3 controlEvents=3\n"));
    const RunResult notesRun = runCli({"notes", outPath.string(), "c11"});
    CHECK_EQ("FR-5 notes", "notes c11 after batch", notesRun.out,
             std::string("[{\"id\":\"n13\",\"pitch\":64,\"velocity\":120,\"channel\":5,\"startTick\":490,\"durationTicks\":240}]\n"));
    const RunResult controlsRun = runCli({"controls", outPath.string(), "c11"});
    CHECK_EQ("FR-5 controls", "controls c11 after batch", controlsRun.out,
             std::string("[{\"id\":\"e14\",\"tick\":10,\"type\":\"control_change\",\"channel\":3,\"number\":7,\"value\":80}]\n"));

    const fs::path out2 = gTmpDir / "all31_out2.json";
    fs::remove(out2);
    const RunResult run2 = runEdit("all31_again", outPath, json::array(), out2);
    CHECK_EQ("FR-3 commands", "re-edit of all-31 output exit 0", run2.exitCode, 0);
    CHECK_EQ("FR-3 commands", "all-31 output canonical/idempotent",
             fs::exists(out2) ? readTextFile(out2) : std::string("<missing>"), readTextFile(outPath));
}

void testCliEditCommandSemantics() {
    const fs::path basePath = gTmpDir / "sem_base.json";
    writeTextFile(basePath, kBaseV2);

    auto editWith = [&](const std::string& name, const json& cmds) -> json {
        const fs::path outPath = gTmpDir / (name + ".out.json");
        fs::remove(outPath);
        const RunResult run = runEdit(name, basePath, cmds, outPath);
        CHECK_EQ("FR-3 semantics", name + ": exit 0", run.exitCode, 0);
        return fs::exists(outPath) ? parseJsonOrNull(readTextFile(outPath)) : json();
    };

    // add_track defaults.
    {
        const json out = editWith("add_track_defaults", listOf(cmd("add_track", json{{"name", "Plain"}})));
        if (out.is_object() && out["tracks"].size() == 3U) {
            const json& t = out["tracks"][2];
            CHECK_EQ("FR-3 semantics", "add_track id t10", t.value("id", ""), std::string("t10"));
            CHECK_EQ("FR-3 semantics", "add_track channel default 0", t.value("channel", -1), 0);
            CHECK_EQ("FR-3 semantics", "add_track gain default 1.0", t.value("gain", -1.0), 1.0);
            CHECK_EQ("FR-3 semantics", "add_track pan default 0.0", t.value("pan", -99.0), 0.0);
            CHECK_EQ("FR-3 semantics", "add_track mute default false", t.value("mute", true), false);
            CHECK_EQ("FR-3 semantics", "add_track solo default false", t.value("solo", true), false);
            CHECK_EQ("FR-3 semantics", "add_track route default", t.value("route", ""), std::string("master"));
            CHECK_EQ("FR-3 semantics", "add_track instrument id default", t["instrument"].value("id", ""), std::string("builtin.synth"));
            CHECK_EQ("FR-3 semantics", "add_track instrument preset default", t["instrument"].value("preset", ""), std::string("default"));
            CHECK_EQ("FR-3 semantics", "add_track clips empty", t["clips"].size(), 0U);
            CHECK_EQ("FR-3 semantics", "add_track automation empty", t["automation"].size(), 0U);
            CHECK_EQ("FR-3 semantics", "add_track nextId", out.value("nextId", -1), 11);
        } else {
            CHECK_TRUE("FR-3 semantics", "add_track_defaults has 3 tracks", false);
        }
    }
    // add_track explicit options.
    {
        const json args = json{{"name", "Lead"}, {"channel", 3}, {"gain", 0.5}, {"pan", -0.25},
                               {"mute", true}, {"solo", true},
                               {"instrument", json{{"id", "x.sampler"}, {"preset", "piano"}}}};
        const json out = editWith("add_track_explicit", listOf(cmd("add_track", args)));
        if (out.is_object() && out["tracks"].size() == 3U) {
            const json& t = out["tracks"][2];
            CHECK_EQ("FR-3 semantics", "add_track explicit name", t.value("name", ""), std::string("Lead"));
            CHECK_EQ("FR-3 semantics", "add_track explicit channel", t.value("channel", -1), 3);
            CHECK_EQ("FR-3 semantics", "add_track explicit gain", t.value("gain", -1.0), 0.5);
            CHECK_EQ("FR-3 semantics", "add_track explicit pan", t.value("pan", -99.0), -0.25);
            CHECK_EQ("FR-3 semantics", "add_track explicit mute", t.value("mute", false), true);
            CHECK_EQ("FR-3 semantics", "add_track explicit solo", t.value("solo", false), true);
            CHECK_EQ("FR-3 semantics", "add_track explicit instrument id", t["instrument"].value("id", ""), std::string("x.sampler"));
            CHECK_EQ("FR-3 semantics", "add_track explicit instrument preset", t["instrument"].value("preset", ""), std::string("piano"));
        } else {
            CHECK_TRUE("FR-3 semantics", "add_track_explicit has 3 tracks", false);
        }
    }
    // add_notes channel default uses owning track channel; explicit channel kept; canonical sort after add.
    {
        const json out = editWith("add_notes_defaults", listOf(
            cmd("set_track_channel", json{{"trackId", "t1"}, {"channel", 4}}),
            cmd("add_notes", json{{"clipId", "c2"}, {"notes", listOf(noteObj(67, 70, 0, 50))}})));
        if (out.is_object() && out["tracks"].size() == 2U) {
            const json& clip = out["tracks"][0]["clips"][0];
            // Sorted: n3 (60), n10 (67 start 0), n4 (64 start 480).
            if (clip["notes"].size() == 3U) {
                CHECK_EQ("FR-3 semantics", "default channel follows track channel", clip["notes"][1].value("channel", -1), 4);
                CHECK_EQ("FR-3 semantics", "notes canonical order after add", clip["notes"][1].value("pitch", -1), 67);
                CHECK_EQ("FR-3 semantics", "notes canonical order keeps n3 first", clip["notes"][0].value("id", ""), std::string("n3"));
                CHECK_EQ("FR-3 semantics", "notes canonical order keeps n4 last", clip["notes"][2].value("id", ""), std::string("n4"));
            } else {
                CHECK_TRUE("FR-3 semantics", "add_notes_defaults three notes", false);
            }
        }
    }
    // add_notes on bass track (channel 2) uses track channel.
    {
        const json out = editWith("add_notes_bass_channel",
            listOf(cmd("add_notes", json{{"clipId", "c8"}, {"notes", listOf(noteObj(60, 100, 100, 10))}})));
        if (out.is_object() && out["tracks"].size() == 2U) {
            const json& notes = out["tracks"][1]["clips"][0]["notes"];
            if (notes.size() == 2U) {
                CHECK_EQ("FR-3 semantics", "bass default channel 2", notes[1].value("channel", -1), 2);
                CHECK_EQ("FR-3 semantics", "bass new note id n10", notes[1].value("id", ""), std::string("n10"));
            } else {
                CHECK_TRUE("FR-3 semantics", "bass add note size 2", false);
            }
        }
    }
    // resize_clip shorter keeps all events.
    {
        const json out = editWith("resize_shorter",
            listOf(cmd("resize_clip", json{{"clipId", "c2"}, {"lengthTicks", 10}})));
        if (out.is_object()) {
            const json& clip = out["tracks"][0]["clips"][0];
            CHECK_EQ("FR-3 semantics", "shorter clip keeps length 10", clip.value("lengthTicks", -1), 10);
            CHECK_EQ("FR-3 semantics", "shorter clip keeps both notes", clip["notes"].size(), 2U);
            CHECK_EQ("FR-3 semantics", "shorter clip keeps both controls", clip["controlEvents"].size(), 2U);
        }
    }
    // resize_clip longer.
    {
        const json out = editWith("resize_longer",
            listOf(cmd("resize_clip", json{{"clipId", "c2"}, {"lengthTicks", 5000}})));
        if (out.is_object()) {
            CHECK_EQ("FR-3 semantics", "longer clip length 5000", out["tracks"][0]["clips"][0].value("lengthTicks", -1), 5000);
        }
    }
    // move_clip reorders clips: after adding c10 at tick 100, moving c2 to 5000 leaves c10 first.
    {
        const json out = editWith("move_clip_reorder", listOf(
            cmd("add_clip", json{{"trackId", "t1"}, {"startTick", 100}, {"lengthTicks", 5}}),
            cmd("move_clip", json{{"clipId", "c2"}, {"startTick", 5000}})));
        if (out.is_object() && out["tracks"][0]["clips"].size() == 2U) {
            CHECK_EQ("FR-3 semantics", "moved clip c2 now second", out["tracks"][0]["clips"][1].value("id", ""), std::string("c2"));
            CHECK_EQ("FR-3 semantics", "moved clip c2 at 5000", out["tracks"][0]["clips"][1].value("startTick", -1), 5000);
            CHECK_EQ("FR-3 semantics", "c10 first at tick 100", out["tracks"][0]["clips"][0].value("id", ""), std::string("c10"));
        }
    }
    // add_clip at exact max tick with zero length allowed.
    {
        const json out = editWith("clip_max_tick",
            listOf(cmd("add_clip", json{{"trackId", "t1"}, {"startTick", 268435455}, {"lengthTicks", 0}})));
        if (out.is_object()) {
            CHECK_EQ("FR-3 semantics", "add_clip at max tick accepted", out["tracks"][0]["clips"].size(), 2U);
            CHECK_EQ("FR-3 semantics", "clip at max tick creates c10", out["tracks"][0]["clips"][1].value("id", ""), std::string("c10"));
        }
    }
    // remove_track cascades clips/notes/controls/automation and does not recycle IDs.
    {
        const json out = editWith("remove_track_cascade", listOf(
            cmd("add_automation_points", json{{"trackId", "t7"}, {"parameter", "gain"},
                {"points", listOf(json{{"tick", 0}, {"value", 0.5}})}}),
            cmd("remove_track", json{{"trackId", "t7"}})));
        if (out.is_object()) {
            CHECK_EQ("FR-3 semantics", "remove_track leaves one track", out["tracks"].size(), 1U);
            CHECK_EQ("FR-3 semantics", "remove_track keeps nextId", out.value("nextId", -1), 11);
        }
    }
    // remove_clip leaves track with no clips and does not recycle IDs.
    {
        const json out = editWith("remove_clip_cascade",
            listOf(cmd("remove_clip", json{{"clipId", "c8"}})));
        if (out.is_object() && out["tracks"].size() == 2U) {
            CHECK_EQ("FR-3 semantics", "removed clip leaves tracking track", out["tracks"][1]["clips"].size(), 0U);
            CHECK_EQ("FR-3 semantics", "remove_clip keeps nextId", out.value("nextId", -1), 10);
        }
    }
    // set_note_velocity applies to all listed ids; remove_notes and remove_control_events accept multiple ids.
    {
        const json out = editWith("multi_set_velocity",
            listOf(cmd("set_note_velocity", json{{"clipId", "c2"}, {"noteIds", json::array({"n3", "n4"})}, {"value", 50}})));
        if (out.is_object()) {
            const json& notes = out["tracks"][0]["clips"][0]["notes"];
            CHECK_EQ("FR-3 semantics", "set velocity applies to first id", notes[0].value("velocity", -1), 50);
            CHECK_EQ("FR-3 semantics", "set velocity applies to second id", notes[1].value("velocity", -1), 50);
        }
        const json out2 = editWith("remove_multi",
            listOf(cmd("remove_notes", json{{"clipId", "c2"}, {"noteIds", json::array({"n3", "n4"})}})));
        if (out2.is_object()) {
            CHECK_EQ("FR-3 semantics", "remove both notes leaves none", out2["tracks"][0]["clips"][0]["notes"].size(), 0U);
        }
        const json out3 = editWith("remove_controls_multi",
            listOf(cmd("remove_control_events", json{{"clipId", "c2"}, {"eventIds", json::array({"e5", "e6"})}})));
        if (out3.is_object()) {
            CHECK_EQ("FR-3 semantics", "remove both controls leaves none", out3["tracks"][0]["clips"][0]["controlEvents"].size(), 0U);
        }
    }
    // move_notes with negative delta.
    {
        const json out = editWith("move_notes_negative",
            listOf(cmd("move_notes", json{{"clipId", "c2"}, {"noteIds", json::array({"n4"})}, {"deltaTicks", -10}})));
        if (out.is_object()) {
            CHECK_EQ("FR-3 semantics", "negative move 480 -> 470", out["tracks"][0]["clips"][0]["notes"][1].value("startTick", -1), 470);
        }
    }
    // set_control_event: change fields; change type clears old fields; type change requires new field; tick move re-sorts.
    {
        const json out = editWith("set_control_fields",
            listOf(cmd("set_control_event", json{{"clipId", "c2"}, {"eventId", "e5"}, {"tick", 20}, {"channel", 3}, {"number", 64}, {"value", 127}})));
        if (out.is_object()) {
            const json& ce = out["tracks"][0]["clips"][0]["controlEvents"][0];
            CHECK_EQ("FR-3 semantics", "set_control_event tick", ce.value("tick", -1), 20);
            CHECK_EQ("FR-3 semantics", "set_control_event channel", ce.value("channel", -1), 3);
            CHECK_EQ("FR-3 semantics", "set_control_event number", ce.value("number", -1), 64);
            CHECK_EQ("FR-3 semantics", "set_control_event value", ce.value("value", -1), 127);
        }
        const json out2 = editWith("set_control_type_change",
            listOf(cmd("set_control_event", json{{"clipId", "c2"}, {"eventId", "e5"}, {"type", "pitch_bend"}, {"value", 9000}})));
        if (out2.is_object()) {
            const json& ce = out2["tracks"][0]["clips"][0]["controlEvents"][0];
            CHECK_EQ("FR-3 semantics", "type changed to pitch_bend", ce.value("type", ""), std::string("pitch_bend"));
            CHECK_EQ("FR-3 semantics", "old number field cleared", ce.contains("number"), false);
            CHECK_EQ("FR-3 semantics", "new value applied", ce.value("value", -1), 9000);
        }
        const json out3 = editWith("set_control_tick_reorder",
            listOf(cmd("set_control_event", json{{"clipId", "c2"}, {"eventId", "e6"}, {"tick", 0}})));
        if (out3.is_object()) {
            const json& events = out3["tracks"][0]["clips"][0]["controlEvents"];
            CHECK_EQ("FR-3 semantics", "re-sorted same tick: control_change first", events[0].value("type", ""), std::string("control_change"));
            CHECK_EQ("FR-3 semantics", "re-sorted same tick: program_change second", events[1].value("type", ""), std::string("program_change"));
        }
    }
    // add_control_events all five types; canonical order by type within same tick.
    {
        const json events = listOf(
            json{{"tick", 50}, {"type", "control_change"}, {"channel", 1}, {"number", 10}, {"value", 20}},
            json{{"tick", 50}, {"type", "program_change"}, {"channel", 1}, {"program", 30}},
            json{{"tick", 50}, {"type", "pitch_bend"}, {"channel", 1}, {"value", 9000}},
            json{{"tick", 50}, {"type", "poly_pressure"}, {"channel", 1}, {"number", 60}, {"value", 40}},
            json{{"tick", 50}, {"type", "channel_pressure"}, {"channel", 1}, {"value", 50}});
        const json out = editWith("add_controls_all_types",
            listOf(cmd("add_control_events", json{{"clipId", "c2"}, {"events", events}})));
        if (out.is_object()) {
            std::vector<std::string> types;
            for (const auto& ce : out["tracks"][0]["clips"][0]["controlEvents"]) types.push_back(ce.value("type", ""));
            const std::vector<std::string> expected = {
                "control_change", "control_change", "program_change", "pitch_bend", "poly_pressure", "channel_pressure", "program_change"};
            CHECK_EQ("FR-3 semantics", "new controls inserted in canonical order", types, expected);
            CHECK_EQ("FR-3 semantics", "new control ids follow add order",
                     out["tracks"][0]["clips"][0]["controlEvents"][1].value("id", ""), std::string("e10"));
        }
    }
    // Timeline upsert/remove/sort.
    {
        const json out = editWith("timeline_ops", listOf(
            cmd("set_tempo", json{{"tick", 0}, {"microsecondsPerQuarter", 480000}}),
            cmd("set_tempo", json{{"tick", 1920}, {"microsecondsPerQuarter", 300000}}),
            cmd("remove_tempo", json{{"tick", 960}}),
            cmd("set_time_signature", json{{"tick", 960}, {"numerator", 3}, {"denominator", 4}}),
            cmd("set_time_signature", json{{"tick", 0}, {"numerator", 6}, {"denominator", 8}}),
            cmd("set_key_signature", json{{"tick", 1920}, {"sharpsFlats", 2}, {"minor", true}}),
            cmd("remove_key_signature", json{{"tick", 0}})));
        if (out.is_object()) {
            CHECK_EQ("FR-3 semantics", "tempo upsert + remove + append sorted", out["tempoMap"].size(), 2U);
            CHECK_EQ("FR-3 semantics", "tempo tick 0 upsert", out["tempoMap"][0].value("microsecondsPerQuarter", -1), 480000);
            CHECK_EQ("FR-3 semantics", "tempo tick 1920 appended", out["tempoMap"][1].value("tick", -1), 1920);
            CHECK_EQ("FR-3 semantics", "time signatures two entries", out["timeSignatures"].size(), 2U);
            CHECK_EQ("FR-3 semantics", "time sig tick 0 upsert", out["timeSignatures"][0].value("numerator", -1), 6);
            CHECK_EQ("FR-3 semantics", "time sig tick 0 denominator", out["timeSignatures"][0].value("denominator", -1), 8);
            CHECK_EQ("FR-3 semantics", "time sig appended at 960", out["timeSignatures"][1].value("tick", -1), 960);
            CHECK_EQ("FR-3 semantics", "key signature tick 0 removed, 1920 kept", out["keySignatures"].size(), 1U);
            if (out["keySignatures"].size() == 1U) {
                CHECK_EQ("FR-3 semantics", "key signature 1920 sharps 2", out["keySignatures"][0].value("sharpsFlats", -99), 2);
                CHECK_EQ("FR-3 semantics", "key signature 1920 minor true", out["keySignatures"][0].value("minor", false), true);
            }
        }
    }
    // Automation: lanes sorted by parameter; upsert same tick; set creates lane; remove points leaves lane; remove lane.
    {
        const json out = editWith("automation_ops", listOf(
            cmd("add_automation_points", json{{"trackId", "t1"}, {"parameter", "pan"},
                {"points", listOf(json{{"tick", 100}, {"value", -0.5}})}}),
            cmd("add_automation_points", json{{"trackId", "t1"}, {"parameter", "gain"},
                {"points", listOf(json{{"tick", 0}, {"value", 0.25}}, json{{"tick", 960}, {"value", 1.0}},
                                  json{{"tick", 960}, {"value", 0.75}})}}),
            cmd("set_automation_point", json{{"trackId", "t1"}, {"parameter", "gain"}, {"tick", 500}, {"value", 0.5}})));
        if (out.is_object()) {
            CHECK_EQ("FR-3 semantics", "automation lanes sorted gain then pan", out["tracks"][0]["automation"].size(), 2U);
            if (out["tracks"][0]["automation"].size() == 2U) {
                const json& gain = out["tracks"][0]["automation"][0];
                const json& pan = out["tracks"][0]["automation"][1];
                CHECK_EQ("FR-3 semantics", "gain lane first id a11", gain.value("id", ""), std::string("a11"));
                CHECK_EQ("FR-3 semantics", "pan lane second id a10", pan.value("id", ""), std::string("a10"));
                CHECK_EQ("FR-3 semantics", "gain points upsert + inserted", gain["points"].size(), 3U);
                if (gain["points"].size() == 3U) {
                    CHECK_EQ("FR-3 semantics", "gain point tick 0", gain["points"][0].value("tick", -1), 0);
                    CHECK_EQ("FR-3 semantics", "gain point tick 500 set", gain["points"][1].value("tick", -1), 500);
                    CHECK_EQ("FR-3 semantics", "gain point tick 500 value", gain["points"][1].value("value", -99.0), 0.5);
                    CHECK_EQ("FR-3 semantics", "gain point tick 960 overwritten", gain["points"][2].value("value", -99.0), 0.75);
                }
            }
        }
        const json out2 = editWith("automation_set_creates",
            listOf(cmd("set_automation_point", json{{"trackId", "t7"}, {"parameter", "pan"}, {"tick", 50}, {"value", 0.25}})));
        if (out2.is_object()) {
            CHECK_EQ("FR-3 semantics", "set_automation_point creates lane", out2["tracks"][1]["automation"].size(), 1U);
            if (out2["tracks"][1]["automation"].size() == 1U) {
                CHECK_EQ("FR-3 semantics", "created lane id a10", out2["tracks"][1]["automation"][0].value("id", ""), std::string("a10"));
                CHECK_EQ("FR-3 semantics", "created lane parameter pan", out2["tracks"][1]["automation"][0].value("parameter", ""), std::string("pan"));
            }
        }
        const json out3 = editWith("automation_remove_points_all", listOf(
            cmd("add_automation_points", json{{"trackId", "t1"}, {"parameter", "gain"},
                {"points", listOf(json{{"tick", 0}, {"value", 0.25}}, json{{"tick", 100}, {"value", 0.5}})}}),
            cmd("remove_automation_points", json{{"trackId", "t1"}, {"parameter", "gain"}, {"ticks", json::array({0, 100})}})));
        if (out3.is_object()) {
            CHECK_EQ("FR-3 semantics", "removing all points leaves empty lane", out3["tracks"][0]["automation"].size(), 1U);
            if (out3["tracks"][0]["automation"].size() == 1U) {
                CHECK_EQ("FR-3 semantics", "lane points empty", out3["tracks"][0]["automation"][0]["points"].size(), 0U);
            }
        }
        const json out4 = editWith("automation_remove_lane", listOf(
            cmd("add_automation_points", json{{"trackId", "t1"}, {"parameter", "pan"},
                {"points", listOf(json{{"tick", 100}, {"value", -0.5}})}}),
            cmd("add_automation_points", json{{"trackId", "t1"}, {"parameter", "gain"},
                {"points", listOf(json{{"tick", 0}, {"value", 0.25}})}}),
            cmd("remove_automation_lane", json{{"trackId", "t1"}, {"parameter", "pan"}})));
        if (out4.is_object()) {
            CHECK_EQ("FR-3 semantics", "remove pan lane leaves gain", out4["tracks"][0]["automation"].size(), 1U);
            if (out4["tracks"][0]["automation"].size() == 1U) {
                CHECK_EQ("FR-3 semantics", "remaining lane is gain", out4["tracks"][0]["automation"][0].value("parameter", ""), std::string("gain"));
            }
            CHECK_EQ("FR-3 semantics", "removed lane sequence not recycled in nextId", out4.value("nextId", -1), 12);
        }
    }
}

void testCliEditCommandErrors() {
    const fs::path basePath = gTmpDir / "err_base.json";
    writeTextFile(basePath, kBaseV2);
    const fs::path outPath = gTmpDir / "err_out.json";

    auto expectFailure = [&](const std::string& name, const json& commands, const std::string& errNeedle) {
        fs::remove(outPath);
        const RunResult run = runEdit(name, basePath, commands, outPath);
        const std::string group = "FR-3 command errors";
        CHECK_TRUE(group, name + ": non-zero exit", run.exitCode != 0);
        CHECK_TRUE(group, name + ": error prefix on stderr", run.err.rfind("error:", 0) == 0);
        CHECK_TRUE(group, name + ": stderr mentions " + errNeedle,
                   errNeedle.empty() || run.err.find(errNeedle) != std::string::npos);
        CHECK_TRUE(group, name + ": no output file", !fs::exists(outPath));
        CHECK_EQ(group, name + ": stdout empty", run.out, std::string());
    };

    // --- ids and references ---
    expectFailure("remove_track missing", json::array({json{{"op", "remove_track"}, {"args", {{"trackId", "t999"}}}}}), "t999");
    expectFailure("remove_clip missing", json::array({json{{"op", "remove_clip"}, {"args", {{"clipId", "c999"}}}}}), "c999");
    expectFailure("add_clip missing track", json::array({json{{"op", "add_clip"}, {"args", {{"trackId", "t999"}, {"startTick", 0}, {"lengthTicks", 10}}}}}), "t999");
    expectFailure("add_notes missing clip", json::array({json{{"op", "add_notes"}, {"args", {{"clipId", "c999"}, {"notes", json::array({json{{"pitch", 60}, {"velocity", 100}, {"startTick", 0}, {"durationTicks", 10}}})}}}}}), "c999");
    expectFailure("remove_notes missing note", json::array({json{{"op", "remove_notes"}, {"args", {{"clipId", "c2"}, {"noteIds", json::array({"n99"})}}}}}), "n99");
    expectFailure("remove_notes note in other clip", json::array({json{{"op", "remove_notes"}, {"args", {{"clipId", "c8"}, {"noteIds", json::array({"n3"})}}}}}), "n3");
    expectFailure("remove_control_events missing", json::array({json{{"op", "remove_control_events"}, {"args", {{"clipId", "c2"}, {"eventIds", json::array({"e99"})}}}}}), "e99");
    expectFailure("remove_control_events other clip", json::array({json{{"op", "remove_control_events"}, {"args", {{"clipId", "c8"}, {"eventIds", json::array({"e5"})}}}}}), "e5");
    expectFailure("set_control_event missing", json::array({json{{"op", "set_control_event"}, {"args", {{"clipId", "c2"}, {"eventId", "e99"}, {"value", 10}}}}}), "e99");
    expectFailure("set_track_name missing track", json::array({json{{"op", "set_track_name"}, {"args", {{"trackId", "t99"}, {"name", "X"}}}}}), "t99");
    expectFailure("set_track_channel missing track", json::array({json{{"op", "set_track_channel"}, {"args", {{"trackId", "t99"}, {"channel", 1}}}}}), "t99");
    expectFailure("move_notes missing note", json::array({json{{"op", "move_notes"}, {"args", {{"clipId", "c2"}, {"noteIds", json::array({"n99"})}, {"deltaTicks", 1}}}}}), "n99");
    expectFailure("set_note_velocity missing note", json::array({json{{"op", "set_note_velocity"}, {"args", {{"clipId", "c2"}, {"noteIds", json::array({"n99"})}, {"value", 50}}}}}), "n99");
    expectFailure("set_note_duration missing note", json::array({json{{"op", "set_note_duration"}, {"args", {{"clipId", "c2"}, {"noteIds", json::array({"n99"})}, {"durationTicks", 10}}}}}), "n99");
    expectFailure("add_automation missing track", json::array({json{{"op", "add_automation_points"}, {"args", {{"trackId", "t99"}, {"parameter", "gain"}, {"points", json::array()}}}}}), "t99");
    expectFailure("remove_automation_lane missing", json::array({json{{"op", "remove_automation_lane"}, {"args", {{"trackId", "t1"}, {"parameter", "pan"}}}}}), "");

    // --- value ranges (core validation) ---
    expectFailure("add_track name empty", json::array({json{{"op", "add_track"}, {"args", {{"name", ""}}}}}), "");
    expectFailure("add_track channel 16", json::array({json{{"op", "add_track"}, {"args", {{"name", "X"}, {"channel", 16}}}}}), "");
    expectFailure("add_track pan 2", json::array({json{{"op", "add_track"}, {"args", {{"name", "X"}, {"pan", 2.0}}}}}), "");
    expectFailure("add_track instrument id empty", json::array({json{{"op", "add_track"}, {"args", {{"name", "X"}, {"instrument", {{"id", ""}, {"preset", "default"}}}}}}}), "");
    expectFailure("add_track instrument preset empty", json::array({json{{"op", "add_track"}, {"args", {{"name", "X"}, {"instrument", {{"id", "builtin.synth"}, {"preset", ""}}}}}}}), "");
    expectFailure("set_track_name empty", json::array({json{{"op", "set_track_name"}, {"args", {{"trackId", "t1"}, {"name", ""}}}}}), "");
    expectFailure("set_track_channel 16", json::array({json{{"op", "set_track_channel"}, {"args", {{"trackId", "t1"}, {"channel", 16}}}}}), "");
    expectFailure("set_track_instrument empty id", json::array({json{{"op", "set_track_instrument"}, {"args", {{"trackId", "t1"}, {"instrument", {{"id", ""}, {"preset", "default"}}}}}}}), "");
    expectFailure("set_track_instrument empty preset", json::array({json{{"op", "set_track_instrument"}, {"args", {{"trackId", "t1"}, {"instrument", {{"id", "x"}, {"preset", ""}}}}}}}), "");
    expectFailure("set_track_pan -1.1", json::array({json{{"op", "set_track_pan"}, {"args", {{"trackId", "t1"}, {"value", -1.1}}}}}), "");
    expectFailure("set_track_pan 1.1", json::array({json{{"op", "set_track_pan"}, {"args", {{"trackId", "t1"}, {"value", 1.1}}}}}), "");
    expectFailure("add_clip negative start", json::array({json{{"op", "add_clip"}, {"args", {{"trackId", "t1"}, {"startTick", -1}, {"lengthTicks", 10}}}}}), "");
    expectFailure("add_clip negative length", json::array({json{{"op", "add_clip"}, {"args", {{"trackId", "t1"}, {"startTick", 0}, {"lengthTicks", -1}}}}}), "");
    expectFailure("add_clip overflow", json::array({json{{"op", "add_clip"}, {"args", {{"trackId", "t1"}, {"startTick", 268435455}, {"lengthTicks", 1}}}}}), "");
    expectFailure("move_clip negative", json::array({json{{"op", "move_clip"}, {"args", {{"clipId", "c2"}, {"startTick", -1}}}}}), "");
    expectFailure("move_clip overflow", json::array({json{{"op", "move_clip"}, {"args", {{"clipId", "c2"}, {"startTick", 268435000}}}}}), "");
    expectFailure("resize_clip negative", json::array({json{{"op", "resize_clip"}, {"args", {{"clipId", "c2"}, {"lengthTicks", -1}}}}}), "");
    expectFailure("resize_clip overflow", json::array({json{{"op", "resize_clip"}, {"args", {{"clipId", "c2"}, {"lengthTicks", 268435400}}}}}), "");
    expectFailure("add_notes pitch 128", json::array({json{{"op", "add_notes"}, {"args", {{"clipId", "c2"}, {"notes", json::array({json{{"pitch", 128}, {"velocity", 100}, {"startTick", 0}, {"durationTicks", 10}}})}}}}}), "");
    expectFailure("add_notes velocity 0", json::array({json{{"op", "add_notes"}, {"args", {{"clipId", "c2"}, {"notes", json::array({json{{"pitch", 60}, {"velocity", 0}, {"startTick", 0}, {"durationTicks", 10}}})}}}}}), "");
    expectFailure("add_notes velocity 128", json::array({json{{"op", "add_notes"}, {"args", {{"clipId", "c2"}, {"notes", json::array({json{{"pitch", 60}, {"velocity", 128}, {"startTick", 0}, {"durationTicks", 10}}})}}}}}), "");
    expectFailure("add_notes channel 16", json::array({json{{"op", "add_notes"}, {"args", {{"clipId", "c2"}, {"notes", json::array({json{{"pitch", 60}, {"velocity", 100}, {"channel", 16}, {"startTick", 0}, {"durationTicks", 10}}})}}}}}), "");
    expectFailure("add_notes negative start", json::array({json{{"op", "add_notes"}, {"args", {{"clipId", "c2"}, {"notes", json::array({json{{"pitch", 60}, {"velocity", 100}, {"startTick", -1}, {"durationTicks", 10}}})}}}}}), "");
    expectFailure("add_notes negative duration", json::array({json{{"op", "add_notes"}, {"args", {{"clipId", "c2"}, {"notes", json::array({json{{"pitch", 60}, {"velocity", 100}, {"startTick", 0}, {"durationTicks", -1}}})}}}}}), "");
    expectFailure("add_notes abs overflow", json::array({json{{"op", "add_notes"}, {"args", {{"clipId", "c2"}, {"notes", json::array({json{{"pitch", 60}, {"velocity", 100}, {"startTick", 268435400}, {"durationTicks", 100}}})}}}}}), "");
    expectFailure("move_notes negative result", json::array({json{{"op", "move_notes"}, {"args", {{"clipId", "c2"}, {"noteIds", json::array({"n3"})}, {"deltaTicks", -1}}}}}), "");
    expectFailure("set_note_velocity 128", json::array({json{{"op", "set_note_velocity"}, {"args", {{"clipId", "c2"}, {"noteIds", json::array({"n3"})}, {"value", 128}}}}}), "");
    expectFailure("set_note_velocity 0", json::array({json{{"op", "set_note_velocity"}, {"args", {{"clipId", "c2"}, {"noteIds", json::array({"n3"})}, {"value", 0}}}}}), "");
    expectFailure("set_note_duration negative", json::array({json{{"op", "set_note_duration"}, {"args", {{"clipId", "c2"}, {"noteIds", json::array({"n3"})}, {"durationTicks", -1}}}}}), "");
    expectFailure("set_note_duration overflow", json::array({json{{"op", "set_note_duration"}, {"args", {{"clipId", "c2"}, {"noteIds", json::array({"n3"})}, {"durationTicks", 268435455}}}}}), "");

    // --- control event required fields per type & ranges ---
    auto controlError = [&](const std::string& name, const json& event, const std::string& needle) {
        expectFailure(name, json::array({json{{"op", "add_control_events"}, {"args", {{"clipId", "c2"}, {"events", json::array({event})}}}}}), needle);
    };
    controlError("cc missing number", {{"tick", 0}, {"type", "control_change"}, {"channel", 0}, {"value", 5}}, "");
    controlError("cc missing value", {{"tick", 0}, {"type", "control_change"}, {"channel", 0}, {"number", 7}}, "");
    controlError("program missing program", {{"tick", 0}, {"type", "program_change"}, {"channel", 0}}, "");
    controlError("pitch_bend missing value", {{"tick", 0}, {"type", "pitch_bend"}, {"channel", 0}}, "");
    controlError("poly_pressure missing number", {{"tick", 0}, {"type", "poly_pressure"}, {"channel", 0}, {"value", 5}}, "");
    controlError("poly_pressure missing value", {{"tick", 0}, {"type", "poly_pressure"}, {"channel", 0}, {"number", 5}}, "");
    controlError("channel_pressure missing value", {{"tick", 0}, {"type", "channel_pressure"}, {"channel", 0}}, "");
    controlError("event missing tick", {{"type", "channel_pressure"}, {"channel", 0}, {"value", 5}}, "");
    controlError("event missing type", {{"tick", 0}, {"channel", 0}, {"value", 5}}, "");
    controlError("event missing channel", {{"tick", 0}, {"type", "channel_pressure"}, {"value", 5}}, "");
    controlError("event unknown type", {{"tick", 0}, {"type", "bogus"}, {"channel", 0}, {"value", 5}}, "bogus");
    controlError("event channel 16", {{"tick", 0}, {"type", "channel_pressure"}, {"channel", 16}, {"value", 5}}, "");
    controlError("event tick negative", {{"tick", -1}, {"type", "channel_pressure"}, {"channel", 0}, {"value", 5}}, "");
    controlError("event tick abs overflow", {{"tick", 268435400}, {"type", "channel_pressure"}, {"channel", 0}, {"value", 5}}, "");
    controlError("cc number 128", {{"tick", 0}, {"type", "control_change"}, {"channel", 0}, {"number", 128}, {"value", 5}}, "");
    controlError("cc value 128", {{"tick", 0}, {"type", "control_change"}, {"channel", 0}, {"number", 7}, {"value", 128}}, "");
    controlError("program 128", {{"tick", 0}, {"type", "program_change"}, {"channel", 0}, {"program", 128}}, "");
    controlError("pitch_bend 16384", {{"tick", 0}, {"type", "pitch_bend"}, {"channel", 0}, {"value", 16384}}, "");
    controlError("pitch_bend -1", {{"tick", 0}, {"type", "pitch_bend"}, {"channel", 0}, {"value", -1}}, "");
    controlError("poly_pressure number 128", {{"tick", 0}, {"type", "poly_pressure"}, {"channel", 0}, {"number", 128}, {"value", 5}}, "");
    controlError("poly_pressure value 128", {{"tick", 0}, {"type", "poly_pressure"}, {"channel", 0}, {"number", 60}, {"value", 128}}, "");
    controlError("channel_pressure value 128", {{"tick", 0}, {"type", "channel_pressure"}, {"channel", 0}, {"value", 128}}, "");
    expectFailure("set_control_event unknown type", json::array({json{{"op", "set_control_event"}, {"args", {{"clipId", "c2"}, {"eventId", "e5"}, {"type", "bogus"}}}}}), "bogus");
    expectFailure("set_control_event value 128", json::array({json{{"op", "set_control_event"}, {"args", {{"clipId", "c2"}, {"eventId", "e5"}, {"value", 128}}}}}), "");
    expectFailure("set_control_event type change missing value", json::array({json{{"op", "set_control_event"}, {"args", {{"clipId", "c2"}, {"eventId", "e5"}, {"type", "pitch_bend"}}}}}), "");
    expectFailure("set_control_event type change missing program", json::array({json{{"op", "set_control_event"}, {"args", {{"clipId", "c2"}, {"eventId", "e5"}, {"type", "program_change"}}}}}), "");
    expectFailure("set_control_event type change missing number", json::array({json{{"op", "set_control_event"}, {"args", {{"clipId", "c2"}, {"eventId", "e6"}, {"type", "control_change"}}}}}), "");
    expectFailure("set_control_event tick negative", json::array({json{{"op", "set_control_event"}, {"args", {{"clipId", "c2"}, {"eventId", "e5"}, {"tick", -1}}}}}), "");
    expectFailure("set_control_event tick overflow", json::array({json{{"op", "set_control_event"}, {"args", {{"clipId", "c2"}, {"eventId", "e5"}, {"tick", 268435455}}}}}), "");

    // --- timeline errors ---
    expectFailure("set_tempo tick -1", json::array({json{{"op", "set_tempo"}, {"args", {{"tick", -1}, {"microsecondsPerQuarter", 500000}}}}}), "");
    expectFailure("set_tempo tick max+1", json::array({json{{"op", "set_tempo"}, {"args", {{"tick", 268435456}, {"microsecondsPerQuarter", 500000}}}}}), "");
    expectFailure("set_tempo value 0", json::array({json{{"op", "set_tempo"}, {"args", {{"tick", 0}, {"microsecondsPerQuarter", 0}}}}}), "");
    expectFailure("set_tempo value too big", json::array({json{{"op", "set_tempo"}, {"args", {{"tick", 0}, {"microsecondsPerQuarter", 16777216}}}}}), "");
    expectFailure("remove_tempo tick 0", json::array({json{{"op", "remove_tempo"}, {"args", {{"tick", 0}}}}}), "");
    expectFailure("remove_tempo missing tick", json::array({json{{"op", "remove_tempo"}, {"args", {{"tick", 5}}}}}), "");
    expectFailure("set_time_signature numerator 0", json::array({json{{"op", "set_time_signature"}, {"args", {{"tick", 0}, {"numerator", 0}, {"denominator", 4}}}}}), "");
    expectFailure("set_time_signature numerator 256", json::array({json{{"op", "set_time_signature"}, {"args", {{"tick", 0}, {"numerator", 256}, {"denominator", 4}}}}}), "");
    expectFailure("set_time_signature denominator 3", json::array({json{{"op", "set_time_signature"}, {"args", {{"tick", 0}, {"numerator", 4}, {"denominator", 3}}}}}), "");
    expectFailure("set_time_signature denominator 65536", json::array({json{{"op", "set_time_signature"}, {"args", {{"tick", 0}, {"numerator", 4}, {"denominator", 65536}}}}}), "");
    expectFailure("set_time_signature tick negative", json::array({json{{"op", "set_time_signature"}, {"args", {{"tick", -1}, {"numerator", 4}, {"denominator", 4}}}}}), "");
    expectFailure("remove_time_signature tick 0", json::array({json{{"op", "remove_time_signature"}, {"args", {{"tick", 0}}}}}), "");
    expectFailure("remove_time_signature missing tick", json::array({json{{"op", "remove_time_signature"}, {"args", {{"tick", 5}}}}}), "");
    // time signature 960 does not exist in base; setting then removing is in the success test. Removing a missing tick here:
    expectFailure("remove_time_signature 960 missing", json::array({json{{"op", "remove_time_signature"}, {"args", {{"tick", 960}}}}}), "");
    expectFailure("set_key_signature 8", json::array({json{{"op", "set_key_signature"}, {"args", {{"tick", 0}, {"sharpsFlats", 8}, {"minor", false}}}}}), "");
    expectFailure("set_key_signature -8", json::array({json{{"op", "set_key_signature"}, {"args", {{"tick", 0}, {"sharpsFlats", -8}, {"minor", false}}}}}), "");
    expectFailure("set_key_signature tick negative", json::array({json{{"op", "set_key_signature"}, {"args", {{"tick", -1}, {"sharpsFlats", 0}, {"minor", false}}}}}), "");
    expectFailure("remove_key_signature missing", json::array({json{{"op", "remove_key_signature"}, {"args", {{"tick", 5}}}}}), "");

    // --- automation errors ---
    expectFailure("automation unknown parameter", json::array({json{{"op", "add_automation_points"}, {"args", {{"trackId", "t1"}, {"parameter", "volume"}, {"points", json::array({json{{"tick", 0}, {"value", 1.0}}})}}}}}), "");
    expectFailure("automation tick negative", json::array({json{{"op", "add_automation_points"}, {"args", {{"trackId", "t1"}, {"parameter", "gain"}, {"points", json::array({json{{"tick", -1}, {"value", 1.0}}})}}}}}), "");
    expectFailure("automation tick max+1", json::array({json{{"op", "add_automation_points"}, {"args", {{"trackId", "t1"}, {"parameter", "gain"}, {"points", json::array({json{{"tick", 268435456}, {"value", 1.0}}})}}}}}), "");
    expectFailure("automation set unknown parameter", json::array({json{{"op", "set_automation_point"}, {"args", {{"trackId", "t1"}, {"parameter", "vol"}, {"tick", 0}, {"value", 1.0}}}}}), "");
    expectFailure("automation remove points missing tick", json::array({
        json{{"op", "add_automation_points"}, {"args", {{"trackId", "t1"}, {"parameter", "gain"}, {"points", json::array({json{{"tick", 0}, {"value", 0.5}}})}}}},
        json{{"op", "remove_automation_points"}, {"args", {{"trackId", "t1"}, {"parameter", "gain"}, {"ticks", json::array({5})}}}}}), "");
    expectFailure("automation remove lane missing", json::array({json{{"op", "remove_automation_lane"}, {"args", {{"trackId", "t1"}, {"parameter", "gain"}}}}}), "");

    // --- command JSON schema errors ---
    expectFailure("unknown op", json::array({json{{"op", "bogus"}, {"args", json::object()}}}), "bogus");
    expectFailure("missing args", json::array({json{{"op", "add_track"}}}), "");
    expectFailure("args not object", json::array({json{{"op", "add_track"}, {"args", json::array()}}}), "");
    expectFailure("missing name", json::array({json{{"op", "add_track"}, {"args", json::object()}}}), "");
    expectFailure("missing name in set_track_name", json::array({json{{"op", "set_track_name"}, {"args", {{"trackId", "t1"}}}}}), "");
    expectFailure("missing value in set_track_gain", json::array({json{{"op", "set_track_gain"}, {"args", {{"trackId", "t1"}}}}}), "");
    expectFailure("gain string type", json::array({json{{"op", "set_track_gain"}, {"args", {{"trackId", "t1"}, {"value", "x"}}}}}), "");
    expectFailure("mute non-bool", json::array({json{{"op", "set_track_mute"}, {"args", {{"trackId", "t1"}, {"value", 1}}}}}), "");
    expectFailure("add_clip missing startTick", json::array({json{{"op", "add_clip"}, {"args", {{"trackId", "t1"}, {"lengthTicks", 10}}}}}), "");
    expectFailure("add_clip missing lengthTicks", json::array({json{{"op", "add_clip"}, {"args", {{"trackId", "t1"}, {"startTick", 0}}}}}), "");
    expectFailure("move_clip missing startTick", json::array({json{{"op", "move_clip"}, {"args", {{"clipId", "c2"}}}}}), "");
    expectFailure("resize_clip missing lengthTicks", json::array({json{{"op", "resize_clip"}, {"args", {{"clipId", "c2"}}}}}), "");
    expectFailure("add_notes missing pitch", json::array({json{{"op", "add_notes"}, {"args", {{"clipId", "c2"}, {"notes", json::array({json{{"velocity", 100}, {"startTick", 0}, {"durationTicks", 10}}})}}}}}), "");
    expectFailure("add_notes missing velocity", json::array({json{{"op", "add_notes"}, {"args", {{"clipId", "c2"}, {"notes", json::array({json{{"pitch", 60}, {"startTick", 0}, {"durationTicks", 10}}})}}}}}), "");
    expectFailure("add_notes missing startTick", json::array({json{{"op", "add_notes"}, {"args", {{"clipId", "c2"}, {"notes", json::array({json{{"pitch", 60}, {"velocity", 100}, {"durationTicks", 10}}})}}}}}), "");
    expectFailure("add_notes missing durationTicks", json::array({json{{"op", "add_notes"}, {"args", {{"clipId", "c2"}, {"notes", json::array({json{{"pitch", 60}, {"velocity", 100}, {"startTick", 0}}})}}}}}), "");
    expectFailure("notes not array", json::array({json{{"op", "add_notes"}, {"args", {{"clipId", "c2"}, {"notes", json::object()}}}}}), "");
    expectFailure("noteIds not array", json::array({json{{"op", "remove_notes"}, {"args", {{"clipId", "c2"}, {"noteIds", "n3"}}}}}), "");
    expectFailure("eventIds not array", json::array({json{{"op", "remove_control_events"}, {"args", {{"clipId", "c2"}, {"eventIds", "e5"}}}}}), "");
    expectFailure("events not array", json::array({json{{"op", "add_control_events"}, {"args", {{"clipId", "c2"}, {"events", json::object()}}}}}), "");
    expectFailure("add_automation missing points", json::array({json{{"op", "add_automation_points"}, {"args", {{"trackId", "t1"}, {"parameter", "gain"}}}}}), "");
    expectFailure("add_automation point missing tick", json::array({json{{"op", "add_automation_points"}, {"args", {{"trackId", "t1"}, {"parameter", "gain"}, {"points", json::array({json{{"value", 1.0}}})}}}}}), "");
    expectFailure("add_automation point missing value", json::array({json{{"op", "add_automation_points"}, {"args", {{"trackId", "t1"}, {"parameter", "gain"}, {"points", json::array({json{{"tick", 0}}})}}}}}), "");
    expectFailure("add_automation value string", json::array({json{{"op", "add_automation_points"}, {"args", {{"trackId", "t1"}, {"parameter", "gain"}, {"points", json::array({json{{"tick", 0}, {"value", "x"}}})}}}}}), "");
    expectFailure("set_tempo missing value", json::array({json{{"op", "set_tempo"}, {"args", {{"tick", 0}}}}}), "");
    expectFailure("set_key_signature minor non-bool", json::array({json{{"op", "set_key_signature"}, {"args", {{"tick", 0}, {"sharpsFlats", 0}, {"minor", 0}}}}}), "");

    // --- batch atomicity: a failing command midway rejects the whole batch ---
    {
        const json batch = json::array({
            json{{"op", "add_track"}, {"args", {{"name", "Temp"}}}},
            json{{"op", "set_track_gain"}, {"args", {{"trackId", "t1"}, {"value", 0.5}}}},
            json{{"op", "set_track_gain"}, {"args", {{"trackId", "t999"}, {"value", 0.5}}}},
        });
        fs::remove(outPath);
        const RunResult run = runEdit("batch_mid_failure", basePath, batch, outPath);
        CHECK_TRUE("FR-2 transaction", "batch failing midway non-zero", run.exitCode != 0);
        CHECK_TRUE("FR-2 transaction", "batch failing midway stderr error", run.err.rfind("error:", 0) == 0);
        CHECK_TRUE("FR-2 transaction", "batch failing midway no output file", !fs::exists(outPath));
        // Existing output file is untouched when the batch fails.
        writeTextFile(outPath, "SENTINEL");
        const RunResult run2 = runEdit("batch_mid_failure", basePath, batch, outPath);
        CHECK_TRUE("FR-2 transaction", "failing batch with existing output non-zero", run2.exitCode != 0);
        CHECK_EQ("FR-2 transaction", "existing output untouched on batch failure", readTextFile(outPath), std::string("SENTINEL"));
        fs::remove(outPath);
    }
}

void testCliEditCommandFileErrors() {
    const fs::path basePath = gTmpDir / "cf_base.json";
    writeTextFile(basePath, kBaseV2);
    const fs::path outPath = gTmpDir / "cf_out.json";

    struct Case {
        const char* name;
        const char* text;
    };
    const std::vector<Case> cases = {
        {"invalid json", "{ not json"},
        {"root not object", "[]"},
        {"missing schema", "{\"baseVersion\":0,\"commands\":[]}"},
        {"schema 0", "{\"schema\":0,\"baseVersion\":0,\"commands\":[]}"},
        {"schema 2", "{\"schema\":2,\"baseVersion\":0,\"commands\":[]}"},
        {"schema string", "{\"schema\":\"1\",\"baseVersion\":0,\"commands\":[]}"},
        {"schema float", "{\"schema\":1.0,\"baseVersion\":0,\"commands\":[]}"},
        {"baseVersion missing", "{\"schema\":1,\"commands\":[]}"},
        {"baseVersion negative", "{\"schema\":1,\"baseVersion\":-1,\"commands\":[]}"},
        {"baseVersion float", "{\"schema\":1,\"baseVersion\":1.5,\"commands\":[]}"},
        {"baseVersion string", "{\"schema\":1,\"baseVersion\":\"0\",\"commands\":[]}"},
        {"baseVersion null", "{\"schema\":1,\"baseVersion\":null,\"commands\":[]}"},
        {"baseVersion bool", "{\"schema\":1,\"baseVersion\":true,\"commands\":[]}"},
        {"baseVersion mismatch 1", "{\"schema\":1,\"baseVersion\":1,\"commands\":[]}"},
        {"baseVersion mismatch 5", "{\"schema\":1,\"baseVersion\":5,\"commands\":[]}"},
        {"missing commands", "{\"schema\":1,\"baseVersion\":0}"},
        {"commands not array", "{\"schema\":1,\"baseVersion\":0,\"commands\":{}}"},
        {"command element not object", "{\"schema\":1,\"baseVersion\":0,\"commands\":[42]}"},
        {"command missing op", "{\"schema\":1,\"baseVersion\":0,\"commands\":[{\"args\":{}}]}"},
        {"command op non-string", "{\"schema\":1,\"baseVersion\":0,\"commands\":[{\"op\":7,\"args\":{}}]}"},
        {"number overflow", "{\"schema\":1,\"baseVersion\":0,\"commands\":[{\"op\":\"set_track_gain\",\"args\":{\"trackId\":\"t1\",\"value\":1e400}}]}"},
    };
    for (const auto& c : cases) {
        fs::remove(outPath);
        const RunResult run = runEditText("cf_error", basePath, c.text, outPath);
        const std::string group = "FR-5 command file errors";
        CHECK_TRUE(group, std::string(c.name) + ": non-zero exit", run.exitCode != 0);
        CHECK_TRUE(group, std::string(c.name) + ": error on stderr", run.err.rfind("error:", 0) == 0);
        CHECK_EQ(group, std::string(c.name) + ": stdout empty", run.out, std::string());
        CHECK_TRUE(group, std::string(c.name) + ": no output file", !fs::exists(outPath));
    }
    // baseVersion mismatch message mentions the versions.
    {
        const RunResult run = runEditText("cf_bv", basePath, "{\"schema\":1,\"baseVersion\":5,\"commands\":[]}", outPath);
        CHECK_TRUE("FR-5 command file errors", "baseVersion mismatch reports version",
                   run.err.find("baseVersion 5") != std::string::npos &&
                       run.err.find("version 0") != std::string::npos);
    }
    // Missing command file / project files give clean errors.
    {
        fs::remove(outPath);
        const fs::path missingCmd = gTmpDir / "does_not_exist_cmds.json";
        fs::remove(missingCmd);
        const RunResult run = runCli({"edit", basePath.string(), missingCmd.string(), outPath.string()});
        CHECK_TRUE("FR-5 command file errors", "missing command file non-zero", run.exitCode != 0);
        CHECK_TRUE("FR-5 command file errors", "missing command file error prefix",
                   run.err.rfind("error:", 0) == 0);
        CHECK_TRUE("FR-5 command file errors", "missing command file no output", !fs::exists(outPath));
        const fs::path missingProj = gTmpDir / "does_not_exist_proj.json";
        fs::remove(missingProj);
        const RunResult run2 = runEdit("missing_proj", missingProj, json::array(), outPath);
        CHECK_TRUE("FR-5 command file errors", "missing project file non-zero", run2.exitCode != 0);
        CHECK_TRUE("FR-5 command file errors", "missing project file error prefix",
                   run2.err.rfind("error:", 0) == 0);
        CHECK_TRUE("FR-5 command file errors", "missing project file no output", !fs::exists(outPath));
    }
    // Unknown top-level/command fields are tolerated.
    {
        fs::remove(outPath);
        const RunResult run = runEditText(
            "cf_unknown_fields", basePath,
            "{\"schema\":1,\"baseVersion\":0,\"extra\":1,\"commands\":[{\"op\":\"add_track\",\"args\":{\"name\":\"X\",\"future\":1},\"note\":\"ok\"}]}",
            outPath);
        CHECK_EQ("FR-5 command file errors", "unknown command-file fields ignored", run.exitCode, 0);
        CHECK_EQ("FR-5 command file errors", "unknown fields summary", run.out,
                 std::string("tracks=3 notes=3 controlEvents=2 created=t10\n"));
    }
    // Invalid project file passed to edit: non-zero, no output.
    {
        const fs::path badProj = gTmpDir / "cf_bad_proj.json";
        writeTextFile(badProj, "{\"format\":\"daw.project\",\"version\":2}");
        fs::remove(outPath);
        const RunResult run = runEdit("bad_proj", badProj, json::array(), outPath);
        CHECK_TRUE("FR-5 command file errors", "invalid project edit non-zero", run.exitCode != 0);
        CHECK_TRUE("FR-5 command file errors", "invalid project edit error prefix",
                   run.err.rfind("error:", 0) == 0);
        CHECK_TRUE("FR-5 command file errors", "invalid project edit no output", !fs::exists(outPath));
    }
}

// ---------- FR-8 real file round trip: testdata/midi/鸟之诗.mid ----------

void testRealMidiFileRoundTrip() {
    const fs::path realMid = fs::current_path() / "testdata" / "midi" / fs::path(u8"鸟之诗.mid");
    if (!fs::exists(realMid)) {
        CHECK_TRUE("FR-8 real file", "testdata/midi/鸟之诗.mid exists (run from repo root)", false);
        return;
    }
    const fs::path json1 = gTmpDir / "real_1.json";
    const fs::path mid2 = gTmpDir / "real_2.mid";
    const fs::path json2 = gTmpDir / "real_2.json";
    const fs::path mid3 = gTmpDir / "real_3.mid";
    const fs::path json3 = gTmpDir / "real_3.json";
    for (const auto& p : {json1, mid2, json2, mid3, json3}) fs::remove(p);

    const RunResult r1 = runCli({"midi2json", realMid.string(), json1.string()});
    CHECK_EQ("FR-8 real file", "midi2json real file exit 0", r1.exitCode, 0);
    CHECK_TRUE("FR-8 real file", "midi2json real file writes JSON", fs::exists(json1));
    CHECK_TRUE("FR-8 real file", "midi2json real file reports counts",
               r1.out.find("tracks=3") != std::string::npos &&
                   r1.out.find("notes=1027") != std::string::npos &&
                   r1.out.find("controlEvents=146") != std::string::npos);
    CHECK_TRUE("FR-8 real file", "midi2json real file warns about dropped meta on stderr",
               r1.err.find("warning:") != std::string::npos);
    if (!fs::exists(json1)) return;
    const std::string text1 = readTextFile(json1);
    const json parsed1 = parseJsonOrNull(text1);
    CHECK_EQ("FR-8 real file", "real file JSON version 5", parsed1.value("version", -1), 5);
    CHECK_EQ("FR-8 real file", "real file three tracks", parsed1["tracks"].size(), 3U);
    CHECK_EQ("FR-8 real file", "real file three clips (one per track)", [&]() {
                 size_t n = 0;
                 for (const auto& t : parsed1["tracks"]) n += t["clips"].size();
                 return n;
             }(), 3U);

    // show exact summary on the real file.
    const RunResult showRun = runCli({"show", json1.string()});
    CHECK_EQ("FR-8 real file", "show real file exit 0", showRun.exitCode, 0);
    CHECK_EQ("FR-8 real file", "show real file exact line", showRun.out,
             std::string("ppq=960 tracks=3 clips=3 notes=1027 controlEvents=146\n"));

    // notes / controls on clips from the real file.
    // Track 1 clip c2: 255 notes, tick-relative, first id n3.
    const RunResult notesC2 = runCli({"notes", json1.string(), "c2"});
    CHECK_EQ("FR-8 real file", "notes c2 exit 0", notesC2.exitCode, 0);
    const json notesC2Parsed = parseJsonOrNull(notesC2.out);
    CHECK_TRUE("FR-8 real file", "notes c2 parses as array", notesC2Parsed.is_array());
    if (notesC2Parsed.is_array() && !notesC2Parsed.empty()) {
        CHECK_EQ("FR-8 real file", "notes c2 count 255", notesC2Parsed.size(), 255U);
        CHECK_EQ("FR-8 real file", "notes c2 first id n3", notesC2Parsed[0].value("id", ""), std::string("n3"));
        CHECK_EQ("FR-8 real file", "notes c2 first pitch 85", notesC2Parsed[0].value("pitch", -1), 85);
        CHECK_EQ("FR-8 real file", "notes c2 relative start 0", notesC2Parsed[0].value("startTick", -1), 0);
    }
    // Track 3 clip c516: 517 notes, 146 controls.
    const RunResult notesC516 = runCli({"notes", json1.string(), "c516"});
    const json notesC516Parsed = parseJsonOrNull(notesC516.out);
    CHECK_EQ("FR-8 real file", "notes c516 count 517",
             notesC516Parsed.is_array() ? notesC516Parsed.size() : 0U, 517U);
    const RunResult controlsC516 = runCli({"controls", json1.string(), "c516"});
    CHECK_EQ("FR-8 real file", "controls c516 exit 0", controlsC516.exitCode, 0);
    const json controlsC516Parsed = parseJsonOrNull(controlsC516.out);
    CHECK_EQ("FR-8 real file", "controls c516 count 146",
             controlsC516Parsed.is_array() ? controlsC516Parsed.size() : 0U, 146U);
    if (controlsC516Parsed.is_array() && !controlsC516Parsed.empty()) {
        CHECK_EQ("FR-8 real file", "controls c516 first id e1034", controlsC516Parsed[0].value("id", ""), std::string("e1034"));
        CHECK_EQ("FR-8 real file", "controls c516 first is CC64 127", controlsC516Parsed[0].value("number", -1), 64);
    }
    // Unknown clip id on the real file.
    const RunResult unknownClip = runCli({"notes", json1.string(), "nope"});
    CHECK_TRUE("FR-8 real file", "notes unknown clip on real file non-zero", unknownClip.exitCode != 0);
    CHECK_EQ("FR-8 real file", "notes unknown clip on real file exact error", unknownClip.err,
             std::string("error: clip 'nope' does not exist\n"));

    // midi2json -> json2midi -> midi2json: v2 text stable.
    const RunResult r2 = runCli({"json2midi", json1.string(), mid2.string()});
    CHECK_EQ("FR-8 real file", "json2midi real file exit 0", r2.exitCode, 0);
    const RunResult r3 = runCli({"midi2json", mid2.string(), json2.string()});
    CHECK_EQ("FR-8 real file", "midi2json #2 real file exit 0", r3.exitCode, 0);
    CHECK_EQ("FR-8 real file", "real file round-trip v2 text identical",
             fs::exists(json2) ? readTextFile(json2) : std::string("<missing>"), text1);

    // Second round: text and MIDI bytes stable and deterministic.
    const RunResult r4 = runCli({"json2midi", json2.string(), mid3.string()});
    const RunResult r5 = runCli({"midi2json", mid3.string(), json3.string()});
    CHECK_EQ("FR-8 real file", "second round export exit 0", r4.exitCode, 0);
    CHECK_EQ("FR-8 real file", "second round import exit 0", r5.exitCode, 0);
    CHECK_EQ("FR-8 real file", "second round v2 text identical",
             fs::exists(json3) ? readTextFile(json3) : std::string("<missing>"), text1);
    CHECK_EQ("FR-8 real file", "exported MIDI deterministic",
             fs::exists(mid3) ? readTextFile(mid3) : std::string("<missing>"),
             fs::exists(mid2) ? readTextFile(mid2) : std::string("<missing>"));

    // edit with empty batch on the real file reproduces byte-identical JSON (canonical serialization).
    const fs::path editOut = gTmpDir / "real_edit.json";
    fs::remove(editOut);
    const RunResult editRun = runEdit("real_edit", json1, json::array(), editOut);
    CHECK_EQ("FR-8 real file", "edit empty batch on real file exit 0", editRun.exitCode, 0);
    CHECK_EQ("FR-8 real file", "edit real file summary", editRun.out,
             std::string("tracks=3 notes=1027 controlEvents=146 created=\n"));
    CHECK_EQ("FR-8 real file", "edit real file output canonical identical",
             fs::exists(editOut) ? readTextFile(editOut) : std::string("<missing>"), text1);
}

// ---------- CLI usage/count tests ----------

void testUsageErrors() {
    struct Case {
        const char* name;
        std::vector<std::string> args;
    };
    const std::vector<Case> cases = {
        {"no args", {}},
        {"unknown command", {"bogus", "a", "b"}},
        {"midi2json missing args", {"midi2json"}},
        {"midi2json one arg", {"midi2json", "in.mid"}},
        {"midi2json too many args", {"midi2json", "a", "b", "c"}},
        {"json2midi missing args", {"json2midi"}},
        {"json2midi one arg", {"json2midi", "in.json"}},
        {"json2midi too many args", {"json2midi", "a", "b", "c"}},
        {"show missing args", {"show"}},
        {"show too many args", {"show", "a", "b"}},
        {"notes missing args", {"notes"}},
        {"notes one arg", {"notes", "a"}},
        {"notes too many args", {"notes", "a", "b", "c"}},
        {"controls missing args", {"controls"}},
        {"controls one arg", {"controls", "a"}},
        {"controls too many args", {"controls", "a", "b", "c"}},
        {"edit missing args", {"edit"}},
        {"edit one arg", {"edit", "a"}},
        {"edit two args", {"edit", "a", "b"}},
        {"edit too many args", {"edit", "a", "b", "c", "d"}},
    };
    for (const auto& c : cases) {
        const RunResult run = runCli(c.args);
        CHECK_TRUE("FR-5 usage", std::string(c.name) + ": non-zero exit", run.exitCode != 0);
        CHECK_TRUE("FR-5 usage", std::string(c.name) + ": error on stderr", !run.err.empty());
        CHECK_EQ("FR-5 usage", std::string(c.name) + ": stdout empty", run.out, std::string());
    }
}

void testSuccessfulCliReportsCounts() {
    const Bytes file = makeRichMidi();
    const fs::path inMid = gTmpDir / "counts.mid";
    const fs::path outJson = gTmpDir / "counts.json";
    fs::remove(outJson);
    writeBytesFile(inMid, file);
    const RunResult run = runCli({"midi2json", inMid.string(), outJson.string()});
    CHECK_EQ("FR-5 CLI", "midi2json exit 0", run.exitCode, 0);
    CHECK_EQ("FR-5 CLI", "midi2json exact stdout",
             run.out, std::string("tracks=2 notes=4 controlEvents=8\nsaved: ") + outJson.string() + "\n");
    CHECK_TRUE("FR-5 CLI", "midi2json warnings on stderr",
               run.err.find("warning:") != std::string::npos);

    // json2midi prints the same counts.
    const fs::path outMid = gTmpDir / "counts_mid_out.mid";
    fs::remove(outMid);
    const RunResult run2 = runCli({"json2midi", outJson.string(), outMid.string()});
    CHECK_EQ("FR-5 CLI", "json2midi exit 0", run2.exitCode, 0);
    CHECK_EQ("FR-5 CLI", "json2midi exact stdout",
             run2.out, std::string("tracks=2 notes=4 controlEvents=8\nsaved: ") + outMid.string() + "\n");
    CHECK_EQ("FR-5 CLI", "json2midi v2 input has no migration notice", run2.err, std::string());

    // show on the imported project.
    const RunResult showRun = runCli({"show", outJson.string()});
    CHECK_EQ("FR-5 show", "show counts project", showRun.out,
             std::string("ppq=960 tracks=2 clips=2 notes=4 controlEvents=8\n"));
}

// ---------- FR-1/FR-2 additional v2 expectations ----------

void testImportIdAssignmentOrder() {
    // Two notes at same tick (pitch 60 and 64) and two controls (CC7 and program 2): IDs are
    // assigned after canonical ordering: t1 c2 n3(60) n4(64) e5(CC7) e6(program).
    Bytes track;
    addMeta(track, 0, 0x03, ascii("Ids"));
    addEvent(track, 0, channelMessage(0xC0, 2));
    addEvent(track, 0, channelMessage(0xB0, 7, 100));
    addEvent(track, 0, channelMessage(0x90, 64, 80));
    addEvent(track, 0, channelMessage(0x90, 60, 100));
    addEvent(track, 100, channelMessage(0x80, 60, 0));
    addEvent(track, 0, channelMessage(0x80, 64, 0));
    addEndOfTrack(track, 0);
    const fs::path jsonPath = gTmpDir / "ids_order.json";
    const json project = midiToJson("ids_order", smf(0, 480, {track}));
    CHECK_TRUE("FR-2 ids", "ids project parsed", project.is_object());
    if (!project.is_object()) return;
    CHECK_EQ("FR-2 ids", "nextId after ids project", project.value("nextId", -1), 7);
    CHECK_EQ("FR-2 ids", "track id t1", project["tracks"][0].value("id", ""), std::string("t1"));
    const json* clip = firstClipOfTrack(project, "Ids");
    CHECK_TRUE("FR-2 ids", "ids clip present", clip != nullptr);
    if (!clip) return;
    CHECK_EQ("FR-2 ids", "clip id c2", clip->value("id", ""), std::string("c2"));
    CHECK_EQ("FR-2 ids", "clip length", clip->value("lengthTicks", -1), 200);
    std::vector<std::string> noteIds;
    for (const auto& n : (*clip)["notes"]) noteIds.push_back(n.value("id", ""));
    CHECK_EQ("FR-2 ids", "notes canonical ids n3 n4", noteIds, (std::vector<std::string>{"n3", "n4"}));
    std::vector<std::string> controlIds;
    for (const auto& e : (*clip)["controlEvents"]) controlIds.push_back(e.value("id", ""));
    CHECK_EQ("FR-2 ids", "controls canonical ids e5 e6", controlIds, (std::vector<std::string>{"e5", "e6"}));
    CHECK_EQ("FR-2 ids", "note n3 is pitch 60 (canonical order)", (*clip)["notes"][0].value("pitch", -1), 60);
    CHECK_EQ("FR-2 ids", "control e5 is control_change (type order)", (*clip)["controlEvents"][0].value("type", ""), std::string("control_change"));

    // Multi-track ID order: t, c, n..., e... per track.
    Bytes trackA;
    addMeta(trackA, 0, 0x03, ascii("A"));
    addEvent(trackA, 200, channelMessage(0xB0, 7, 100));
    addEvent(trackA, 100, channelMessage(0x90, 60, 100));
    addEvent(trackA, 100, channelMessage(0x80, 60, 0));
    addEvent(trackA, 0, channelMessage(0x90, 62, 80));
    addEvent(trackA, 100, channelMessage(0x80, 62, 0));
    addEndOfTrack(trackA, 0);
    Bytes trackB;
    addMeta(trackB, 0, 0x03, ascii("B"));
    addEvent(trackB, 0, channelMessage(0x92, 36, 90));
    addEvent(trackB, 100, channelMessage(0x82, 36, 0));
    addEndOfTrack(trackB, 0);
    const json multi = midiToJson("ids_multi", smf(1, 480, {trackA, trackB}));
    CHECK_TRUE("FR-2 ids", "ids_multi parsed", multi.is_object());
    if (!multi.is_object()) return;
    CHECK_EQ("FR-2 ids", "ids_multi nextId", multi.value("nextId", -1), 9);
    // Track A: t1, c2 (start 400), n3, n4, e5; Track B: t6, c7, n8. Next free sequence: 9.
    CHECK_EQ("FR-2 ids", "multi track A id", multi["tracks"][0].value("id", ""), std::string("t1"));
    CHECK_EQ("FR-2 ids", "multi clip A id", multi["tracks"][0]["clips"][0].value("id", ""), std::string("c2"));
    CHECK_EQ("FR-2 ids", "multi track A note 1 id", multi["tracks"][0]["clips"][0]["notes"][0].value("id", ""), std::string("n3"));
    CHECK_EQ("FR-2 ids", "multi track A note 2 id", multi["tracks"][0]["clips"][0]["notes"][1].value("id", ""), std::string("n4"));
    CHECK_EQ("FR-2 ids", "multi track A control id", multi["tracks"][0]["clips"][0]["controlEvents"][0].value("id", ""), std::string("e5"));
    CHECK_EQ("FR-2 ids", "multi track B id", multi["tracks"][1].value("id", ""), std::string("t6"));
    CHECK_EQ("FR-2 ids", "multi clip B id", multi["tracks"][1]["clips"][0].value("id", ""), std::string("c7"));
    CHECK_EQ("FR-2 ids", "multi track B note id", multi["tracks"][1]["clips"][0]["notes"][0].value("id", ""), std::string("n8"));

    // Clip startTick = earliest event absolute tick, not 0; all events relative to it.
    Bytes late;
    addMeta(late, 0, 0x03, ascii("Late"));
    addEvent(late, 100, channelMessage(0xB0, 7, 100));   // control at source 100 -> 200 project
    addEvent(late, 100, channelMessage(0x90, 60, 100));  // note at 200 -> 400 project, dur 100->200
    addEvent(late, 100, channelMessage(0x80, 60, 0));    // off at 300 -> 600
    addEndOfTrack(late, 0);
    const json lateProject = midiToJson("late_clip", smf(0, 480, {late}));
    CHECK_TRUE("FR-2 clip", "late clip project parsed", lateProject.is_object());
    if (!lateProject.is_object()) return;
    const json* lateClip = firstClipOfTrack(lateProject, "Late");
    CHECK_TRUE("FR-2 clip", "late clip exists", lateClip != nullptr);
    if (lateClip) {
        CHECK_EQ("FR-2 clip", "late clip starts at earliest event 200", lateClip->value("startTick", -1), 200);
        CHECK_EQ("FR-2 clip", "late clip length = max end - start = 400", lateClip->value("lengthTicks", -1), 400);
        CHECK_EQ("FR-2 clip", "late note relative tick 200", (*lateClip)["notes"][0].value("startTick", -1), 200);
        CHECK_EQ("FR-2 clip", "late control relative tick 0", (*lateClip)["controlEvents"][0].value("tick", -1), 0);
    }
}

void testExportAbsoluteTicksAndSameTickPriority() {
    // Export converts clip-relative ticks back to absolute ticks and writes events at the
    // same absolute tick in the order: meta/name -> control -> NoteOn -> NoteOff.
    const std::string prio =
        "{"
        "\"format\":\"daw.project\",\"version\":2,\"ppq\":960,\"nextId\":6,"
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],\"keySignatures\":[],"
        "\"tracks\":[{"
        "\"id\":\"t1\",\"name\":\"Prio\",\"channel\":0,\"gain\":1.0,\"pan\":0.0,\"mute\":false,\"solo\":false,"
        "\"route\":\"master\",\"instrument\":{\"id\":\"builtin.synth\",\"preset\":\"default\"},"
        "\"clips\":[{\"id\":\"c2\",\"startTick\":480,\"lengthTicks\":480,"
        "\"notes\":["
        "{\"id\":\"n3\",\"pitch\":62,\"velocity\":80,\"channel\":0,\"startTick\":0,\"durationTicks\":480},"
        "{\"id\":\"n4\",\"pitch\":64,\"velocity\":70,\"channel\":0,\"startTick\":480,\"durationTicks\":0}],"
        "\"controlEvents\":[{\"id\":\"e5\",\"tick\":480,\"type\":\"control_change\",\"channel\":0,\"number\":7,\"value\":100}]}],"
        "\"automation\":[]}]"
        "}";
    const fs::path inJson = gTmpDir / "prio.json";
    const fs::path mid = gTmpDir / "prio.mid";
    const fs::path backJson = gTmpDir / "prio_back.json";
    fs::remove(mid);
    fs::remove(backJson);
    writeTextFile(inJson, prio);
    const RunResult exp = runCli({"json2midi", inJson.string(), mid.string()});
    CHECK_EQ("FR-4 export", "priority project json2midi exit 0", exp.exitCode, 0);
    CHECK_TRUE("FR-4 export", "priority MIDI written", fs::exists(mid));
    if (!fs::exists(mid)) return;
    const std::string bytesText = readTextFile(mid);
    const std::string byteHex = [&]() {
        static const char* kHex = "0123456789abcdef";
        std::string out;
        for (unsigned char ch : bytesText) {
            out.push_back(kHex[ch >> 4]);
            out.push_back(kHex[ch & 0x0F]);
        }
        return out;
    }();
    // Absolute tick 480 = delta 0x83 0x60 from tick 0: NoteOn62 at abs 480, NoteOff62 + control + NoteOn64 + NoteOff64 at abs 960.
    const std::string expectedTrack =
        "4d54726b00000031"                        // MTrk len 0x31
        "00ff510307a120"                          // tempo 500000 @0
        "00ff580404021808"                        // 4/4 @0
        "00ff03045072696f"                        // track name "Prio" @0
        "8360" "903e50"                            // delta 480: NoteOn 62 vel 80 @abs 480
        "8360" "b00764"                            // delta 480: CC7=100 @abs 960 (control before notes)
        "00" "904046"                              // NoteOn 64 vel 70 @abs 960
        "00" "803e00"                              // NoteOff 62 @abs 960 (NoteOff after NoteOn)
        "00" "804000"                              // NoteOff 64 @abs 960
        "00ff2f00";                                // end of track
    CHECK_TRUE("FR-4 export", "exported MIDI track bytes encode absolute ticks and same-tick priority",
               byteHex.find(expectedTrack) != std::string::npos);
    const RunResult back = runCli({"midi2json", mid.string(), backJson.string()});
    CHECK_EQ("FR-4 export", "priority MIDI re-import exit 0", back.exitCode, 0);
    const json backParsed = parseJsonOrNull(fs::exists(backJson) ? readTextFile(backJson) : "");
    CHECK_TRUE("FR-4 export", "priority re-import has two notes", backParsed["tracks"][0]["clips"][0]["notes"].size() == 2U);
    if (backParsed.is_object() && backParsed["tracks"][0]["clips"][0]["notes"].size() == 2U) {
        const json& clip = backParsed["tracks"][0]["clips"][0];
        CHECK_EQ("FR-4 export", "re-import clip starts at abs 480", clip.value("startTick", -1), 480);
        CHECK_EQ("FR-4 export", "re-import zero-pitch-62 keeps identity (rel 0 dur 480)",
                 clip["notes"][0].value("pitch", -1), 62);
        CHECK_EQ("FR-4 export", "re-import zero-duration note 64 rel 480",
                 clip["notes"][1].value("startTick", -1), 480);
        CHECK_EQ("FR-4 export", "re-import zero-duration note 64 dur 0",
                 clip["notes"][1].value("durationTicks", -1), 0);
        CHECK_EQ("FR-4 export", "re-import zero-duration note survives (pairing NoteOn before NoteOff)",
                 clip["notes"][1].value("id", ""), std::string("n4"));
    }

    // Multi-clip / multi-track export: every clip maps to absolute ticks.
    const std::string multiClip =
        "{\"format\":\"daw.project\",\"version\":2,\"ppq\":960,\"nextId\":9,"
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],\"keySignatures\":[],"
        "\"tracks\":[{\"id\":\"t1\",\"name\":\"A\",\"channel\":0,\"gain\":1.0,\"pan\":0.0,\"mute\":false,\"solo\":false,"
        "\"route\":\"master\",\"instrument\":{\"id\":\"builtin.synth\",\"preset\":\"default\"},"
        "\"clips\":["
        "{\"id\":\"c2\",\"startTick\":1000,\"lengthTicks\":100,\"notes\":[{\"id\":\"n3\",\"pitch\":60,\"velocity\":100,\"channel\":0,\"startTick\":0,\"durationTicks\":100}],\"controlEvents\":[]},"
        "{\"id\":\"c4\",\"startTick\":2000,\"lengthTicks\":100,\"notes\":[{\"id\":\"n5\",\"pitch\":62,\"velocity\":100,\"channel\":0,\"startTick\":50,\"durationTicks\":50}],\"controlEvents\":[]}],"
        "\"automation\":[]},"
        "{\"id\":\"t6\",\"name\":\"B\",\"channel\":0,\"gain\":1.0,\"pan\":0.0,\"mute\":false,\"solo\":false,"
        "\"route\":\"master\",\"instrument\":{\"id\":\"builtin.synth\",\"preset\":\"default\"},"
        "\"clips\":[{\"id\":\"c7\",\"startTick\":300,\"lengthTicks\":100,\"notes\":[{\"id\":\"n8\",\"pitch\":36,\"velocity\":90,\"channel\":2,\"startTick\":0,\"durationTicks\":100}],\"controlEvents\":[]}],"
        "\"automation\":[]}]}";
    const fs::path mcJson = gTmpDir / "mc.json";
    const fs::path mcMid = gTmpDir / "mc.mid";
    const fs::path mcBack = gTmpDir / "mc_back.json";
    writeTextFile(mcJson, multiClip);
    fs::remove(mcMid);
    fs::remove(mcBack);
    const RunResult mcExp = runCli({"json2midi", mcJson.string(), mcMid.string()});
    CHECK_EQ("FR-4 export", "multi-clip export exit 0", mcExp.exitCode, 0);
    const RunResult mcImp = runCli({"midi2json", mcMid.string(), mcBack.string()});
    CHECK_EQ("FR-4 export", "multi-clip re-import exit 0", mcImp.exitCode, 0);
    const json mcBackParsed = parseJsonOrNull(fs::exists(mcBack) ? readTextFile(mcBack) : "");
    if (mcBackParsed.is_object() && mcBackParsed["tracks"].size() == 2U) {
        // A: notes at abs 1000-1100 and 2050-2100 -> re-imported into one clip starting 1000,
        // note 2 relative 1050.
        const json& aClip = mcBackParsed["tracks"][0]["clips"][0];
        CHECK_EQ("FR-4 export", "multi-clip track A clip start min abs 1000", aClip.value("startTick", -1), 1000);
        CHECK_EQ("FR-4 export", "multi-clip track A clip length 1100", aClip.value("lengthTicks", -1), 1100);
        if (aClip["notes"].size() == 2U) {
            CHECK_EQ("FR-4 export", "multi-clip second note relative 1050", aClip["notes"][1].value("startTick", -1), 1050);
        } else {
            CHECK_TRUE("FR-4 export", "multi-clip track A has 2 notes", false);
        }
        CHECK_EQ("FR-4 export", "multi-clip track B clip start 300", mcBackParsed["tracks"][1]["clips"][0].value("startTick", -1), 300);
    } else {
        CHECK_TRUE("FR-4 export", "multi-clip re-import parses with 2 tracks", false);
    }
}

void testMidiImportExportRoundTripStability() {
    // Build a MIDI with multiple channels, timeline, notes, and controls; check v2 text stability
    // across MIDI -> JSON -> MIDI -> JSON as well as single clip per track and relative ticks.
    Bytes conductor;
    addMeta(conductor, 0, 0x03, ascii("Conductor"));
    addTempo(conductor, 0, 600000);
    addTimeSig(conductor, 0, 3, 2);
    addEndOfTrack(conductor, 0);

    Bytes lead;
    addMeta(lead, 0, 0x03, ascii("Lead"));
    addEvent(lead, 200, channelMessage(0xB0, 7, 100));
    addEvent(lead, 100, channelMessage(0x90, 60, 100));
    addEvent(lead, 100, channelMessage(0x80, 60, 0));
    addEvent(lead, 0, channelMessage(0x90, 64, 90));
    addEvent(lead, 0, channelMessage(0xB0, 7, 90));
    addEvent(lead, 50, channelMessage(0x80, 64, 0));
    addEndOfTrack(lead, 0);

    Bytes bass;
    addMeta(bass, 0, 0x03, ascii("Bass"));
    addEvent(bass, 0, channelMessage(0x92, 36, 90));
    addEvent(bass, 100, channelMessage(0xC2, 5));
    addEvent(bass, 380, channelMessage(0x82, 36, 0));
    addEndOfTrack(bass, 0);

    const Bytes source = smf(1, 480, {conductor, lead, bass});
    const fs::path inMid = gTmpDir / "stab_1.mid";
    const fs::path j1 = gTmpDir / "stab_1.json";
    const fs::path m2 = gTmpDir / "stab_2.mid";
    const fs::path j2 = gTmpDir / "stab_2.json";
    for (const auto& p : {j1, m2, j2}) fs::remove(p);
    writeBytesFile(inMid, source);

    const RunResult r1 = runCli({"midi2json", inMid.string(), j1.string()});
    CHECK_EQ("FR-8 stability", "midi2json #1 exit 0", r1.exitCode, 0);
    CHECK_EQ("FR-8 stability", "midi2json #1 counts", r1.out.substr(0, r1.out.find('\n')),
             std::string("tracks=2 notes=3 controlEvents=3"));
    const json parsed = parseJsonOrNull(fs::exists(j1) ? readTextFile(j1) : "");
    CHECK_EQ("FR-8 stability", "project version 5", parsed.value("version", -1), 5);
    CHECK_EQ("FR-8 stability", "nextId = 11", parsed.value("nextId", -1), 11);
    if (parsed.is_object() && parsed["tracks"].size() == 2U) {
        const json* leadClip = firstClipOfTrack(parsed, "Lead");
        if (leadClip) {
            CHECK_EQ("FR-8 stability", "lead clip start 400 (earliest event is the control at project tick 400)", leadClip->value("startTick", -1), 400);
            CHECK_EQ("FR-8 stability", "lead clip length 500", leadClip->value("lengthTicks", -1), 500);
            CHECK_EQ("FR-8 stability", "lead has 2 notes", (*leadClip)["notes"].size(), 2U);
            CHECK_EQ("FR-8 stability", "lead has 2 controls", (*leadClip)["controlEvents"].size(), 2U);
            if ((*leadClip)["notes"].size() == 2U) {
                CHECK_EQ("FR-8 stability", "lead first note relative 200", (*leadClip)["notes"][0].value("startTick", -1), 200);
                CHECK_EQ("FR-8 stability", "lead second note relative 400", (*leadClip)["notes"][1].value("startTick", -1), 400);
            }
        }
        const json* bassClip = firstClipOfTrack(parsed, "Bass");
        if (bassClip) {
            CHECK_EQ("FR-8 stability", "bass clip start 0", bassClip->value("startTick", -1), 0);
            CHECK_EQ("FR-8 stability", "bass control relative 200", (*bassClip)["controlEvents"][0].value("tick", -1), 200);
            CHECK_EQ("FR-8 stability", "bass clip length 960", bassClip->value("lengthTicks", -1), 960);
        }
    }
    const RunResult r2 = runCli({"json2midi", j1.string(), m2.string()});
    CHECK_EQ("FR-8 stability", "json2midi exit 0", r2.exitCode, 0);
    const RunResult r3 = runCli({"midi2json", m2.string(), j2.string()});
    CHECK_EQ("FR-8 stability", "midi2json #2 exit 0", r3.exitCode, 0);
    const std::string text1 = fs::exists(j1) ? readTextFile(j1) : std::string("<missing>");
    const std::string text2 = fs::exists(j2) ? readTextFile(j2) : std::string("<missing>");
    CHECK_EQ("FR-8 stability", "round-trip JSON text identical", text2, text1);
    CHECK_EQ("FR-8 stability", "re-import semantic equality", parseJsonOrNull(text2), parseJsonOrNull(text1));
}
// ---------- v0.3.0 offline engine: CLI `render` (black box: project.json -> WAV) ----------

using WavBytes = std::vector<std::uint8_t>;

std::uint16_t readLe16(const WavBytes& data, std::size_t offset) {
    return static_cast<std::uint16_t>(data[offset]) |
           static_cast<std::uint16_t>(static_cast<std::uint16_t>(data[offset + 1]) << 8);
}

std::uint32_t readLe32(const WavBytes& data, std::size_t offset) {
    return static_cast<std::uint32_t>(data[offset]) |
           (static_cast<std::uint32_t>(data[offset + 1]) << 8) |
           (static_cast<std::uint32_t>(data[offset + 2]) << 16) |
           (static_cast<std::uint32_t>(data[offset + 3]) << 24);
}

std::string tagAt(const WavBytes& data, std::size_t offset) {
    return std::string(data.begin() + static_cast<std::ptrdiff_t>(offset),
                       data.begin() + static_cast<std::ptrdiff_t>(offset + 4));
}

void appendLe16(WavBytes& out, std::uint16_t value) {
    out.push_back(static_cast<std::uint8_t>(value & 0xFF));
    out.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFF));
}

void appendLe32(WavBytes& out, std::uint32_t value) {
    out.push_back(static_cast<std::uint8_t>(value & 0xFF));
    out.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFF));
    out.push_back(static_cast<std::uint8_t>((value >> 16) & 0xFF));
    out.push_back(static_cast<std::uint8_t>((value >> 24) & 0xFF));
}

// Writes a minimal 16-bit PCM stereo 48 kHz WAV (44-byte RIFF/fmt/data header) for audio source
// fixtures; frames are interleaved (left, right) pairs of int16 sample values.
void writePcmWav(const fs::path& path, const std::vector<std::pair<std::int16_t, std::int16_t>>& frames) {
    WavBytes out;
    const auto tag = [&out](const char* text) {
        for (const char* p = text; *p != '\0'; ++p) out.push_back(static_cast<std::uint8_t>(*p));
    };
    const std::uint32_t dataBytes = static_cast<std::uint32_t>(frames.size() * 4);
    tag("RIFF");
    appendLe32(out, 36 + dataBytes);
    tag("WAVE");
    tag("fmt ");
    appendLe32(out, 16);
    appendLe16(out, 1);
    appendLe16(out, 2);
    appendLe32(out, 48000);
    appendLe32(out, 48000 * 4);
    appendLe16(out, 4);
    appendLe16(out, 16);
    tag("data");
    appendLe32(out, dataBytes);
    for (const auto& [left, right] : frames) {
        appendLe16(out, static_cast<std::uint16_t>(left));
        appendLe16(out, static_cast<std::uint16_t>(right));
    }
    writeBytesFile(path, out);
}

struct WavInfo {
    bool valid = false;
    std::uint32_t riffSize = 0;
    std::uint16_t audioFormat = 0;
    std::uint16_t channels = 0;
    std::uint32_t sampleRate = 0;
    std::uint32_t byteRate = 0;
    std::uint16_t blockAlign = 0;
    std::uint16_t bitsPerSample = 0;
    std::uint32_t dataLength = 0;
    std::uint32_t frameCount = 0;
    std::vector<std::int16_t> left;
    std::vector<std::int16_t> right;
};

WavInfo parseWav(const WavBytes& bytes) {
    WavInfo info;
    if (bytes.size() < 44) return info;
    if (tagAt(bytes, 0) != "RIFF" || tagAt(bytes, 8) != "WAVE" ||
        tagAt(bytes, 12) != "fmt " || tagAt(bytes, 36) != "data") {
        return info;
    }
    if (readLe32(bytes, 16) != 16) return info;
    info.riffSize = readLe32(bytes, 4);
    info.audioFormat = readLe16(bytes, 20);
    info.channels = readLe16(bytes, 22);
    info.sampleRate = readLe32(bytes, 24);
    info.byteRate = readLe32(bytes, 28);
    info.blockAlign = readLe16(bytes, 32);
    info.bitsPerSample = readLe16(bytes, 34);
    info.dataLength = readLe32(bytes, 40);
    if (info.channels != 2 || info.bitsPerSample != 16) return info;
    if (info.dataLength != bytes.size() - 44) return info;
    info.frameCount = info.dataLength / 4;
    info.left.resize(info.frameCount);
    info.right.resize(info.frameCount);
    for (std::uint32_t frame = 0; frame < info.frameCount; ++frame) {
        const std::size_t offset = 44 + static_cast<std::size_t>(frame) * 4;
        info.left[frame] = static_cast<std::int16_t>(readLe16(bytes, offset));
        info.right[frame] = static_cast<std::int16_t>(readLe16(bytes, offset + 2));
    }
    info.valid = true;
    return info;
}

int maxAbsLeft(const WavInfo& wav) {
    int best = 0;
    for (std::int16_t value : wav.left) {
        const int magnitude = value < 0 ? -static_cast<int>(value) : static_cast<int>(value);
        if (magnitude > best) best = magnitude;
    }
    return best;
}

int maxAbsRight(const WavInfo& wav) {
    int best = 0;
    for (std::int16_t value : wav.right) {
        const int magnitude = value < 0 ? -static_cast<int>(value) : static_cast<int>(value);
        if (magnitude > best) best = magnitude;
    }
    return best;
}

bool allSilent(const WavInfo& wav) {
    for (std::int16_t value : wav.left) {
        if (value != 0) return false;
    }
    for (std::int16_t value : wav.right) {
        if (value != 0) return false;
    }
    return true;
}

int firstNonZeroLeft(const WavInfo& wav) {
    for (std::size_t i = 0; i < wav.left.size(); ++i) {
        if (wav.left[i] != 0) return static_cast<int>(i);
    }
    return -1;
}

// Independent tick -> sample conversion per docs/data-models.md 9.5 (long double seconds, llround),
// written inside the suite without linking core.
std::int64_t expectedSampleForTick(std::int64_t tick, int ppq, int sampleRate,
                                   const std::vector<std::pair<std::int64_t, int>>& tempos) {
    long double seconds = 0.0L;
    std::int64_t segmentTick = 0;
    int microsPerQuarter = 500000;
    for (std::size_t i = 0; i < tempos.size(); ++i) {
        const std::int64_t eventTick = tempos[i].first;
        if (i == 0) {
            segmentTick = eventTick;
            microsPerQuarter = tempos[i].second;
            continue;
        }
        if (eventTick > tick) break;
        seconds += static_cast<long double>(eventTick - segmentTick) *
                   static_cast<long double>(microsPerQuarter) /
                   (static_cast<long double>(ppq) * 1000000.0L);
        segmentTick = eventTick;
        microsPerQuarter = tempos[i].second;
    }
    if (tick > segmentTick) {
        seconds += static_cast<long double>(tick - segmentTick) *
                   static_cast<long double>(microsPerQuarter) /
                   (static_cast<long double>(ppq) * 1000000.0L);
    }
    long double frames = seconds * static_cast<long double>(sampleRate);
    return static_cast<std::int64_t>(frames >= 0 ? frames + 0.5L : frames - 0.5L);
}

// A minimal v5 project JSON with one or more tracks supplied by the caller.
json v2Project(const json& tracks, const json& tempoMap = json::array(),
               const json& timeSignatures = json::array()) {
    json project;
    project["format"] = "daw.project";
    project["version"] = 5;
    project["ppq"] = 960;
    project["nextId"] = 1000;
    project["tempoMap"] = tempoMap.empty()
        ? json::array({{{"tick", 0}, {"microsecondsPerQuarter", 500000}}})
        : tempoMap;
    project["timeSignatures"] = timeSignatures.empty()
        ? json::array({{{"tick", 0}, {"numerator", 4}, {"denominator", 4}}})
        : timeSignatures;
    project["keySignatures"] = json::array();
    project["markers"] = json::array();
    project["audioSources"] = json::array();
    project["tracks"] = tracks;
    return project;
}

json v2Note(const std::string& id, int pitch, int velocity, std::int64_t startTick,
            std::int64_t durationTicks, int channel = 0) {
    return json{{"id", id}, {"pitch", pitch}, {"velocity", velocity}, {"channel", channel},
                {"startTick", startTick}, {"durationTicks", durationTicks}};
}

json v2Track(const std::string& id, const json& clips, double gain = 1.0, double pan = 0.0,
             bool mute = false, bool solo = false, const std::string& instrumentId = "builtin.synth",
             const std::string& preset = "default", const json& automation = json::array()) {
    return json{{"id", id}, {"name", id}, {"channel", 0}, {"gain", gain}, {"pan", pan},
                {"mute", mute}, {"solo", solo}, {"route", "master"},
                {"instrument", {{"id", instrumentId}, {"preset", preset}}},
                {"effects", json::array()}, {"clips", clips}, {"automation", automation}};
}

json v2Clip(const std::string& id, std::int64_t startTick, std::int64_t lengthTicks,
            const json& notes) {
    return json{{"id", id}, {"startTick", startTick}, {"lengthTicks", lengthTicks},
                {"notes", notes}, {"controlEvents", json::array()},
                {"kind", "midi"}, {"sourceId", ""}, {"sourceOffsetTicks", 0},
                {"gain", 1.0}, {"fadeInTicks", 0}, {"fadeOutTicks", 0},
                {"loopEnabled", false}, {"loopTicks", 0}};
}

json v2Lane(const std::string& id, const std::string& parameter,
            const std::vector<std::pair<std::int64_t, double>>& points) {
    json pointArray = json::array();
    for (const auto& point : points) {
        pointArray.push_back(json{{"tick", point.first}, {"value", point.second}});
    }
    return json{{"id", id}, {"parameter", parameter}, {"points", pointArray}};
}

struct RenderFile {
    fs::path wavPath;
    RunResult run;
    WavBytes bytes;
    WavInfo wav;
};

// Writes projectText to a temp file and runs `daw_cli render <json> <wav>`.
RenderFile renderProjectText(const std::string& name, const std::string& projectText) {
    RenderFile out;
    out.wavPath = gTmpDir / (name + ".wav");
    fs::remove(out.wavPath);
    const fs::path jsonPath = gTmpDir / (name + ".json");
    writeTextFile(jsonPath, projectText);
    out.run = runCli({"render", jsonPath.string(), out.wavPath.string()});
    if (fs::exists(out.wavPath)) {
        out.bytes = readBytesFile(out.wavPath);
        out.wav = parseWav(out.bytes);
    }
    return out;
}

RenderFile renderProject(const std::string& name, const json& project) {
    return renderProjectText(name, project.dump());
}

// The example project from docs/data-models.md 9.6: 120 BPM, PPQ 960, 48 kHz, one track gain 1 pan 0,
// one clip start 0 length 960 with Note pitch 60 velocity 100 channel 0 start 0 duration 480.
json dataModelExampleProject() {
    const json notes = json::array({v2Note("n3", 60, 100, 0, 480, 0)});
    return v2Project(json::array({v2Track("t1", json::array({v2Clip("c2", 0, 960, notes)}))}));
}

void testRenderExampleWavHeaderAndSummary() {
    const RenderFile rendered = renderProject("v3_example", dataModelExampleProject());
    CHECK_EQ("v0.3 render example", "render exit 0", rendered.run.exitCode, 0);
    CHECK_EQ("v0.3 render example", "render stderr empty", rendered.run.err, std::string());
    CHECK_EQ("v0.3 render example", "render exact summary line", rendered.run.out,
             std::string("rendered: sampleRate=48000 channels=2 frames=14400 duration=0.300s\n"));
    CHECK_EQ("v0.3 render example", "WAV file length 57644", rendered.bytes.size(), static_cast<std::size_t>(57644));
    CHECK_TRUE("v0.3 render example", "WAV parses as 16-bit stereo RIFF", rendered.wav.valid);
    if (!rendered.wav.valid) return;

    CHECK_EQ("v0.3 WAV header", "RIFF tag", tagAt(rendered.bytes, 0), std::string("RIFF"));
    CHECK_EQ("v0.3 WAV header", "RIFF chunk size = file length - 8", readLe32(rendered.bytes, 4), 57636U);
    CHECK_EQ("v0.3 WAV header", "WAVE tag", tagAt(rendered.bytes, 8), std::string("WAVE"));
    CHECK_EQ("v0.3 WAV header", "fmt tag", tagAt(rendered.bytes, 12), std::string("fmt "));
    CHECK_EQ("v0.3 WAV header", "fmt chunk size 16", readLe32(rendered.bytes, 16), 16U);
    CHECK_EQ("v0.3 WAV header", "audio format PCM 1", readLe16(rendered.bytes, 20), static_cast<std::uint16_t>(1));
    CHECK_EQ("v0.3 WAV header", "channels 2", readLe16(rendered.bytes, 22), static_cast<std::uint16_t>(2));
    CHECK_EQ("v0.3 WAV header", "sampleRate 48000", readLe32(rendered.bytes, 24), 48000U);
    CHECK_EQ("v0.3 WAV header", "byteRate 192000", readLe32(rendered.bytes, 28), 192000U);
    CHECK_EQ("v0.3 WAV header", "blockAlign 4", readLe16(rendered.bytes, 32), static_cast<std::uint16_t>(4));
    CHECK_EQ("v0.3 WAV header", "bitsPerSample 16", readLe16(rendered.bytes, 34), static_cast<std::uint16_t>(16));
    CHECK_EQ("v0.3 WAV header", "data tag", tagAt(rendered.bytes, 36), std::string("data"));
    CHECK_EQ("v0.3 WAV header", "data length 57600", readLe32(rendered.bytes, 40), 57600U);
    CHECK_EQ("v0.3 WAV header", "frame count 14400", rendered.wav.frameCount, 14400U);

    // Header fields are little-endian: bytes 24..27 of a 48000 sample rate are 80 BB 00 00.
    CHECK_EQ("v0.3 WAV header", "sampleRate stored little-endian",
             rendered.bytes[24], static_cast<std::uint8_t>(0x80));
    CHECK_EQ("v0.3 WAV header", "sampleRate second byte", rendered.bytes[25], static_cast<std::uint8_t>(0xBB));

    // Single centred track: left and right channels are identical, the first sample is silent
    // (attack starts at envelope 0), and the release tail reaches the end of the file.
    CHECK_EQ("v0.3 render example", "centred mono track has identical L/R", rendered.wav.left, rendered.wav.right);
    CHECK_EQ("v0.3 render example", "frame 0 is silent", rendered.wav.left[0], static_cast<std::int16_t>(0));
    CHECK_TRUE("v0.3 render example", "audio is audible", maxAbsLeft(rendered.wav) > 1000);
    // The final release samples round to 0 in int16: the last non-zero frame is 14396, inside the tail.
    int lastNonZero = -1;
    for (std::size_t i = 0; i < rendered.wav.left.size(); ++i) {
        if (rendered.wav.left[i] != 0) lastNonZero = static_cast<int>(i);
    }
    CHECK_TRUE("v0.3 render example", "last non-zero frame is near the end (14396)",
               lastNonZero >= 14390 && lastNonZero <= 14399);
    CHECK_TRUE("v0.3 render example", "first audible sample after frame 1", firstNonZeroLeft(rendered.wav) >= 2);
}

void testRenderDeterminism() {
    const std::string text = dataModelExampleProject().dump();
    const RenderFile first = renderProjectText("v3_det_a", text);
    const RenderFile second = renderProjectText("v3_det_b", text);
    CHECK_EQ("v0.3 determinism", "first render exit 0", first.run.exitCode, 0);
    CHECK_EQ("v0.3 determinism", "second render exit 0", second.run.exitCode, 0);
    CHECK_TRUE("v0.3 determinism", "both WAV files exist",
               fs::exists(first.wavPath) && fs::exists(second.wavPath));
    CHECK_TRUE("v0.3 determinism", "same project renders byte-identical WAV files",
               !first.bytes.empty() && first.bytes == second.bytes);

    // A different project (different pitch) must produce different bytes.
    const json otherNotes = json::array({v2Note("n3", 64, 100, 0, 480, 0)});
    const json other = v2Project(json::array({v2Track("t1", json::array({v2Clip("c2", 0, 960, otherNotes)}))}));
    const RenderFile third = renderProjectText("v3_det_other", other.dump());
    CHECK_EQ("v0.3 determinism", "different pitch render exit 0", third.run.exitCode, 0);
    CHECK_TRUE("v0.3 determinism", "different pitch produces different bytes", third.bytes != first.bytes);
}

void testRenderMultiSegmentTempoFrames() {
    // tempoMap 120 BPM at tick 0, 240 BPM at tick 480; note tick 0..960 crosses the tempo change.
    // First 480 ticks: 25 samples each = 12000; next 480 ticks: 12.5 samples each = 6000 -> NoteOff at
    // sample 18000; release 0.050 s = 2400 samples -> totalFrames 20400; file 44 + 20400*4 = 81644.
    const json tempoMap = json::array({{{"tick", 0}, {"microsecondsPerQuarter", 500000}},
                                       {{"tick", 480}, {"microsecondsPerQuarter", 250000}}});
    const json notes = json::array({v2Note("n3", 60, 100, 0, 960, 0)});
    const json project = v2Project(
        json::array({v2Track("t1", json::array({v2Clip("c2", 0, 960, notes)}))}), tempoMap);

    const std::vector<std::pair<std::int64_t, int>> tempos = {{0, 500000}, {480, 250000}};
    const std::int64_t noteOffSample = expectedSampleForTick(960, 960, 48000, tempos);
    const std::int64_t releaseSamples = 2400;  // llround(0.050 * 48000)
    const std::int64_t expectedFrames = noteOffSample + releaseSamples;
    CHECK_EQ("v0.3 tempo", "suite formula: NoteOff sample 18000", noteOffSample, static_cast<std::int64_t>(18000));
    CHECK_EQ("v0.3 tempo", "suite formula: totalFrames 20400", expectedFrames, static_cast<std::int64_t>(20400));

    const RenderFile rendered = renderProject("v3_multitempo", project);
    CHECK_EQ("v0.3 tempo", "render exit 0", rendered.run.exitCode, 0);
    CHECK_EQ("v0.3 tempo", "render exact summary line", rendered.run.out,
             std::string("rendered: sampleRate=48000 channels=2 frames=20400 duration=0.425s\n"));
    CHECK_EQ("v0.3 tempo", "WAV file length 81644", rendered.bytes.size(), static_cast<std::size_t>(81644));
    CHECK_TRUE("v0.3 tempo", "WAV parses", rendered.wav.valid);
    if (!rendered.wav.valid) return;
    CHECK_EQ("v0.3 tempo", "WAV frame count 20400", rendered.wav.frameCount, 20400U);
    CHECK_EQ("v0.3 tempo", "RIFF chunk size = 81636", readLe32(rendered.bytes, 4), 81636U);
    CHECK_EQ("v0.3 tempo", "data length 81600", readLe32(rendered.bytes, 40), 81600U);

    // The NoteOff itself happens at sample 18000: audio continues through the 2400-sample release
    // tail after it (the last release samples are still non-zero in int16) and the note starts at 0.
    CHECK_TRUE("v0.3 tempo", "audio is audible", maxAbsLeft(rendered.wav) > 1000);
    CHECK_TRUE("v0.3 tempo", "release tail fills to the final frame", rendered.wav.left.back() != 0);
    CHECK_TRUE("v0.3 tempo", "note starts at sample 0 (first non-zero frame <= 2)",
               firstNonZeroLeft(rendered.wav) >= 0 && firstNonZeroLeft(rendered.wav) <= 2);

    // A note that starts after the tempo change (tick 480..960) stays within the 240 BPM segment:
    // NoteOff sample min(18000, 12000 + 480*12.5 = 18000) -> NoteOff at tick 960 => same 20400 frames.
    // A clip starting at tick 480 (note relative 0..480 -> absolute 480..960) has NoteOn sample 12000.
    const json lateNotes = json::array({v2Note("n3", 60, 100, 0, 480, 0)});
    const json lateProject = v2Project(
        json::array({v2Track("t1", json::array({v2Clip("c2", 480, 480, lateNotes)}))}), tempoMap);
    const RenderFile late = renderProject("v3_multitempo_late", lateProject);
    CHECK_EQ("v0.3 tempo", "late note exit 0", late.run.exitCode, 0);
    CHECK_EQ("v0.3 tempo", "late note frame count 18000 + 2400 = 20400", late.run.out,
             std::string("rendered: sampleRate=48000 channels=2 frames=20400 duration=0.425s\n"));
    CHECK_TRUE("v0.3 tempo", "late note starts at sample 12000 (after tempo change)",
               late.wav.valid && firstNonZeroLeft(late.wav) >= 12000);
}

void testRenderEmptyProject() {
    const RenderFile empty = renderProject("v3_empty", v2Project(json::array()));
    CHECK_EQ("v0.3 empty", "empty project exit 0", empty.run.exitCode, 0);
    CHECK_EQ("v0.3 empty", "empty project exact summary line", empty.run.out,
             std::string("rendered: sampleRate=48000 channels=2 frames=0 duration=0.000s\n"));
    CHECK_EQ("v0.3 empty", "empty project WAV is 44 bytes", empty.bytes.size(), static_cast<std::size_t>(44));
    CHECK_TRUE("v0.3 empty", "empty WAV parses", empty.wav.valid);
    if (empty.wav.valid) {
        CHECK_EQ("v0.3 empty", "empty WAV frame count 0", empty.wav.frameCount, 0U);
        CHECK_EQ("v0.3 empty", "empty WAV data length 0", empty.wav.dataLength, 0U);
        CHECK_EQ("v0.3 empty", "empty WAV RIFF size 36", empty.wav.riffSize, 36U);
        CHECK_EQ("v0.3 empty", "empty WAV sampleRate 48000", empty.wav.sampleRate, 48000U);
    }

    // Tracks/clips present but no notes: also 0 frames (no NoteOff anywhere).
    const json silentTrack = v2Track("t1", json::array({v2Clip("c2", 0, 960, json::array())}));
    const RenderFile tracksOnly = renderProject("v3_empty_tracks", v2Project(json::array({silentTrack})));
    CHECK_EQ("v0.3 empty", "tracks without notes exit 0", tracksOnly.run.exitCode, 0);
    CHECK_EQ("v0.3 empty", "tracks without notes frames=0", tracksOnly.run.out,
             std::string("rendered: sampleRate=48000 channels=2 frames=0 duration=0.000s\n"));
    CHECK_EQ("v0.3 empty", "tracks without notes WAV is 44 bytes", tracksOnly.bytes.size(), static_cast<std::size_t>(44));
}

void testRenderV1Migration() {
    // Reuse the existing kMigrationV1 fixture: 2 tracks (Piano notes at 960..1440 and 1440..1920;
    // Bass note at 0..960), tempo 500000 from tick 0 and 400000 from tick 960.
    const RenderFile rendered = renderProjectText("v3_mig_v1", kMigrationV1);
    CHECK_EQ("v0.3 v1 migration", "render v1 exit 0", rendered.run.exitCode, 0);
    CHECK_TRUE("v0.3 v1 migration", "render v1 prints migration notice to stderr",
               rendered.run.err.find("note: migrated project from version 1 to version 5") != std::string::npos);
    CHECK_TRUE("v0.3 v1 migration", "stdout summary printed",
               rendered.run.out.rfind("rendered: ", 0) == 0);
    CHECK_TRUE("v0.3 v1 migration", "WAV file written", fs::exists(rendered.wavPath));
    CHECK_TRUE("v0.3 v1 migration", "WAV parses", rendered.wav.valid);
    if (!rendered.wav.valid) return;

    // Expected frames independently per 9.5:
    //  Piano: notes 960..1440 (dur 480) and 1440..1920 (dur 480). Last NoteOff tick 1920.
    //  Bass:  note 0..960. Last NoteOff tick 960.
    //  tick 1920 -> 0.5 s (0..960 at 500000) + 0.4 s (960..1920 at 400000) = 0.9 s -> 43200 samples;
    //  + release 2400 = 45600.
    const std::vector<std::pair<std::int64_t, int>> tempos = {{0, 500000}, {960, 400000}};
    CHECK_EQ("v0.3 v1 migration", "suite formula: tick 1920 sample", expectedSampleForTick(1920, 960, 48000, tempos),
             static_cast<std::int64_t>(43200));
    const std::int64_t expectedFrames = expectedSampleForTick(1920, 960, 48000, tempos) + 2400;
    CHECK_EQ("v0.3 v1 migration", "expected frames 45600", expectedFrames, static_cast<std::int64_t>(45600));
    CHECK_EQ("v0.3 v1 migration", "frame count matches formula", static_cast<std::int64_t>(rendered.wav.frameCount), expectedFrames);
    CHECK_EQ("v0.3 v1 migration", "file length 44 + frames*4", rendered.bytes.size(),
             static_cast<std::size_t>(44 + expectedFrames * 4));
    CHECK_EQ("v0.3 v1 migration", "exact summary line", rendered.run.out,
             std::string("rendered: sampleRate=48000 channels=2 frames=45600 duration=0.950s\n"));

    // A v1 file with only the Bass track (migrated) renders the same bytes as the equivalent v2 project.
    const std::string v1BassOnly =
        "{\"format\":\"daw.project\",\"version\":1,\"ppq\":960,"
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],"
        "\"tracks\":[{\"name\":\"Bass\",\"notes\":[{\"pitch\":36,\"velocity\":90,\"channel\":2,\"startTick\":0,\"durationTicks\":480}],\"controlEvents\":[]}]}";
    const RenderFile v1Bass = renderProjectText("v3_mig_bass_v1", v1BassOnly);
    const json v2Notes = json::array({v2Note("n3", 36, 90, 0, 480, 2)});
    const RenderFile v2Bass = renderProject(
        "v3_mig_bass_v2", v2Project(json::array({v2Track("t1", json::array({v2Clip("c2", 0, 480, v2Notes)}))})));
    CHECK_EQ("v0.3 v1 migration", "v1 bass-only render exit 0", v1Bass.run.exitCode, 0);
    CHECK_EQ("v0.3 v1 migration", "v2 bass-only render exit 0", v2Bass.run.exitCode, 0);
    CHECK_TRUE("v0.3 v1 migration", "v1 and equivalent v2 render identical WAV bytes",
               !v1Bass.bytes.empty() && v1Bass.bytes == v2Bass.bytes);
}

void testRenderClipWindow() {
    // Clip [0, 480): notes outside the window (start >= 480) are dropped entirely; a note crossing the
    // window end is cut at tick 480 (NoteOff sample 12000), so totalFrames = 12000 + 2400 = 14400.
    const json droppedNotes = json::array({v2Note("n3", 60, 100, 0, 240), v2Note("n4", 64, 100, 480, 480),
                                          v2Note("n5", 67, 100, 720, 240)});
    {
        const RenderFile dropped = renderProject("v3_clip_drop",
            v2Project(json::array({v2Track("t1", json::array({v2Clip("c2", 0, 480, droppedNotes)}))})));
        CHECK_EQ("v0.3 clip", "dropped notes render exit 0", dropped.run.exitCode, 0);
        // Only note n3 (tick 0..240 -> NoteOff sample 6000 + 2400 = 8400) remains.
        CHECK_EQ("v0.3 clip", "dropped notes summary", dropped.run.out,
                 std::string("rendered: sampleRate=48000 channels=2 frames=8400 duration=0.175s\n"));
        CHECK_EQ("v0.3 clip", "dropped notes file length 33644", dropped.bytes.size(), static_cast<std::size_t>(33644));
        CHECK_TRUE("v0.3 clip", "dropped notes WAV parses", dropped.wav.valid);
    }
    {
        // Same notes with a window [0, 960): all three are inside, clip ends at 960 -> last NoteOff tick
        // max(240, 960, 960) = 960 -> sample 24000 + 2400 = 26400.
        const RenderFile kept = renderProject("v3_clip_kept",
            v2Project(json::array({v2Track("t1", json::array({v2Clip("c2", 0, 960, droppedNotes)}))})));
        CHECK_EQ("v0.3 clip", "window keeps notes exit 0", kept.run.exitCode, 0);
        CHECK_EQ("v0.3 clip", "window keeps notes summary", kept.run.out,
                 std::string("rendered: sampleRate=48000 channels=2 frames=26400 duration=0.550s\n"));
        CHECK_EQ("v0.3 clip", "window keeps notes file length 105644", kept.bytes.size(), static_cast<std::size_t>(105644));
    }
    {
        // Note crossing window end: tick 0..960 with clip [0, 480) -> truncated to tick 0..480, exactly
        // the same output as the data-model example note (tick 0..480).
        const json crossNotes = json::array({v2Note("n3", 60, 100, 0, 960, 0)});
        const RenderFile crossed = renderProject("v3_clip_cross",
            v2Project(json::array({v2Track("t1", json::array({v2Clip("c2", 0, 480, crossNotes)}))})));
        const RenderFile example = renderProject("v3_clip_cross_ref", dataModelExampleProject());
        CHECK_EQ("v0.3 clip", "crossing note render exit 0", crossed.run.exitCode, 0);
        CHECK_EQ("v0.3 clip", "crossing note summary", crossed.run.out,
                 std::string("rendered: sampleRate=48000 channels=2 frames=14400 duration=0.300s\n"));
        CHECK_TRUE("v0.3 clip", "crossing note truncated equals explicit 480-tick note",
                   !crossed.bytes.empty() && crossed.bytes == example.bytes);
    }
    {
        // Clip [480, 960): note relative start 0 -> absolute 480..1200, truncated to tick 960 ->
        // NoteOff sample 24000 + 2400 = 26400 frames. A note starting at 480+480 is outside and dropped.
        const json shiftedNotes = json::array({v2Note("n3", 60, 100, 0, 720), v2Note("n4", 64, 100, 480, 480)});
        const RenderFile shifted = renderProject("v3_clip_shift",
            v2Project(json::array({v2Track("t1", json::array({v2Clip("c2", 480, 480, shiftedNotes)}))})));
        CHECK_EQ("v0.3 clip", "shifted window exit 0", shifted.run.exitCode, 0);
        CHECK_EQ("v0.3 clip", "shifted window summary", shifted.run.out,
                 std::string("rendered: sampleRate=48000 channels=2 frames=26400 duration=0.550s\n"));
        CHECK_EQ("v0.3 clip", "shifted window file length", shifted.bytes.size(), static_cast<std::size_t>(105644));
        CHECK_TRUE("v0.3 clip", "shifted window first audio starts at tick 480 (sample 12000)",
                   shifted.wav.valid && firstNonZeroLeft(shifted.wav) >= 12000);
    }
    {
        // Zero-length window drops every note -> 44-byte WAV.
        const json notes = json::array({v2Note("n3", 60, 100, 0, 480, 0)});
        const RenderFile zeroWindow = renderProject("v3_clip_zerowin",
            v2Project(json::array({v2Track("t1", json::array({v2Clip("c2", 0, 0, notes)}))})));
        CHECK_EQ("v0.3 clip", "zero-length window exit 0", zeroWindow.run.exitCode, 0);
        CHECK_EQ("v0.3 clip", "zero-length window frames=0", zeroWindow.run.out,
                 std::string("rendered: sampleRate=48000 channels=2 frames=0 duration=0.000s\n"));
        CHECK_EQ("v0.3 clip", "zero-length window WAV is 44 bytes", zeroWindow.bytes.size(), static_cast<std::size_t>(44));
    }
    {
        // Two clips on one track: clip [0,480) note 0..480 and clip [960,1440) note 960..1200.
        // Last NoteOff tick 1200 -> sample 30000 + 2400 = 32400 frames.
        const json multi = v2Track("t1", json::array({
            v2Clip("c2", 0, 480, json::array({v2Note("n3", 60, 100, 0, 480)})),
            v2Clip("c4", 960, 480, json::array({v2Note("n5", 64, 100, 0, 240)})),
        }));
        const RenderFile multiClip = renderProject("v3_clip_multi", v2Project(json::array({multi})));
        CHECK_EQ("v0.3 clip", "multi-clip exit 0", multiClip.run.exitCode, 0);
        CHECK_EQ("v0.3 clip", "multi-clip summary", multiClip.run.out,
                 std::string("rendered: sampleRate=48000 channels=2 frames=32400 duration=0.675s\n"));
        CHECK_EQ("v0.3 clip", "multi-clip file length 129644", multiClip.bytes.size(), static_cast<std::size_t>(129644));
        // Second note starts at tick 960 (sample 24000), so frames 14400..23999 are silent.
        CHECK_TRUE("v0.3 clip", "multi-clip gap between clips is silent",
                   multiClip.wav.valid && multiClip.wav.frameCount == 32400U &&
                   multiClip.wav.left[14400] == 0 && multiClip.wav.left[20000] == 0 &&
                   multiClip.wav.left[24000] == 0);
        CHECK_TRUE("v0.3 clip", "multi-clip second note becomes audible after sample 24000",
                   multiClip.wav.valid && maxAbsLeft(multiClip.wav) > 1000 &&
                   multiClip.wav.left[30000] != 0);
    }
}

void testRenderZeroDurationNote() {
    // Note with durationTicks 0 is skipped: no NoteOff anywhere -> 0 frames, 44 bytes.
    const json notes = json::array({v2Note("n3", 60, 100, 0, 0, 0)});
    const RenderFile zeroDuration = renderProject("v3_zero_duration",
        v2Project(json::array({v2Track("t1", json::array({v2Clip("c2", 0, 960, notes)}))})));
    CHECK_EQ("v0.3 empty", "zero-duration note exit 0", zeroDuration.run.exitCode, 0);
    CHECK_EQ("v0.3 empty", "zero-duration note frames=0", zeroDuration.run.out,
             std::string("rendered: sampleRate=48000 channels=2 frames=0 duration=0.000s\n"));
    CHECK_EQ("v0.3 empty", "zero-duration note WAV is 44 bytes", zeroDuration.bytes.size(), static_cast<std::size_t>(44));
}

void testRenderMixing() {
    // Reference renders.
    const RenderFile single60 = renderProject("v3_mix_single60",
        v2Project(json::array({v2Track("t1", json::array({v2Clip("c2", 0, 960,
            json::array({v2Note("n3", 60, 100, 0, 480)}))}), 1.0)})));
    const RenderFile single64 = renderProject("v3_mix_single64",
        v2Project(json::array({v2Track("t1", json::array({v2Clip("c2", 0, 960,
            json::array({v2Note("n3", 64, 100, 0, 480)}))}), 1.0)})));
    const RenderFile half64 = renderProject("v3_mix_half64",
        v2Project(json::array({v2Track("t1", json::array({v2Clip("c2", 0, 960,
            json::array({v2Note("n3", 64, 100, 0, 480)}))}), 0.5)})));
    CHECK_TRUE("v0.3 mixing", "reference renders produce WAVs",
               single60.wav.valid && single64.wav.valid && half64.wav.valid);
    if (!single60.wav.valid || !single64.wav.valid || !half64.wav.valid) return;
    CHECK_TRUE("v0.3 mixing", "single track is audible", maxAbsLeft(single60.wav) > 1000);

    // gain 0 -> silent output, but duration is unchanged (frames still 14400).
    {
        const RenderFile gainZero = renderProject("v3_mix_gain0",
            v2Project(json::array({v2Track("t1", json::array({v2Clip("c2", 0, 960,
                json::array({v2Note("n3", 60, 100, 0, 480)}))}), 0.0)})));
        CHECK_EQ("v0.3 mixing", "gain 0 exit 0", gainZero.run.exitCode, 0);
        CHECK_EQ("v0.3 mixing", "gain 0 keeps frame count", gainZero.run.out,
                 std::string("rendered: sampleRate=48000 channels=2 frames=14400 duration=0.300s\n"));
        CHECK_TRUE("v0.3 mixing", "gain 0 renders all-zero PCM", gainZero.wav.valid && allSilent(gainZero.wav));
    }
    // mute -> silent output; duration unchanged.
    {
        const RenderFile muted = renderProject("v3_mix_mute",
            v2Project(json::array({v2Track("t1", json::array({v2Clip("c2", 0, 960,
                json::array({v2Note("n3", 60, 100, 0, 480)}))}), 1.0, 0.0, true, false)})));
        CHECK_EQ("v0.3 mixing", "mute exit 0", muted.run.exitCode, 0);
        CHECK_EQ("v0.3 mixing", "mute keeps frame count", muted.run.out,
                 std::string("rendered: sampleRate=48000 channels=2 frames=14400 duration=0.300s\n"));
        CHECK_TRUE("v0.3 mixing", "mute renders all-zero PCM", muted.wav.valid && allSilent(muted.wav));
    }
    // solo: track 1 solo -> only track 1 audible (matches the single-track render byte for byte).
    {
        const json soloProject = v2Project(json::array({
            v2Track("t1", json::array({v2Clip("c2", 0, 960, json::array({v2Note("n3", 60, 100, 0, 480)}))}), 1.0, 0.0, false, true),
            v2Track("t4", json::array({v2Clip("c5", 0, 960, json::array({v2Note("n6", 64, 100, 0, 480)}))})),
        }));
        const RenderFile soloFirst = renderProject("v3_mix_solo_first", soloProject);
        CHECK_EQ("v0.3 mixing", "solo first exit 0", soloFirst.run.exitCode, 0);
        CHECK_EQ("v0.3 mixing", "solo first frame count", soloFirst.run.out,
                 std::string("rendered: sampleRate=48000 channels=2 frames=14400 duration=0.300s\n"));
        CHECK_TRUE("v0.3 mixing", "solo first equals single-track render",
                   !soloFirst.bytes.empty() && soloFirst.bytes == single60.bytes);

        // solo on the second track -> only track 2 audible (matches its single-track render).
        const json soloSecondProject = v2Project(json::array({
            v2Track("t1", json::array({v2Clip("c2", 0, 960, json::array({v2Note("n3", 60, 100, 0, 480)}))})),
            v2Track("t4", json::array({v2Clip("c5", 0, 960, json::array({v2Note("n6", 64, 100, 0, 480)}))}), 1.0, 0.0, false, true),
        }));
        const RenderFile soloSecond = renderProject("v3_mix_solo_second", soloSecondProject);
        CHECK_EQ("v0.3 mixing", "solo second exit 0", soloSecond.run.exitCode, 0);
        CHECK_TRUE("v0.3 mixing", "solo second equals single-track render",
                   !soloSecond.bytes.empty() && soloSecond.bytes == single64.bytes);
    }
    // solo + mute on the same track -> no track audible -> silent.
    {
        const json soloMuteProject = v2Project(json::array({
            v2Track("t1", json::array({v2Clip("c2", 0, 960, json::array({v2Note("n3", 60, 100, 0, 480)}))}), 1.0, 0.0, true, true),
            v2Track("t4", json::array({v2Clip("c5", 0, 960, json::array({v2Note("n6", 64, 100, 0, 480)}))})),
        }));
        const RenderFile soloMute = renderProject("v3_mix_solo_mute", soloMuteProject);
        CHECK_EQ("v0.3 mixing", "solo+mute exit 0", soloMute.run.exitCode, 0);
        CHECK_TRUE("v0.3 mixing", "solo+mute renders all-zero PCM", soloMute.wav.valid && allSilent(soloMute.wav));
    }
    // pan: -1 is all left, +1 is all right, and either equals the centred render on its channel.
    {
        const RenderFile panLeft = renderProject("v3_mix_pan_left",
            v2Project(json::array({v2Track("t1", json::array({v2Clip("c2", 0, 960,
                json::array({v2Note("n3", 60, 100, 0, 480)}))}), 1.0, -1.0)})));
        const RenderFile panRight = renderProject("v3_mix_pan_right",
            v2Project(json::array({v2Track("t1", json::array({v2Clip("c2", 0, 960,
                json::array({v2Note("n3", 60, 100, 0, 480)}))}), 1.0, 1.0)})));
        CHECK_TRUE("v0.3 mixing", "pan left/right produce WAVs", panLeft.wav.valid && panRight.wav.valid);
        if (panLeft.wav.valid && panRight.wav.valid) {
            CHECK_EQ("v0.3 mixing", "pan -1 left channel equals centred left", panLeft.wav.left, single60.wav.left);
            CHECK_EQ("v0.3 mixing", "pan -1 right channel is silent", maxAbsRight(panLeft.wav), 0);
            CHECK_EQ("v0.3 mixing", "pan +1 right channel equals centred right", panRight.wav.right, single60.wav.right);
            CHECK_EQ("v0.3 mixing", "pan +1 left channel is silent", maxAbsLeft(panRight.wav), 0);
        }
        // Half-left: L stays at full, R is halved (balance law: pan<0 -> L 1, R 1+pan = 0.5).
        const RenderFile halfLeft = renderProject("v3_mix_pan_half_left",
            v2Project(json::array({v2Track("t1", json::array({v2Clip("c2", 0, 960,
                json::array({v2Note("n3", 60, 100, 0, 480)}))}), 1.0, -0.5)})));
        CHECK_TRUE("v0.3 mixing", "pan -0.5 parses", halfLeft.wav.valid);
        if (halfLeft.wav.valid) {
            CHECK_EQ("v0.3 mixing", "pan -0.5 left stays full", halfLeft.wav.left, single60.wav.left);
            CHECK_TRUE("v0.3 mixing", "pan -0.5 right is about half", maxAbsRight(halfLeft.wav) > 0 &&
                       std::abs(maxAbsRight(halfLeft.wav) * 2 - maxAbsLeft(halfLeft.wav)) <= 2);
        }
        const RenderFile halfRight = renderProject("v3_mix_pan_half_right",
            v2Project(json::array({v2Track("t1", json::array({v2Clip("c2", 0, 960,
                json::array({v2Note("n3", 60, 100, 0, 480)}))}), 1.0, 0.5)})));
        CHECK_TRUE("v0.3 mixing", "pan 0.5 parses", halfRight.wav.valid);
        if (halfRight.wav.valid) {
            CHECK_EQ("v0.3 mixing", "pan 0.5 right stays full", halfRight.wav.right, single60.wav.right);
            CHECK_TRUE("v0.3 mixing", "pan 0.5 left is about half", maxAbsLeft(halfRight.wav) > 0 &&
                       std::abs(maxAbsLeft(halfRight.wav) * 2 - maxAbsRight(halfRight.wav)) <= 2);
        }
    }
    // Multi-track sum: pitch 60 at gain 1.0 + pitch 64 at gain 0.5 equals the sum of their single renders.
    {
        const RenderFile summed = renderProject("v3_mix_sum", v2Project(json::array({
            v2Track("t1", json::array({v2Clip("c2", 0, 960, json::array({v2Note("n3", 60, 100, 0, 480)}))}), 1.0),
            v2Track("t4", json::array({v2Clip("c5", 0, 960, json::array({v2Note("n6", 64, 100, 0, 480)}))}), 0.5),
        })));
        CHECK_EQ("v0.3 mixing", "two-track sum exit 0", summed.run.exitCode, 0);
        CHECK_TRUE("v0.3 mixing", "two-track sum parses", summed.wav.valid);
        if (summed.wav.valid) {
            CHECK_TRUE("v0.3 mixing", "two-track sum is louder than either track alone",
                       maxAbsLeft(summed.wav) > maxAbsLeft(single60.wav) &&
                       maxAbsLeft(summed.wav) > maxAbsLeft(half64.wav));
            int worst = 0;
            for (std::size_t i = 0; i < summed.wav.left.size(); ++i) {
                const int diff = std::abs(static_cast<int>(summed.wav.left[i]) -
                                          static_cast<int>(single60.wav.left[i]) -
                                          static_cast<int>(half64.wav.left[i]));
                if (diff > worst) worst = diff;
            }
            CHECK_TRUE("v0.3 mixing", "two-track sum equals track 1 + track 2 (rounding <= 2)", worst <= 2);
        }
    }
}

void testRenderAutomation() {
    const RenderFile reference = renderProject("v3_auto_ref", v2Project(json::array({
        v2Track("t1", json::array({v2Clip("c2", 0, 960, json::array({v2Note("n3", 60, 100, 0, 480)}))}), 1.0)})));
    const RenderFile halfStatic = renderProject("v3_auto_half_static", v2Project(json::array({
        v2Track("t1", json::array({v2Clip("c2", 0, 960, json::array({v2Note("n3", 60, 100, 0, 480)}))}), 0.5)})));
    CHECK_TRUE("v0.3 automation", "reference renders parse", reference.wav.valid && halfStatic.wav.valid);
    if (!reference.wav.valid || !halfStatic.wav.valid) return;

    // gain automation ramp 0 -> 1 over ticks 0..480 (samples 0..12000): differs from the static gain 1
    // render; after the last point (sample >= 12000) the last value 1.0 holds.
    {
        const RenderFile ramp = renderProject("v3_auto_gain_ramp", v2Project(json::array({
            v2Track("t1", json::array({v2Clip("c2", 0, 960, json::array({v2Note("n3", 60, 100, 0, 480)}))}),
                     1.0, 0.0, false, false, "builtin.synth", "default",
                     json::array({v2Lane("a7", "gain", {{0, 0.0}, {480, 1.0}})}))})));
        CHECK_EQ("v0.3 automation", "gain ramp exit 0", ramp.run.exitCode, 0);
        CHECK_TRUE("v0.3 automation", "gain ramp parses", ramp.wav.valid);
        if (!ramp.wav.valid) return;
        CHECK_TRUE("v0.3 automation", "gain ramp differs from static render", ramp.bytes != reference.bytes);
        CHECK_EQ("v0.3 automation", "gain ramp frame count unchanged", ramp.run.out,
                 std::string("rendered: sampleRate=48000 channels=2 frames=14400 duration=0.300s\n"));
        // Linear ramp: sample i is close to reference * i / 12000 (int16 rounding tolerance).
        int worst = 0;
        for (std::size_t i = 0; i < 12000; ++i) {
            const double expected = static_cast<double>(reference.wav.left[i]) *
                                    static_cast<double>(i) / 12000.0;
            const int diff = std::abs(static_cast<int>(ramp.wav.left[i]) - static_cast<int>(std::llround(expected)));
            if (diff > worst) worst = diff;
        }
        CHECK_TRUE("v0.3 automation", "gain ramp interpolates linearly (tolerance <= 2)", worst <= 2);
        // Endpoint hold: from the last point onward the gain is 1.0 -> identical to the static render.
        bool tailEqual = true;
        for (std::size_t i = 12000; i < ramp.wav.left.size(); ++i) {
            if (ramp.wav.left[i] != reference.wav.left[i]) tailEqual = false;
        }
        CHECK_TRUE("v0.3 automation", "gain automation holds last point value after last point", tailEqual);
    }
    // First point hold: first point at tick 240 (sample 6000) with value 0.5, second point tick 480 value 1.0.
    // Before sample 6000 the first value 0.5 holds -> equals the static 0.5 render on that prefix.
    {
        const RenderFile holdFirst = renderProject("v3_auto_gain_holdfirst", v2Project(json::array({
            v2Track("t1", json::array({v2Clip("c2", 0, 960, json::array({v2Note("n3", 60, 100, 0, 480)}))}),
                     1.0, 0.0, false, false, "builtin.synth", "default",
                     json::array({v2Lane("a7", "gain", {{240, 0.5}, {480, 1.0}})}))})));
        CHECK_EQ("v0.3 automation", "hold-first exit 0", holdFirst.run.exitCode, 0);
        CHECK_TRUE("v0.3 automation", "hold-first parses", holdFirst.wav.valid);
        if (!holdFirst.wav.valid) return;
        CHECK_TRUE("v0.3 automation", "hold-first differs from static gain 1", holdFirst.bytes != reference.bytes);
        CHECK_TRUE("v0.3 automation", "hold-first differs from static gain 0.5", holdFirst.bytes != halfStatic.bytes);
        bool prefixEqual = true;
        for (std::size_t i = 0; i < 6000; ++i) {
            if (holdFirst.wav.left[i] != halfStatic.wav.left[i]) prefixEqual = false;
        }
        CHECK_TRUE("v0.3 automation", "gain automation holds first point value before first point", prefixEqual);
        bool tailEqual = true;
        for (std::size_t i = 12000; i < holdFirst.wav.left.size(); ++i) {
            if (holdFirst.wav.left[i] != reference.wav.left[i]) tailEqual = false;
        }
        CHECK_TRUE("v0.3 automation", "hold-first holds last point value after last point", tailEqual);
    }
    // Constant lane overrides the static gain: static 1.0 + lane constant 0.5 equals static 0.5 exactly.
    {
        const RenderFile overridden = renderProject("v3_auto_override_static", v2Project(json::array({
            v2Track("t1", json::array({v2Clip("c2", 0, 960, json::array({v2Note("n3", 60, 100, 0, 480)}))}),
                     1.0, 0.0, false, false, "builtin.synth", "default",
                     json::array({v2Lane("a7", "gain", {{0, 0.5}, {480, 0.5}})}))})));
        CHECK_EQ("v0.3 automation", "constant lane override exit 0", overridden.run.exitCode, 0);
        CHECK_TRUE("v0.3 automation", "constant lane override equals static 0.5 bytes",
                   !overridden.bytes.empty() && overridden.bytes == halfStatic.bytes);
    }
    // Negative gain values clamp to 0 -> silent.
    {
        const RenderFile clamped = renderProject("v3_auto_gain_clamped", v2Project(json::array({
            v2Track("t1", json::array({v2Clip("c2", 0, 960, json::array({v2Note("n3", 60, 100, 0, 480)}))}),
                     1.0, 0.0, false, false, "builtin.synth", "default",
                     json::array({v2Lane("a7", "gain", {{0, -1.0}, {480, -1.0}})}))})));
        CHECK_EQ("v0.3 automation", "negative gain lane exit 0", clamped.run.exitCode, 0);
        CHECK_TRUE("v0.3 automation", "negative gain clamps to silence", clamped.wav.valid && allSilent(clamped.wav));
    }
    // Single-point lane holds its value everywhere (0.5 equals static 0.5 bytes).
    {
        const RenderFile single = renderProject("v3_auto_single_point", v2Project(json::array({
            v2Track("t1", json::array({v2Clip("c2", 0, 960, json::array({v2Note("n3", 60, 100, 0, 480)}))}),
                     1.0, 0.0, false, false, "builtin.synth", "default",
                     json::array({v2Lane("a7", "gain", {{480, 0.5}})}))})));
        CHECK_EQ("v0.3 automation", "single-point lane exit 0", single.run.exitCode, 0);
        CHECK_TRUE("v0.3 automation", "single-point lane holds point value everywhere",
                   !single.bytes.empty() && single.bytes == halfStatic.bytes);
    }

    // pan automation: sweep -1 at tick 240 (sample 6000) -> +1 at tick 480 (sample 12000).
    // Before the first point (samples 0..5999) pan is -1: left only. After the last point:
    // right only. In the middle both channels are audible.
    {
        const RenderFile sweep = renderProject("v3_auto_pan_sweep", v2Project(json::array({
            v2Track("t1", json::array({v2Clip("c2", 0, 960, json::array({v2Note("n3", 60, 100, 0, 480)}))}),
                     1.0, 0.0, false, false, "builtin.synth", "default",
                     json::array({v2Lane("a7", "pan", {{240, -1.0}, {480, 1.0}})}))})));
        CHECK_EQ("v0.3 automation", "pan sweep exit 0", sweep.run.exitCode, 0);
        CHECK_TRUE("v0.3 automation", "pan sweep parses", sweep.wav.valid);
        if (!sweep.wav.valid) return;
        CHECK_TRUE("v0.3 automation", "pan sweep differs from centred render", sweep.bytes != reference.bytes);
        CHECK_EQ("v0.3 automation", "pan sweep frame count unchanged", sweep.run.out,
                 std::string("rendered: sampleRate=48000 channels=2 frames=14400 duration=0.300s\n"));
        bool prefixLeftOnly = true;
        for (std::size_t i = 0; i < 6000; ++i) {
            if (sweep.wav.right[i] != 0) prefixLeftOnly = false;
            if (sweep.wav.left[i] != reference.wav.left[i]) prefixLeftOnly = false;
        }
        CHECK_TRUE("v0.3 automation", "pan automation holds first point (-1, left only) before first point",
                   prefixLeftOnly);
        bool middleBoth = false;
        bool middleLeftDominant = false;
        bool middleRightDominant = false;
        for (std::size_t i = 6000; i < 12000; ++i) {
            if (sweep.wav.left[i] != 0 && sweep.wav.right[i] != 0) middleBoth = true;
        }
        // Near the start of the sweep left dominates; near its end right dominates.
        for (std::size_t i = 6500; i < 11500; ++i) {
            const int l = std::abs(static_cast<int>(sweep.wav.left[i]));
            const int r = std::abs(static_cast<int>(sweep.wav.right[i]));
            if (l > r) middleLeftDominant = true;
            if (r > l) middleRightDominant = true;
        }
        CHECK_TRUE("v0.3 automation", "pan automation sweep has both channels audible mid-ramp", middleBoth);
        CHECK_TRUE("v0.3 automation", "pan automation starts left-weighted", middleLeftDominant);
        CHECK_TRUE("v0.3 automation", "pan automation ends right-weighted", middleRightDominant);
        bool tailRightOnly = true;
        for (std::size_t i = 12000; i < sweep.wav.left.size(); ++i) {
            if (sweep.wav.left[i] != 0) tailRightOnly = false;
            if (sweep.wav.right[i] != reference.wav.right[i]) tailRightOnly = false;
        }
        CHECK_TRUE("v0.3 automation", "pan automation holds last point (+1, right only) after last point",
                   tailRightOnly);
    }
    // Constant pan lane overrides static pan: static -1.0 with lane constant +1.0 equals static +1.0 bytes.
    {
        const RenderFile panStaticRight = renderProject("v3_auto_pan_ref_right", v2Project(json::array({
            v2Track("t1", json::array({v2Clip("c2", 0, 960, json::array({v2Note("n3", 60, 100, 0, 480)}))}), 1.0, 1.0)})));
        const RenderFile panOverride = renderProject("v3_auto_pan_override", v2Project(json::array({
            v2Track("t1", json::array({v2Clip("c2", 0, 960, json::array({v2Note("n3", 60, 100, 0, 480)}))}),
                     1.0, -1.0, false, false, "builtin.synth", "default",
                     json::array({v2Lane("a7", "pan", {{0, 1.0}, {480, 1.0}})}))})));
        CHECK_EQ("v0.3 automation", "constant pan override exit 0", panOverride.run.exitCode, 0);
        CHECK_TRUE("v0.3 automation", "constant pan lane overrides static pan",
                   !panOverride.bytes.empty() && panOverride.bytes == panStaticRight.bytes);
    }
    // Automation does not change event timing/total frames even when its points are past the note.
    {
        const RenderFile late = renderProject("v3_auto_late_points", v2Project(json::array({
            v2Track("t1", json::array({v2Clip("c2", 0, 960, json::array({v2Note("n3", 60, 100, 0, 480)}))}),
                     1.0, 0.0, false, false, "builtin.synth", "default",
                     json::array({v2Lane("a7", "gain", {{960, 0.0}, {1920, 0.0}})}))})));
        CHECK_EQ("v0.3 automation", "late points exit 0", late.run.exitCode, 0);
        CHECK_EQ("v0.3 automation", "late gain points hold 0 before first point -> silent",
                 late.wav.valid && allSilent(late.wav), true);
        CHECK_EQ("v0.3 automation", "late points keep frame count", late.run.out,
                 std::string("rendered: sampleRate=48000 channels=2 frames=14400 duration=0.300s\n"));
    }
}

void testRenderErrorHandling() {
    const fs::path probeJson = gTmpDir / "v3_err_probe.json";

    auto expectNoWav = [&](const std::string& name, const json& project, int expectedExit,
                           const std::string& expectedErrFragment) {
        const fs::path wav = gTmpDir / (name + ".wav");
        fs::remove(wav);
        const fs::path jsonPath = gTmpDir / (name + ".json");
        writeTextFile(jsonPath, project.is_string() ? project.get<std::string>() : project.dump());
        const RunResult run = runCli({"render", jsonPath.string(), wav.string()});
        CHECK_EQ("v0.3 render errors", name + ": exit code", run.exitCode, expectedExit);
        CHECK_TRUE("v0.3 render errors", name + ": stdout empty", run.out.empty());
        CHECK_TRUE("v0.3 render errors", name + ": stderr starts with error:",
                   run.err.rfind("error:", 0) == 0);
        CHECK_TRUE("v0.3 render errors", name + ": stderr contains expected message",
                   run.err.find(expectedErrFragment) != std::string::npos);
        CHECK_TRUE("v0.3 render errors", name + ": no output WAV created", !fs::exists(wav));
    };

    // Unknown instrument id.
    {
        json project = dataModelExampleProject();
        project["tracks"][0]["instrument"]["id"] = "builtin.other";
        expectNoWav("v3_err_unknown_inst", project, 1, "unknown instrument");
    }
    // Unknown preset.
    {
        json project = dataModelExampleProject();
        project["tracks"][0]["instrument"]["preset"] = "pad";
        expectNoWav("v3_err_unknown_preset", project, 1, "unknown instrument");
    }
    // Invalid JSON text.
    {
        const fs::path wav = gTmpDir / "v3_err_badjson.wav";
        fs::remove(wav);
        const fs::path jsonPath = gTmpDir / "v3_err_badjson.json";
        writeTextFile(jsonPath, "{not json");
        const RunResult run = runCli({"render", jsonPath.string(), wav.string()});
        CHECK_EQ("v0.3 render errors", "invalid JSON exit code 1", run.exitCode, 1);
        CHECK_TRUE("v0.3 render errors", "invalid JSON stderr prefix", run.err.rfind("error:", 0) == 0);
        CHECK_TRUE("v0.3 render errors", "invalid JSON no output", !fs::exists(wav));
    }
    // Unknown project version.
    {
        json project = dataModelExampleProject();
        project["version"] = 6;
        expectNoWav("v3_err_version", project, 1, "unsupported version");
    }
    // Missing input file.
    {
        const fs::path wav = gTmpDir / "v3_err_missing.wav";
        fs::remove(wav);
        const RunResult run = runCli({"render", (gTmpDir / "v3_err_missing.json").string(), wav.string()});
        CHECK_EQ("v0.3 render errors", "missing input exit code 1", run.exitCode, 1);
        CHECK_TRUE("v0.3 render errors", "missing input stderr prefix", run.err.rfind("error:", 0) == 0);
        CHECK_TRUE("v0.3 render errors", "missing input no output", !fs::exists(wav));
    }
    // Output directory does not exist: exit 1, no partial file or .tmp left behind.
    {
        const fs::path missingDir = gTmpDir / "v3_err_nodir";
        fs::remove_all(missingDir);
        writeTextFile(probeJson, dataModelExampleProject().dump());
        const fs::path wav = missingDir / "out.wav";
        const RunResult run = runCli({"render", probeJson.string(), wav.string()});
        CHECK_EQ("v0.3 render errors", "missing output dir exit code 1", run.exitCode, 1);
        CHECK_TRUE("v0.3 render errors", "missing output dir stderr prefix", run.err.rfind("error:", 0) == 0);
        CHECK_TRUE("v0.3 render errors", "missing output dir creates nothing", !fs::exists(wav) && !fs::exists(missingDir));
    }
    // Output path is an existing directory: exit 1, directory untouched, no .tmp file.
    {
        const fs::path dirTarget = gTmpDir / "v3_err_dir_target";
        fs::remove_all(dirTarget);
        fs::create_directories(dirTarget);
        writeTextFile(probeJson, dataModelExampleProject().dump());
        const RunResult run = runCli({"render", probeJson.string(), dirTarget.string()});
        CHECK_EQ("v0.3 render errors", "directory output exit code 1", run.exitCode, 1);
        CHECK_TRUE("v0.3 render errors", "directory output stderr prefix", run.err.rfind("error:", 0) == 0);
        CHECK_TRUE("v0.3 render errors", "directory output still a directory", fs::is_directory(dirTarget));
        CHECK_TRUE("v0.3 render errors", "directory output has no temp file",
                   !fs::exists(gTmpDir / "v3_err_dir_target.tmp"));
    }
    // Pre-existing output file is not overwritten on failure (invalid project fails before writing).
    {
        const fs::path wav = gTmpDir / "v3_err_preexisting.wav";
        const std::string marker = "keep me";
        fs::remove(wav);
        writeTextFile(wav, marker);
        const fs::path jsonPath = gTmpDir / "v3_err_preexisting.json";
        json project = dataModelExampleProject();
        project["version"] = 9;
        writeTextFile(jsonPath, project.dump());
        const RunResult run = runCli({"render", jsonPath.string(), wav.string()});
        CHECK_EQ("v0.3 render errors", "preexisting output: invalid project exit 1", run.exitCode, 1);
        CHECK_EQ("v0.3 render errors", "preexisting output untouched on failure", readTextFile(wav), marker);
    }
    // Wrong argument count and unknown command -> exit 2.
    {
        struct UsageCase {
            const char* name;
            std::vector<std::string> args;
        };
        const std::vector<UsageCase> cases = {
            {"render no args", {"render"}},
            {"render one arg", {"render", "in.json"}},
            {"render too many args", {"render", "a", "b", "c"}},
            {"unknown command renderer", {"renderer", "a", "b"}},
            {"unknown command renderx", {"renderx", "a", "b"}},
        };
        for (const auto& c : cases) {
            const RunResult run = runCli(c.args);
            CHECK_EQ("v0.3 render usage", std::string(c.name) + ": exit 2", run.exitCode, 2);
            CHECK_TRUE("v0.3 render usage", std::string(c.name) + ": stderr non-empty", !run.err.empty());
            CHECK_TRUE("v0.3 render usage", std::string(c.name) + ": stdout empty", run.out.empty());
        }
    }
}

void testRenderPerformance60s() {
    // 60 seconds at 120 BPM = 120 quarter notes = 115200 ticks.
    // 8 tracks x 125 notes = 1000 notes spread across the 60 seconds.
    json tracks = json::array();
    std::uint64_t nextSequence = 1;
    auto nextId = [&nextSequence](const char* prefix) {
        return std::string(prefix) + std::to_string(nextSequence++);
    };
    for (int trackIndex = 0; trackIndex < 8; ++trackIndex) {
        json notes = json::array();
        for (int k = 0; k < 125; ++k) {
            const int linear = k * 8 + trackIndex;
            const std::int64_t startTick = static_cast<std::int64_t>(k) * 920 + trackIndex * 115;
            const int pitch = 48 + (linear % 24);
            const int velocity = 70 + (linear % 40);
            notes.push_back(v2Note(nextId("n"), pitch, velocity, startTick, 219, trackIndex % 16));
        }
        const std::string trackId = nextId("t");
        const std::string clipId = nextId("c");
        tracks.push_back(v2Track(trackId, json::array({v2Clip(clipId, 0, 115104, notes)}),
                                 0.6, (trackIndex - 3.5) / 7.0));
    }
    json project = v2Project(tracks);
    project["nextId"] = nextSequence + 10;
    CHECK_EQ("v0.3 perf", "perf project has 8 tracks", project["tracks"].size(), 8U);
    std::size_t totalNotes = 0;
    for (const auto& track : project["tracks"]) {
        totalNotes += track["clips"][0]["notes"].size();
    }
    CHECK_EQ("v0.3 perf", "perf project has 1000 notes total", totalNotes, static_cast<std::size_t>(1000));

    const fs::path jsonPath = gTmpDir / "v3_perf60.json";
    const fs::path wavPath = gTmpDir / "v3_perf60.wav";
    fs::remove(wavPath);
    writeTextFile(jsonPath, project.dump());

    const auto started = std::chrono::steady_clock::now();
    const RunResult run = runCli({"render", jsonPath.string(), wavPath.string()});
    const auto finished = std::chrono::steady_clock::now();
    const long long elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(finished - started).count();

    CHECK_EQ("v0.3 perf", "60s render exit 0", run.exitCode, 0);
    CHECK_EQ("v0.3 perf", "60s render summary", run.out,
             std::string("rendered: sampleRate=48000 channels=2 frames=2880000 duration=60.000s\n"));
    CHECK_TRUE("v0.3 perf", "60s WAV exists", fs::exists(wavPath));
    if (fs::exists(wavPath)) {
        const std::uintmax_t size = fs::file_size(wavPath);
        CHECK_EQ("v0.3 perf", "60s WAV length 44 + 2880000 * 4", size, static_cast<std::uintmax_t>(11520044));
    }
    CHECK_TRUE("v0.3 perf", "60s render completes in under 5 seconds", elapsedMs < 5000);
    std::cout << "perf: render60s=" << elapsedMs << "ms\n";
    // Do not keep an 11 MB WAV in the temp dir after the check.
    fs::remove(wavPath);
}

// ---------- v0.7.0: schema v3, markers, list_markers, quantize/split/merge (editing enhancements) ----------

// Canonical v4 project with two markers (m5@0 Intro, m6@960 Verse), one track t1/c2/n3/e4, nextId 7.
const std::string kMarkersV3 =
    "{\n"
    "  \"format\": \"daw.project\",\n"
    "  \"version\": 5,\n"
    "  \"ppq\": 960,\n"
    "  \"nextId\": 7,\n"
    "  \"tempoMap\": [\n"
    "    { \"tick\": 0, \"microsecondsPerQuarter\": 500000 }\n"
    "  ],\n"
    "  \"timeSignatures\": [\n"
    "    { \"tick\": 0, \"numerator\": 4, \"denominator\": 4 }\n"
    "  ],\n"
    "  \"keySignatures\": [\n"
    "  ],\n"
    "  \"markers\": [\n"
    "    { \"id\": \"m5\", \"tick\": 0, \"name\": \"Intro\" },\n"
    "    { \"id\": \"m6\", \"tick\": 960, \"name\": \"Verse\" }\n"
    "  ],\n"
    "  \"audioSources\": [\n"
    "  ],\n"
    "  \"tracks\": [\n"
    "    {\n"
    "      \"id\": \"t1\",\n"
    "      \"name\": \"Piano\",\n"
    "      \"channel\": 0,\n"
    "      \"gain\": 1.0,\n"
    "      \"pan\": 0.0,\n"
    "      \"mute\": false,\n"
    "      \"solo\": false,\n"
    "      \"route\": \"master\",\n"
    "      \"instrument\": { \"id\": \"builtin.synth\", \"preset\": \"default\" },\n"
    "      \"effects\": [],\n"
    "      \"clips\": [\n"
    "        {\n"
    "          \"id\": \"c2\",\n"
    "          \"startTick\": 0,\n"
    "          \"lengthTicks\": 960,\n"
    "          \"notes\": [\n"
    "            { \"id\": \"n3\", \"pitch\": 60, \"velocity\": 100, \"channel\": 0, \"startTick\": 0, \"durationTicks\": 480 }\n"
    "          ],\n"
    "          \"controlEvents\": [\n"
    "            { \"id\": \"e4\", \"tick\": 0, \"type\": \"control_change\", \"channel\": 0, \"number\": 7, \"value\": 100 }\n"
    "          ],\n"
    "          \"kind\": \"midi\",\n"
    "          \"sourceId\": \"\",\n"
    "          \"sourceOffsetTicks\": 0,\n"
    "          \"gain\": 1.0,\n"
    "          \"fadeInTicks\": 0,\n"
    "          \"fadeOutTicks\": 0,\n"
    "          \"loopEnabled\": false,\n"
    "          \"loopTicks\": 0\n"
    "        }\n"
    "      ],\n"
    "      \"automation\": []\n"
    "    }\n"
    "  ]\n"
    "}\n";

void testV07V3RoundTripAndSourceVersionHidden() {
    // midi2json writes schema v3 with an empty markers array.
    Bytes track;
    addMeta(track, 0, 0x03, ascii("RT"));
    addEvent(track, 0, channelMessage(0x90, 60, 100));
    addEvent(track, 480, channelMessage(0x80, 60, 0));
    addEndOfTrack(track, 0);
    RunResult importRun;
    const json imported = midiToJson("v07_roundtrip", smf(0, 480, {track}), &importRun);
    CHECK_EQ("v0.7.0 roundtrip", "midi2json exit 0", importRun.exitCode, 0);
    CHECK_EQ("v0.7.0 roundtrip", "midi2json output version 5", imported.value("version", -1), 5);
    if (fs::exists(gTmpDir / "v07_roundtrip.json")) {
        const std::string importedText = readTextFile(gTmpDir / "v07_roundtrip.json");
        CHECK_TRUE("v0.7.0 roundtrip", "midi2json text has version 5 marker",
                   importedText.find("\"version\": 5,") != std::string::npos);
        CHECK_TRUE("v0.7.0 roundtrip", "midi2json text has empty audioSources array",
                   importedText.find("\"audioSources\": [\n  ],\n") != std::string::npos);
        CHECK_TRUE("v0.7.0 roundtrip", "midi2json text has empty markers array",
                   importedText.find("\"markers\": [\n  ],\n") != std::string::npos);
        CHECK_TRUE("v0.7.0 roundtrip", "midi2json text has no sourceVersion",
                   importedText.find("sourceVersion") == std::string::npos);
    }

    // A canonical v4 project containing markers reads through show/notes/edit with no stderr.
    const fs::path markersPath = gTmpDir / "v07_markers_in.json";
    const fs::path editOut = gTmpDir / "v07_markers_edit_out.json";
    writeTextFile(markersPath, kMarkersV3);
    const RunResult showRun = runCli({"show", markersPath.string()});
    CHECK_EQ("v0.7.0 roundtrip", "show v4 markers exit 0", showRun.exitCode, 0);
    CHECK_EQ("v0.7.0 roundtrip", "show v4 markers no stderr", showRun.err, std::string());
    CHECK_EQ("v0.7.0 roundtrip", "show v4 markers summary", showRun.out,
             std::string("ppq=960 tracks=1 clips=1 notes=1 controlEvents=1\n"));
    const RunResult notesRun = runCli({"notes", markersPath.string(), "c2"});
    CHECK_EQ("v0.7.0 roundtrip", "notes v4 markers exit 0", notesRun.exitCode, 0);
    CHECK_EQ("v0.7.0 roundtrip", "notes v4 markers no stderr", notesRun.err, std::string());
    CHECK_EQ("v0.7.0 roundtrip", "notes v4 markers output", notesRun.out,
             std::string("[{\"id\":\"n3\",\"pitch\":60,\"velocity\":100,\"channel\":0,\"startTick\":0,\"durationTicks\":480}]\n"));
    fs::remove(editOut);
    const RunResult editRun = runEdit("v07_markers_empty", markersPath, json::array(), editOut);
    CHECK_EQ("v0.7.0 roundtrip", "edit v4 markers empty batch exit 0", editRun.exitCode, 0);
    CHECK_EQ("v0.7.0 roundtrip", "edit v4 markers empty batch no stderr", editRun.err, std::string());
    CHECK_EQ("v0.7.0 roundtrip", "edit v4 markers empty batch summary", editRun.out,
             std::string("tracks=1 notes=1 controlEvents=1 created=\n"));
    CHECK_EQ("v0.7.0 roundtrip", "edit v4 markers empty batch text equals canonical input",
             fs::exists(editOut) ? readTextFile(editOut) : std::string("<missing>"), kMarkersV3);

    // v1, v2 and v4 inputs: edit output never contains sourceVersion or migratedFromV1.
    const fs::path v1Path = gTmpDir / "v07_rt_v1.json";
    const fs::path v2Path = gTmpDir / "v07_rt_v2.json";
    const fs::path v3Path = gTmpDir / "v07_rt_v3.json";
    const fs::path v1Out = gTmpDir / "v07_rt_v1_out.json";
    const fs::path v2Out = gTmpDir / "v07_rt_v2_out.json";
    const fs::path v3Out = gTmpDir / "v07_rt_v3_out.json";
    writeTextFile(v1Path, kMigrationV1);
    json v2Doc = parseJsonOrNull(kBaseV2);
    v2Doc["version"] = 2;
    v2Doc.erase("markers");
    writeTextFile(v2Path, v2Doc.dump());
    writeTextFile(v3Path, kBaseV2);
    for (const auto& p : {v1Out, v2Out, v3Out}) fs::remove(p);
    const RunResult v1Edit = runEdit("v07_rt_v1", v1Path, json::array(), v1Out);
    const RunResult v2Edit = runEdit("v07_rt_v2", v2Path, json::array(), v2Out);
    const RunResult v3Edit = runEdit("v07_rt_v3", v3Path, json::array(), v3Out);
    CHECK_EQ("v0.7.0 roundtrip", "edit v1 input exit 0", v1Edit.exitCode, 0);
    CHECK_EQ("v0.7.0 roundtrip", "edit v2 input exit 0", v2Edit.exitCode, 0);
    CHECK_EQ("v0.7.0 roundtrip", "edit v4 input exit 0", v3Edit.exitCode, 0);
    CHECK_EQ("v0.7.0 roundtrip", "edit v4 input no stderr", v3Edit.err, std::string());
    for (const auto& [label, outPath] : {std::pair<const char*, fs::path>{"v1", v1Out},
                                         {"v2", v2Out}, {"v3", v3Out}}) {
        const std::string text = fs::exists(outPath) ? readTextFile(outPath) : std::string("<missing>");
        CHECK_TRUE("v0.7.0 roundtrip", std::string(label) + " edit output has no sourceVersion",
                   fs::exists(outPath) && text.find("sourceVersion") == std::string::npos);
        CHECK_TRUE("v0.7.0 roundtrip", std::string(label) + " edit output has no migratedFromV1",
                   fs::exists(outPath) && text.find("migratedFromV1") == std::string::npos);
        CHECK_TRUE("v0.7.0 roundtrip", std::string(label) + " edit output is version 5",
                   fs::exists(outPath) && parseJsonOrNull(text).value("version", -1) == 5);
    }
}

void testV07V2ToV3Migration() {
    const std::string notice = "note: migrated project from version 2 to version 5\n";
    const fs::path v2Path = gTmpDir / "v07_v2_mig.json";
    const fs::path v2Out = gTmpDir / "v07_v2_mig_out.json";
    const fs::path queryPath = gTmpDir / "v07_v2_mig_query.json";
    json v2Doc = parseJsonOrNull(kBaseV2);
    v2Doc["version"] = 2;
    v2Doc.erase("markers");
    writeTextFile(v2Path, v2Doc.dump());
    writeTextFile(queryPath, R"({"schema":1,"queries":[{"op":"list_markers"}]})");
    fs::remove(v2Out);

    // show / edit / query all migrate v2 -> v4 and print the exact notice on stderr.
    const RunResult showRun = runCli({"show", v2Path.string()});
    CHECK_EQ("FR-7 migration", "show v2 exit 0", showRun.exitCode, 0);
    CHECK_EQ("FR-7 migration", "show v2 exact migration notice", showRun.err, notice);
    CHECK_EQ("FR-7 migration", "show v2 summary", showRun.out,
             std::string("ppq=960 tracks=2 clips=2 notes=3 controlEvents=2\n"));

    const RunResult editRun = runEdit("v07_v2_mig", v2Path, json::array(), v2Out);
    CHECK_EQ("FR-7 migration", "edit v2 exit 0", editRun.exitCode, 0);
    CHECK_EQ("FR-7 migration", "edit v2 exact migration notice", editRun.err, notice);
    CHECK_EQ("FR-7 migration", "edit v2 summary", editRun.out,
             std::string("tracks=2 notes=3 controlEvents=2 created=\n"));
    const std::string saved = fs::exists(v2Out) ? readTextFile(v2Out) : std::string("<missing>");
    const json parsed = parseJsonOrNull(saved);
    CHECK_EQ("FR-7 migration", "v2 migrated output version 5", parsed.value("version", -1), 5);
    CHECK_EQ("FR-7 migration", "v2 migrated output empty markers", parsed.contains("markers") ? parsed["markers"].size() : 99U, 0U);
    CHECK_TRUE("FR-7 migration", "v2 migrated output has empty markers text",
               saved.find("\"markers\": [\n  ],\n") != std::string::npos);
    CHECK_EQ("FR-7 migration", "v2 migrated output collapses to canonical v4 text", saved, kBaseV2);

    if (fs::exists(v2Out)) {
        const RunResult reread = runCli({"show", v2Out.string()});
        CHECK_EQ("FR-7 migration", "re-read migrated v4 exit 0", reread.exitCode, 0);
        CHECK_EQ("FR-7 migration", "re-read migrated v4 no notice", reread.err, std::string());
    } else {
        CHECK_TRUE("FR-7 migration", "v2 migrated output written", false);
    }

    const RunResult queryRun = runCli({"query", v2Path.string(), queryPath.string()});
    CHECK_EQ("FR-7 migration", "query v2 exit 0", queryRun.exitCode, 0);
    CHECK_EQ("FR-7 migration", "query v2 exact migration notice", queryRun.err, notice);
    CHECK_EQ("FR-7 migration", "query v2 list_markers empty", queryRun.out, std::string("[[]]\n"));

    // A v2 document carrying a markers array is accepted, the markers are discarded.
    const fs::path v2MarkersPath = gTmpDir / "v07_v2_with_markers.json";
    const fs::path v2MarkersOut = gTmpDir / "v07_v2_with_markers_out.json";
    json v2WithMarkers = v2Doc;
    v2WithMarkers["markers"] = json::array({
        json{{"id", "m5"}, {"tick", 0}, {"name", "Intro"}},
        json{{"id", "m6"}, {"tick", 960}, {"name", "Verse"}},
    });
    writeTextFile(v2MarkersPath, v2WithMarkers.dump());
    fs::remove(v2MarkersOut);
    const RunResult markersShow = runCli({"show", v2MarkersPath.string()});
    CHECK_EQ("FR-7 migration", "v2 with markers show exit 0", markersShow.exitCode, 0);
    CHECK_EQ("FR-7 migration", "v2 with markers show exact migration notice", markersShow.err, notice);
    const RunResult markersEdit = runEdit("v07_v2_markers", v2MarkersPath, json::array(), v2MarkersOut);
    CHECK_EQ("FR-7 migration", "v2 with markers edit exit 0", markersEdit.exitCode, 0);
    CHECK_EQ("FR-7 migration", "v2 with markers edit exact migration notice", markersEdit.err, notice);
    const std::string markersSaved = fs::exists(v2MarkersOut) ? readTextFile(v2MarkersOut) : std::string("<missing>");
    CHECK_EQ("FR-7 migration", "v2 markers discarded (saved text equals canonical v4 without markers)",
             markersSaved, kBaseV2);
    const RunResult markersQuery = runCli({"query", v2MarkersPath.string(), queryPath.string()});
    CHECK_EQ("FR-7 migration", "v2 with markers query exit 0", markersQuery.exitCode, 0);
    CHECK_EQ("FR-7 migration", "v2 with markers query list_markers empty", markersQuery.out, std::string("[[]]\n"));
}

void testV07V1ToV3Migration() {
    const fs::path v1Path = gTmpDir / "v07_v1_mig.json";
    const fs::path v1Out = gTmpDir / "v07_v1_mig_out.json";
    writeTextFile(v1Path, kMigrationV1);
    fs::remove(v1Out);
    const RunResult editRun = runEdit("v07_v1_mig", v1Path, json::array(), v1Out);
    CHECK_EQ("FR-7 migration", "v1->v4 edit exit 0", editRun.exitCode, 0);
    CHECK_EQ("FR-7 migration", "v1->v4 edit exact migration notice", editRun.err,
             std::string("note: migrated project from version 1 to version 5\n"));
    CHECK_EQ("FR-7 migration", "v1->v4 edit summary", editRun.out,
             std::string("tracks=2 notes=3 controlEvents=2 created=\n"));
    CHECK_EQ("FR-7 migration", "v1->v4 saved text matches canonical v4 fixture",
             fs::exists(v1Out) ? readTextFile(v1Out) : std::string("<missing>"), kMigrationV3);
    if (fs::exists(v1Out)) {
        const RunResult reread = runCli({"show", v1Out.string()});
        CHECK_EQ("FR-7 migration", "v1->v4 re-read exit 0", reread.exitCode, 0);
        CHECK_EQ("FR-7 migration", "v1->v4 re-read no notice", reread.err, std::string());
    }
}

void testV07MarkerCommands() {
    const std::string queryEmpty = R"({"schema":1,"queries":[{"op":"list_markers"}]})";
    const fs::path projectPath = gTmpDir / "v07_marker_in.json";
    writeTextFile(projectPath, kMarkersV3);
    const fs::path queryPath = gTmpDir / "v07_marker_query.json";
    writeTextFile(queryPath, queryEmpty);

    // One batch exercising add_marker (new m IDs), set_marker (tick only, name only, both, none)
    // and remove_marker; canonical order is tick then lexicographic id.
    const fs::path outPath = gTmpDir / "v07_marker_batch_out.json";
    fs::remove(outPath);
    const json batch = listOf(
        cmd("add_marker", json{{"tick", 240}, {"name", "A"}}),
        cmd("add_marker", json{{"tick", 240}, {"name", "B"}}),
        cmd("add_marker", json{{"tick", 240}, {"name", "C"}}),
        cmd("add_marker", json{{"tick", 240}, {"name", "D"}}),
        cmd("add_marker", json{{"tick", 240}, {"name", "E"}}),
        cmd("set_marker", json{{"markerId", "m7"}, {"tick", 480}}),
        cmd("set_marker", json{{"markerId", "m8"}, {"name", "B2"}}),
        cmd("set_marker", json{{"markerId", "m9"}}),
        cmd("set_marker", json{{"markerId", "m10"}, {"tick", 0}, {"name", "Zero"}}),
        cmd("remove_marker", json{{"markerId", "m11"}}));
    const RunResult run = runEdit("v07_marker_batch", projectPath, batch, outPath);
    CHECK_EQ("v0.7.0 markers", "marker batch exit 0", run.exitCode, 0);
    CHECK_EQ("v0.7.0 markers", "marker batch stderr empty", run.err, std::string());
    CHECK_EQ("v0.7.0 markers", "marker batch summary counts and created ids", run.out,
             std::string("tracks=1 notes=1 controlEvents=1 created=m7,m8,m9,m10,m11\n"));
    CHECK_TRUE("v0.7.0 markers", "marker batch output written", fs::exists(outPath));
    if (!fs::exists(outPath)) return;
    const std::string savedText = readTextFile(outPath);
    const json saved = parseJsonOrNull(savedText);
    CHECK_EQ("v0.7.0 markers", "marker batch nextId in saved JSON", saved.value("nextId", -1), 12);
    CHECK_EQ("v0.7.0 markers", "marker batch saved markers count", saved["markers"].size(), 6U);
    if (saved["markers"].size() == 6U) {
        CHECK_EQ("v0.7.0 markers", "saved marker 0 id", saved["markers"][0].value("id", ""), std::string("m10"));
        CHECK_EQ("v0.7.0 markers", "saved marker 0 tick", saved["markers"][0].value("tick", -1), 0);
        CHECK_EQ("v0.7.0 markers", "saved marker 0 name", saved["markers"][0].value("name", ""), std::string("Zero"));
        CHECK_EQ("v0.7.0 markers", "saved marker 1 id", saved["markers"][1].value("id", ""), std::string("m5"));
        CHECK_EQ("v0.7.0 markers", "saved marker 2 id", saved["markers"][2].value("id", ""), std::string("m8"));
        CHECK_EQ("v0.7.0 markers", "saved marker 2 name updated", saved["markers"][2].value("name", ""), std::string("B2"));
        CHECK_EQ("v0.7.0 markers", "saved marker 3 id", saved["markers"][3].value("id", ""), std::string("m9"));
        CHECK_EQ("v0.7.0 markers", "saved marker 3 name kept", saved["markers"][3].value("name", ""), std::string("C"));
        CHECK_EQ("v0.7.0 markers", "saved marker 4 id", saved["markers"][4].value("id", ""), std::string("m7"));
        CHECK_EQ("v0.7.0 markers", "saved marker 4 tick updated", saved["markers"][4].value("tick", -1), 480);
        CHECK_EQ("v0.7.0 markers", "saved marker 4 name kept", saved["markers"][4].value("name", ""), std::string("A"));
        CHECK_EQ("v0.7.0 markers", "saved marker 5 id", saved["markers"][5].value("id", ""), std::string("m6"));
    }
    CHECK_EQ("v0.7.0 markers", "saved marker key order",
             objectKeys(savedText, "markers/0"), (std::vector<std::string>{"id", "tick", "name"}));

    // query list_markers returns the markers in canonical order with id/tick/name key order.
    const RunResult queryRun = runCli({"query", outPath.string(), queryPath.string()});
    CHECK_EQ("v0.7.0 markers", "query markers exit 0", queryRun.exitCode, 0);
    CHECK_EQ("v0.7.0 markers", "query markers stderr empty", queryRun.err, std::string());
    CHECK_EQ("v0.7.0 markers", "query list_markers exact output", queryRun.out,
             std::string("[[{\"id\":\"m10\",\"tick\":0,\"name\":\"Zero\"},{\"id\":\"m5\",\"tick\":0,\"name\":\"Intro\"},"
                         "{\"id\":\"m8\",\"tick\":240,\"name\":\"B2\"},{\"id\":\"m9\",\"tick\":240,\"name\":\"C\"},"
                         "{\"id\":\"m7\",\"tick\":480,\"name\":\"A\"},{\"id\":\"m6\",\"tick\":960,\"name\":\"Verse\"}]]\n"));

    // Two markers added at the same tick sort by id string (m10 before m7).
    const fs::path lexPath = gTmpDir / "v07_marker_lex_out.json";
    fs::remove(lexPath);
    const json lexBatch = listOf(
        cmd("add_marker", json{{"tick", 240}, {"name", "M7"}}),
        cmd("add_marker", json{{"tick", 240}, {"name", "M8"}}),
        cmd("add_marker", json{{"tick", 240}, {"name", "M9"}}),
        cmd("add_marker", json{{"tick", 240}, {"name", "M10"}}));
    const RunResult lexRun = runEdit("v07_marker_lex", projectPath, lexBatch, lexPath);
    CHECK_EQ("v0.7.0 markers", "same-tick marker batch exit 0", lexRun.exitCode, 0);
    CHECK_EQ("v0.7.0 markers", "same-tick marker batch summary", lexRun.out,
             std::string("tracks=1 notes=1 controlEvents=1 created=m7,m8,m9,m10\n"));
    if (fs::exists(lexPath)) {
        const RunResult lexQuery = runCli({"query", lexPath.string(), queryPath.string()});
        CHECK_EQ("v0.7.0 markers", "same-tick markers query exit 0", lexQuery.exitCode, 0);
        CHECK_EQ("v0.7.0 markers", "same-tick markers sorted by id string", lexQuery.out,
                 std::string("[[{\"id\":\"m5\",\"tick\":0,\"name\":\"Intro\"},{\"id\":\"m10\",\"tick\":240,\"name\":\"M10\"},"
                             "{\"id\":\"m7\",\"tick\":240,\"name\":\"M7\"},{\"id\":\"m8\",\"tick\":240,\"name\":\"M8\"},"
                             "{\"id\":\"m9\",\"tick\":240,\"name\":\"M9\"},{\"id\":\"m6\",\"tick\":960,\"name\":\"Verse\"}]]\n"));
    } else {
        CHECK_TRUE("v0.7.0 markers", "same-tick marker batch output written", false);
    }

    // session batch adds a marker; query and save see it.
    const fs::path sessionCmds = gTmpDir / "v07_session_marker_cmds.json";
    const fs::path sessionOut = gTmpDir / "v07_session_marker_out.json";
    writeTextFile(sessionCmds, commandFile(listOf(cmd("add_marker", json{{"tick", 480}, {"name", "Bridge"}}))).dump());
    fs::remove(sessionOut);
    const std::string script =
        "batch " + sessionCmds.string() + "\n"
        "save " + sessionOut.string() + "\n"
        "quit\n";
    const RunResult sessionRun = runCliWithStdin({"session", projectPath.string()}, script);
    CHECK_EQ("v0.7.0 markers", "session batch add_marker exit 0", sessionRun.exitCode, 0);
    CHECK_EQ("v0.7.0 markers", "session batch add_marker stderr empty", sessionRun.err, std::string());
    CHECK_EQ("v0.7.0 markers", "session batch add_marker output", sessionRun.out,
             std::string("applied: tracks=1 notes=1 controlEvents=1 created=m7\nsaved: ") +
                 sessionOut.string() + "\n");
    CHECK_TRUE("v0.7.0 markers", "session save wrote project", fs::exists(sessionOut));
    if (fs::exists(sessionOut)) {
        const RunResult sessionQuery = runCli({"query", sessionOut.string(), queryPath.string()});
        CHECK_EQ("v0.7.0 markers", "session saved markers visible via query exit 0", sessionQuery.exitCode, 0);
        CHECK_EQ("v0.7.0 markers", "session saved markers visible via query", sessionQuery.out,
                 std::string("[[{\"id\":\"m5\",\"tick\":0,\"name\":\"Intro\"},"
                             "{\"id\":\"m7\",\"tick\":480,\"name\":\"Bridge\"},"
                             "{\"id\":\"m6\",\"tick\":960,\"name\":\"Verse\"}]]\n"));
    }

    // Marker command errors: unknown markerId, empty name, tick out of range -> non-zero, no output.
    const fs::path errOut = gTmpDir / "v07_marker_err_out.json";
    struct ErrCase {
        const char* name;
        json commands;
        const char* stderrText;
    };
    const std::vector<ErrCase> errCases = {
        {"remove unknown markerId",
         listOf(cmd("add_marker", json{{"tick", 10}, {"name", "Keep"}}),
                cmd("remove_marker", json{{"markerId", "m99"}})),
         "error: marker 'm99' does not exist\n"},
        {"set unknown markerId",
         listOf(cmd("set_marker", json{{"markerId", "m99"}, {"tick", 0}})),
         "error: marker 'm99' does not exist\n"},
        {"add empty name",
         listOf(cmd("add_marker", json{{"tick", 0}, {"name", ""}})),
         "error: name must not be empty\n"},
        {"set empty name",
         listOf(cmd("set_marker", json{{"markerId", "m5"}, {"name", ""}})),
         "error: name must not be empty\n"},
        {"add tick beyond max",
         listOf(cmd("add_marker", json{{"tick", 268435456}, {"name", "TooLate"}})),
         "error: tick out of range 0..0x0FFFFFFF\n"},
        {"set tick negative",
         listOf(cmd("set_marker", json{{"markerId", "m5"}, {"tick", -1}})),
         "error: tick out of range 0..0x0FFFFFFF\n"},
    };
    for (const auto& c : errCases) {
        fs::remove(errOut);
        const RunResult errRun = runEdit("v07_marker_err", projectPath, c.commands, errOut);
        CHECK_TRUE("v0.7.0 markers", std::string(c.name) + ": non-zero exit", errRun.exitCode != 0);
        CHECK_EQ("v0.7.0 markers", std::string(c.name) + ": exact stderr", errRun.err, std::string(c.stderrText));
        CHECK_EQ("v0.7.0 markers", std::string(c.name) + ": stdout empty", errRun.out, std::string());
        CHECK_TRUE("v0.7.0 markers", std::string(c.name) + ": no output written", !fs::exists(errOut));
    }
}

void testV07ListMarkersQueryOp() {
    const fs::path markersPath = gTmpDir / "v07_list_markers_in.json";
    const fs::path emptyPath = gTmpDir / "v07_list_markers_empty.json";
    writeTextFile(markersPath, kMarkersV3);
    writeTextFile(emptyPath, kEmptyV2);
    const fs::path queryPath = gTmpDir / "v07_list_markers_query.json";

    // Empty project -> [[]].
    writeTextFile(queryPath, R"({"schema":1,"queries":[{"op":"list_markers"}]})");
    const RunResult emptyRun = runCli({"query", emptyPath.string(), queryPath.string()});
    CHECK_EQ("v0.7.0 list_markers", "empty project list_markers exit 0", emptyRun.exitCode, 0);
    CHECK_EQ("v0.7.0 list_markers", "empty project list_markers stderr empty", emptyRun.err, std::string());
    CHECK_EQ("v0.7.0 list_markers", "empty project list_markers output", emptyRun.out, std::string("[[]]\n"));

    // Multiple markers, exact JSON (key order id/tick/name); args omitted and {} equivalent,
    // unknown args fields ignored.
    const std::string expected = "[{\"id\":\"m5\",\"tick\":0,\"name\":\"Intro\"},"
                                 "{\"id\":\"m6\",\"tick\":960,\"name\":\"Verse\"}]";
    writeTextFile(queryPath, R"({"schema":1,"queries":[{"op":"list_markers"}]})");
    const RunResult multiRun = runCli({"query", markersPath.string(), queryPath.string()});
    CHECK_EQ("v0.7.0 list_markers", "list_markers exit 0", multiRun.exitCode, 0);
    CHECK_EQ("v0.7.0 list_markers", "list_markers stderr empty", multiRun.err, std::string());
    CHECK_EQ("v0.7.0 list_markers", "list_markers exact output", multiRun.out, "[" + expected + "]\n");
    CHECK_EQ("v0.7.0 list_markers", "list_markers marker key order",
             objectKeys(multiRun.out, "0/0"), (std::vector<std::string>{"id", "tick", "name"}));

    writeTextFile(queryPath, R"({"schema":1,"queries":[{"op":"list_markers","args":{}}]})");
    const RunResult argsObjRun = runCli({"query", markersPath.string(), queryPath.string()});
    CHECK_EQ("v0.7.0 list_markers", "list_markers args {} exit 0", argsObjRun.exitCode, 0);
    CHECK_EQ("v0.7.0 list_markers", "list_markers args {} output", argsObjRun.out, "[" + expected + "]\n");

    writeTextFile(queryPath, R"({"schema":1,"queries":[{"op":"list_markers","args":{"futureArg":42}}]})");
    const RunResult unknownArgRun = runCli({"query", markersPath.string(), queryPath.string()});
    CHECK_EQ("v0.7.0 list_markers", "list_markers unknown arg ignored exit 0", unknownArgRun.exitCode, 0);
    CHECK_EQ("v0.7.0 list_markers", "list_markers unknown arg ignored output",
             unknownArgRun.out, "[" + expected + "]\n");

    // Mixed with the existing 8 query ops: results returned in order.
    writeTextFile(queryPath,
                  R"({"schema":1,"queries":[{"op":"get_project_summary"},{"op":"list_tracks"},)"
                  R"({"op":"get_track","args":{"trackId":"t1"}},{"op":"get_clip","args":{"clipId":"c2"}},)"
                  R"({"op":"get_clip_notes","args":{"clipId":"c2"}},)"
                  R"({"op":"get_clip_control_events","args":{"clipId":"c2"}},)"
                  R"({"op":"get_track_automation","args":{"trackId":"t1"}},)"
                  R"({"op":"get_timeline"},{"op":"list_markers"}]})");
    const RunResult mixedRun = runCli({"query", markersPath.string(), queryPath.string()});
    CHECK_EQ("v0.7.0 list_markers", "9-op query exit 0", mixedRun.exitCode, 0);
    CHECK_EQ("v0.7.0 list_markers", "9-op query stderr empty", mixedRun.err, std::string());
    CHECK_EQ("v0.7.0 list_markers", "9-op query exact output", mixedRun.out,
             "[{\"ppq\":960,\"tracks\":1,\"clips\":1,\"notes\":1,\"controlEvents\":1},"
             "[{\"id\":\"t1\",\"name\":\"Piano\",\"channel\":0,\"gain\":1.0,\"pan\":0.0,\"mute\":false,\"solo\":false,"
             "\"route\":\"master\",\"instrument\":{\"id\":\"builtin.synth\",\"preset\":\"default\"},\"effects\":[],\"clips\":[{\"id\":\"c2\","
             "\"startTick\":0,\"lengthTicks\":960,\"notes\":[{\"id\":\"n3\",\"pitch\":60,\"velocity\":100,\"channel\":0,"
             "\"startTick\":0,\"durationTicks\":480}],\"controlEvents\":[{\"id\":\"e4\",\"tick\":0,\"type\":\"control_change\","
             "\"channel\":0,\"number\":7,\"value\":100}],\"kind\":\"midi\",\"sourceId\":\"\",\"sourceOffsetTicks\":0,\"gain\":1.0,\"fadeInTicks\":0,\"fadeOutTicks\":0,\"loopEnabled\":false,\"loopTicks\":0}],\"automation\":[]}],"
             "{\"id\":\"t1\",\"name\":\"Piano\",\"channel\":0,\"gain\":1.0,\"pan\":0.0,\"mute\":false,\"solo\":false,"
             "\"route\":\"master\",\"instrument\":{\"id\":\"builtin.synth\",\"preset\":\"default\"},\"effects\":[],\"clips\":[{\"id\":\"c2\","
             "\"startTick\":0,\"lengthTicks\":960,\"notes\":[{\"id\":\"n3\",\"pitch\":60,\"velocity\":100,\"channel\":0,"
             "\"startTick\":0,\"durationTicks\":480}],\"controlEvents\":[{\"id\":\"e4\",\"tick\":0,\"type\":\"control_change\","
             "\"channel\":0,\"number\":7,\"value\":100}],\"kind\":\"midi\",\"sourceId\":\"\",\"sourceOffsetTicks\":0,\"gain\":1.0,\"fadeInTicks\":0,\"fadeOutTicks\":0,\"loopEnabled\":false,\"loopTicks\":0}],\"automation\":[]},"
             "{\"id\":\"c2\",\"startTick\":0,\"lengthTicks\":960,\"notes\":[{\"id\":\"n3\",\"pitch\":60,\"velocity\":100,"
             "\"channel\":0,\"startTick\":0,\"durationTicks\":480}],\"controlEvents\":[{\"id\":\"e4\",\"tick\":0,"
             "\"type\":\"control_change\",\"channel\":0,\"number\":7,\"value\":100}],\"kind\":\"midi\",\"sourceId\":\"\",\"sourceOffsetTicks\":0,\"gain\":1.0,\"fadeInTicks\":0,\"fadeOutTicks\":0,\"loopEnabled\":false,\"loopTicks\":0},"
             "[{\"id\":\"n3\",\"pitch\":60,\"velocity\":100,\"channel\":0,\"startTick\":0,\"durationTicks\":480}],"
             "[{\"id\":\"e4\",\"tick\":0,\"type\":\"control_change\",\"channel\":0,\"number\":7,\"value\":100}],"
             "[],{\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],\"timeSignatures\":[{\"tick\":0,"
             "\"numerator\":4,\"denominator\":4}],\"keySignatures\":[]}," + expected + "]\n");

    // Non-object args (array, null, string, number) fail with the documented error and no stdout.
    for (const char* badArgs : {"[]", "null", "\"x\"", "1"}) {
        writeTextFile(queryPath, std::string(R"({"schema":1,"queries":[{"op":"list_markers","args":)") + badArgs + "}]}");
        const RunResult badRun = runCli({"query", markersPath.string(), queryPath.string()});
        CHECK_TRUE("v0.7.0 list_markers", std::string("args ") + badArgs + ": non-zero exit", badRun.exitCode != 0);
        CHECK_EQ("v0.7.0 list_markers", std::string("args ") + badArgs + ": exact stderr", badRun.err,
                 std::string("error: Query JSON: queries[0].args must be an object\n"));
        CHECK_EQ("v0.7.0 list_markers", std::string("args ") + badArgs + ": stdout empty", badRun.out, std::string());
    }
}

void testV07QuantizeNotes() {
    const fs::path projectPath = gTmpDir / "v07_quantize_in.json";
    const fs::path outPath = gTmpDir / "v07_quantize_out.json";
    auto makeQuantizeDoc = [](std::int64_t clipStart, std::int64_t clipLength, const json& notes) {
        json clip = v2Clip("c2", clipStart, clipLength, notes);
        clip["controlEvents"] = json::array();
        json project = v2Project(json::array({v2Track("t1", json::array({clip}))}));
        project["nextId"] = 10;
        return project;
    };
    // Notes at 0/119/120/240/360/480 (duration 60, channel/pitch/velocity all distinct).
    const json sixNotes = json::array({
        v2Note("n3", 60, 100, 0, 60, 0),
        v2Note("n4", 61, 99, 119, 60, 1),
        v2Note("n5", 62, 98, 120, 60, 2),
        v2Note("n6", 63, 97, 240, 60, 3),
        v2Note("n7", 64, 96, 360, 60, 4),
        v2Note("n8", 65, 95, 480, 60, 5),
    });
    writeTextFile(projectPath, makeQuantizeDoc(0, 960, sixNotes).dump());

    // Full clip quantize with gridTicks 240: 119 -> 0 (round down), 120 -> 240 and 360 -> 480 (half up).
    fs::remove(outPath);
    const RunResult run = runEdit("v07_quantize", projectPath,
                                  listOf(cmd("quantize_notes", json{{"clipId", "c2"}, {"gridTicks", 240}})), outPath);
    CHECK_EQ("v0.7.0 quantize", "quantize exit 0", run.exitCode, 0);
    CHECK_EQ("v0.7.0 quantize", "quantize stderr empty", run.err, std::string());
    CHECK_EQ("v0.7.0 quantize", "quantize summary allocates no ids", run.out,
             std::string("tracks=1 notes=6 controlEvents=0 created=\n"));
    if (fs::exists(outPath)) {
        const RunResult notesRun = runCli({"notes", outPath.string(), "c2"});
        CHECK_EQ("v0.7.0 quantize", "quantized notes exit 0", notesRun.exitCode, 0);
        CHECK_EQ("v0.7.0 quantize", "quantized notes stderr empty", notesRun.err, std::string());
        CHECK_EQ("v0.7.0 quantize", "quantized notes exact output", notesRun.out,
                 std::string("[{\"id\":\"n3\",\"pitch\":60,\"velocity\":100,\"channel\":0,\"startTick\":0,\"durationTicks\":60},"
                             "{\"id\":\"n4\",\"pitch\":61,\"velocity\":99,\"channel\":1,\"startTick\":0,\"durationTicks\":60},"
                             "{\"id\":\"n5\",\"pitch\":62,\"velocity\":98,\"channel\":2,\"startTick\":240,\"durationTicks\":60},"
                             "{\"id\":\"n6\",\"pitch\":63,\"velocity\":97,\"channel\":3,\"startTick\":240,\"durationTicks\":60},"
                             "{\"id\":\"n7\",\"pitch\":64,\"velocity\":96,\"channel\":4,\"startTick\":480,\"durationTicks\":60},"
                             "{\"id\":\"n8\",\"pitch\":65,\"velocity\":95,\"channel\":5,\"startTick\":480,\"durationTicks\":60}]\n"));
    } else {
        CHECK_TRUE("v0.7.0 quantize", "quantize output written", false);
    }

    // noteIds subset: only n4 moves (119 -> 0); the rest keep their start ticks.
    const fs::path subsetOut = gTmpDir / "v07_quantize_subset_out.json";
    fs::remove(subsetOut);
    const RunResult subsetRun = runEdit("v07_quantize_subset", projectPath,
        listOf(cmd("quantize_notes", json{{"clipId", "c2"}, {"gridTicks", 240}, {"noteIds", json::array({"n4"})}})),
        subsetOut);
    CHECK_EQ("v0.7.0 quantize", "quantize subset exit 0", subsetRun.exitCode, 0);
    CHECK_EQ("v0.7.0 quantize", "quantize subset stderr empty", subsetRun.err, std::string());
    if (fs::exists(subsetOut)) {
        const RunResult notesRun = runCli({"notes", subsetOut.string(), "c2"});
        CHECK_EQ("v0.7.0 quantize", "quantize subset notes exact output", notesRun.out,
                 std::string("[{\"id\":\"n3\",\"pitch\":60,\"velocity\":100,\"channel\":0,\"startTick\":0,\"durationTicks\":60},"
                             "{\"id\":\"n4\",\"pitch\":61,\"velocity\":99,\"channel\":1,\"startTick\":0,\"durationTicks\":60},"
                             "{\"id\":\"n5\",\"pitch\":62,\"velocity\":98,\"channel\":2,\"startTick\":120,\"durationTicks\":60},"
                             "{\"id\":\"n6\",\"pitch\":63,\"velocity\":97,\"channel\":3,\"startTick\":240,\"durationTicks\":60},"
                             "{\"id\":\"n7\",\"pitch\":64,\"velocity\":96,\"channel\":4,\"startTick\":360,\"durationTicks\":60},"
                             "{\"id\":\"n8\",\"pitch\":65,\"velocity\":95,\"channel\":5,\"startTick\":480,\"durationTicks\":60}]\n"));
    } else {
        CHECK_TRUE("v0.7.0 quantize", "quantize subset output written", false);
    }

    // Errors: gridTicks out of range (0 and kMaxTick + 1) -> non-zero, no output.
    const fs::path errOut = gTmpDir / "v07_quantize_err_out.json";
    for (const std::int64_t badGrid : {std::int64_t{0}, std::int64_t{268435456}}) {
        fs::remove(errOut);
        const RunResult errRun = runEdit("v07_quantize_err", projectPath,
            listOf(cmd("quantize_notes", json{{"clipId", "c2"}, {"gridTicks", badGrid}})), errOut);
        const std::string label = "gridTicks " + std::to_string(badGrid);
        CHECK_TRUE("v0.7.0 quantize", label + ": non-zero exit", errRun.exitCode != 0);
        CHECK_EQ("v0.7.0 quantize", label + ": exact stderr", errRun.err,
                 std::string("error: gridTicks out of range 1..0x0FFFFFFF\n"));
        CHECK_EQ("v0.7.0 quantize", label + ": stdout empty", errRun.out, std::string());
        CHECK_TRUE("v0.7.0 quantize", label + ": no output written", !fs::exists(errOut));
    }

    // Non-zero clip start: relative 0 (absolute 100) snaps to 0 -> relative -100, which fails.
    const fs::path shiftedPath = gTmpDir / "v07_quantize_shifted_in.json";
    const json shiftedNotes = json::array({
        v2Note("n3", 60, 100, 0, 60, 0),
        v2Note("n4", 61, 99, 20, 60, 1),
    });
    writeTextFile(shiftedPath, makeQuantizeDoc(100, 860, shiftedNotes).dump());
    fs::remove(errOut);
    const RunResult negRun = runEdit("v07_quantize_neg", shiftedPath,
        listOf(cmd("quantize_notes", json{{"clipId", "c2"}, {"gridTicks", 240}})), errOut);
    CHECK_TRUE("v0.7.0 quantize", "nonzero clip start negative relative tick: non-zero exit", negRun.exitCode != 0);
    CHECK_EQ("v0.7.0 quantize", "nonzero clip start negative relative tick: exact stderr", negRun.err,
             std::string("error: note 'n3' would fall outside clip tick range after quantize\n"));
    CHECK_EQ("v0.7.0 quantize", "nonzero clip start negative relative tick: stdout empty", negRun.out, std::string());
    CHECK_TRUE("v0.7.0 quantize", "nonzero clip start negative relative tick: no output written", !fs::exists(errOut));

    // Non-zero clip start elsewhere: relative 20 (absolute 120) snaps to 240 -> relative 140.
    const fs::path shiftOut = gTmpDir / "v07_quantize_shift_out.json";
    fs::remove(shiftOut);
    const RunResult shiftRun = runEdit("v07_quantize_shift", shiftedPath,
        listOf(cmd("quantize_notes", json{{"clipId", "c2"}, {"gridTicks", 240}, {"noteIds", json::array({"n4"})}})),
        shiftOut);
    CHECK_EQ("v0.7.0 quantize", "nonzero clip start subset exit 0", shiftRun.exitCode, 0);
    if (fs::exists(shiftOut)) {
        const RunResult notesRun = runCli({"notes", shiftOut.string(), "c2"});
        CHECK_EQ("v0.7.0 quantize", "nonzero clip start subset exact output", notesRun.out,
                 std::string("[{\"id\":\"n3\",\"pitch\":60,\"velocity\":100,\"channel\":0,\"startTick\":0,\"durationTicks\":60},"
                             "{\"id\":\"n4\",\"pitch\":61,\"velocity\":99,\"channel\":1,\"startTick\":140,\"durationTicks\":60}]\n"));
    } else {
        CHECK_TRUE("v0.7.0 quantize", "nonzero clip start subset output written", false);
    }
}

void testV07SplitAndMergeClips() {
    // Fixture: t1/c2 (0..1920) with n3 0..240, n4 480..960, n5 900..1380 and e6@120, e7@960;
    // t8/c9 (0..960) empty, so cross-track merges can be attempted. nextId 10.
    json c2 = v2Clip("c2", 0, 1920, json::array({
        v2Note("n3", 60, 100, 0, 240, 0),
        v2Note("n4", 62, 90, 480, 480, 1),
        v2Note("n5", 64, 80, 900, 480, 2),
    }));
    c2["controlEvents"] = json::array({
        json{{"id", "e6"}, {"tick", 120}, {"type", "control_change"}, {"channel", 0}, {"number", 7}, {"value", 100}},
        json{{"id", "e7"}, {"tick", 960}, {"type", "control_change"}, {"channel", 0}, {"number", 7}, {"value", 64}},
    });
    const json fixture = [&]() {
        json project = v2Project(json::array({
            v2Track("t1", json::array({c2})),
            v2Track("t8", json::array({v2Clip("c9", 0, 960, json::array())})),
        }));
        project["nextId"] = 10;
        return project;
    }();
    const fs::path projectPath = gTmpDir / "v07_split_in.json";
    writeTextFile(projectPath, fixture.dump());

    // split_clip(c2, 960): left c2 0..960 keeps n3/n4, truncates n5 to 60, keeps e6;
    // right new clip c10 960..1920 gets new note n11 (0..420, same pitch/velocity/channel as n5) and e7@0.
    const fs::path splitOut = gTmpDir / "v07_split_out.json";
    fs::remove(splitOut);
    const RunResult splitRun = runEdit("v07_split", projectPath,
        listOf(cmd("split_clip", json{{"clipId", "c2"}, {"tick", 960}})), splitOut);
    CHECK_EQ("v0.7.0 split/merge", "split exit 0", splitRun.exitCode, 0);
    CHECK_EQ("v0.7.0 split/merge", "split stderr empty", splitRun.err, std::string());
    CHECK_EQ("v0.7.0 split/merge", "split summary and created order (new clip first, then new note)", splitRun.out,
             std::string("tracks=2 notes=4 controlEvents=2 created=c10,n11\n"));
    CHECK_TRUE("v0.7.0 split/merge", "split output written", fs::exists(splitOut));
    if (!fs::exists(splitOut)) return;
    const json splitProject = parseJsonOrNull(readTextFile(splitOut));
    CHECK_EQ("v0.7.0 split/merge", "split nextId advances to 12", splitProject.value("nextId", -1), 12);
    CHECK_EQ("v0.7.0 split/merge", "split track t1 has two clips", splitProject["tracks"][0]["clips"].size(), 2U);
    if (splitProject["tracks"][0]["clips"].size() == 2U) {
        const json& left = splitProject["tracks"][0]["clips"][0];
        const json& right = splitProject["tracks"][0]["clips"][1];
        CHECK_EQ("v0.7.0 split/merge", "left clip id", left.value("id", ""), std::string("c2"));
        CHECK_EQ("v0.7.0 split/merge", "left clip startTick", left.value("startTick", -1), 0);
        CHECK_EQ("v0.7.0 split/merge", "left clip lengthTicks", left.value("lengthTicks", -1), 960);
        CHECK_EQ("v0.7.0 split/merge", "left clip notes count", left["notes"].size(), 3U);
        CHECK_EQ("v0.7.0 split/merge", "left clip controls count", left["controlEvents"].size(), 1U);
        CHECK_EQ("v0.7.0 split/merge", "right clip id", right.value("id", ""), std::string("c10"));
        CHECK_EQ("v0.7.0 split/merge", "right clip startTick", right.value("startTick", -1), 960);
        CHECK_EQ("v0.7.0 split/merge", "right clip lengthTicks", right.value("lengthTicks", -1), 960);
        CHECK_EQ("v0.7.0 split/merge", "right clip notes count", right["notes"].size(), 1U);
        CHECK_EQ("v0.7.0 split/merge", "right clip controls count", right["controlEvents"].size(), 1U);
        if (right["notes"].size() == 1U) {
            CHECK_EQ("v0.7.0 split/merge", "right half note id", right["notes"][0].value("id", ""), std::string("n11"));
            CHECK_EQ("v0.7.0 split/merge", "right half note start 0", right["notes"][0].value("startTick", -1), 0);
            CHECK_EQ("v0.7.0 split/merge", "right half note duration 420", right["notes"][0].value("durationTicks", -1), 420);
            CHECK_EQ("v0.7.0 split/merge", "right half note pitch copied", right["notes"][0].value("pitch", -1), 64);
            CHECK_EQ("v0.7.0 split/merge", "right half note velocity copied", right["notes"][0].value("velocity", -1), 80);
            CHECK_EQ("v0.7.0 split/merge", "right half note channel copied", right["notes"][0].value("channel", -1), 2);
        }
    }
    CHECK_EQ("v0.7.0 split/merge", "second track untouched", splitProject["tracks"][1]["clips"].size(), 1U);

    const RunResult splitShow = runCli({"show", splitOut.string()});
    CHECK_EQ("v0.7.0 split/merge", "show after split", splitShow.out,
             std::string("ppq=960 tracks=2 clips=3 notes=4 controlEvents=2\n"));
    const RunResult leftNotes = runCli({"notes", splitOut.string(), "c2"});
    CHECK_EQ("v0.7.0 split/merge", "left clip notes after split", leftNotes.out,
             std::string("[{\"id\":\"n3\",\"pitch\":60,\"velocity\":100,\"channel\":0,\"startTick\":0,\"durationTicks\":240},"
                         "{\"id\":\"n4\",\"pitch\":62,\"velocity\":90,\"channel\":1,\"startTick\":480,\"durationTicks\":480},"
                         "{\"id\":\"n5\",\"pitch\":64,\"velocity\":80,\"channel\":2,\"startTick\":900,\"durationTicks\":60}]\n"));
    const RunResult leftControls = runCli({"controls", splitOut.string(), "c2"});
    CHECK_EQ("v0.7.0 split/merge", "left clip controls after split", leftControls.out,
             std::string("[{\"id\":\"e6\",\"tick\":120,\"type\":\"control_change\",\"channel\":0,\"number\":7,\"value\":100}]\n"));
    const RunResult rightNotes = runCli({"notes", splitOut.string(), "c10"});
    CHECK_EQ("v0.7.0 split/merge", "right clip notes after split", rightNotes.out,
             std::string("[{\"id\":\"n11\",\"pitch\":64,\"velocity\":80,\"channel\":2,\"startTick\":0,\"durationTicks\":420}]\n"));
    const RunResult rightControls = runCli({"controls", splitOut.string(), "c10"});
    CHECK_EQ("v0.7.0 split/merge", "right clip controls after split", rightControls.out,
             std::string("[{\"id\":\"e7\",\"tick\":0,\"type\":\"control_change\",\"channel\":0,\"number\":7,\"value\":64}]\n"));

    // merge_clips(c2, c10): c2 length back to 1920, c10 removed, events shifted to relative ticks.
    const fs::path mergedOut = gTmpDir / "v07_merged_out.json";
    fs::remove(mergedOut);
    const RunResult mergeRun = runEdit("v07_merge", splitOut,
        listOf(cmd("merge_clips", json{{"firstClipId", "c2"}, {"secondClipId", "c10"}})), mergedOut);
    CHECK_EQ("v0.7.0 split/merge", "merge exit 0", mergeRun.exitCode, 0);
    CHECK_EQ("v0.7.0 split/merge", "merge stderr empty", mergeRun.err, std::string());
    CHECK_EQ("v0.7.0 split/merge", "merge summary allocates no ids", mergeRun.out,
             std::string("tracks=2 notes=4 controlEvents=2 created=\n"));
    if (fs::exists(mergedOut)) {
        const json merged = parseJsonOrNull(readTextFile(mergedOut));
        CHECK_EQ("v0.7.0 split/merge", "merge nextId not rewound", merged.value("nextId", -1), 12);
        CHECK_EQ("v0.7.0 split/merge", "merge leaves one clip on t1", merged["tracks"][0]["clips"].size(), 1U);
        if (merged["tracks"][0]["clips"].size() == 1U) {
            CHECK_EQ("v0.7.0 split/merge", "merged clip id c2", merged["tracks"][0]["clips"][0].value("id", ""), std::string("c2"));
            CHECK_EQ("v0.7.0 split/merge", "merged clip lengthTicks restored 1920",
                     merged["tracks"][0]["clips"][0].value("lengthTicks", -1), 1920);
        }
        const RunResult mergedShow = runCli({"show", mergedOut.string()});
        CHECK_EQ("v0.7.0 split/merge", "show after merge", mergedShow.out,
                 std::string("ppq=960 tracks=2 clips=2 notes=4 controlEvents=2\n"));
        const RunResult mergedNotes = runCli({"notes", mergedOut.string(), "c2"});
        CHECK_EQ("v0.7.0 split/merge", "merged clip notes positions", mergedNotes.out,
                 std::string("[{\"id\":\"n3\",\"pitch\":60,\"velocity\":100,\"channel\":0,\"startTick\":0,\"durationTicks\":240},"
                             "{\"id\":\"n4\",\"pitch\":62,\"velocity\":90,\"channel\":1,\"startTick\":480,\"durationTicks\":480},"
                             "{\"id\":\"n5\",\"pitch\":64,\"velocity\":80,\"channel\":2,\"startTick\":900,\"durationTicks\":60},"
                             "{\"id\":\"n11\",\"pitch\":64,\"velocity\":80,\"channel\":2,\"startTick\":960,\"durationTicks\":420}]\n"));
        const RunResult mergedControls = runCli({"controls", mergedOut.string(), "c2"});
        CHECK_EQ("v0.7.0 split/merge", "merged clip control positions", mergedControls.out,
                 std::string("[{\"id\":\"e6\",\"tick\":120,\"type\":\"control_change\",\"channel\":0,\"number\":7,\"value\":100},"
                             "{\"id\":\"e7\",\"tick\":960,\"type\":\"control_change\",\"channel\":0,\"number\":7,\"value\":64}]\n"));
        const RunResult removed = runCli({"notes", mergedOut.string(), "c10"});
        CHECK_TRUE("v0.7.0 split/merge", "merged-away clip c10 no longer exists", removed.exitCode != 0);
    } else {
        CHECK_TRUE("v0.7.0 split/merge", "merge output written", false);
    }

    // Merge errors: different track and non-adjacent clips -> non-zero, no output.
    const fs::path errOut = gTmpDir / "v07_merge_err_out.json";
    fs::remove(errOut);
    const RunResult diffTrack = runEdit("v07_merge_diff_track", projectPath,
        listOf(cmd("merge_clips", json{{"firstClipId", "c2"}, {"secondClipId", "c9"}})), errOut);
    CHECK_TRUE("v0.7.0 split/merge", "merge different track: non-zero exit", diffTrack.exitCode != 0);
    CHECK_EQ("v0.7.0 split/merge", "merge different track: exact stderr", diffTrack.err,
             std::string("error: clip 'c9' is not on the same track as 'c2'\n"));
    CHECK_EQ("v0.7.0 split/merge", "merge different track: stdout empty", diffTrack.out, std::string());
    CHECK_TRUE("v0.7.0 split/merge", "merge different track: no output written", !fs::exists(errOut));

    fs::remove(errOut);
    const RunResult nonAdjacent = runEdit("v07_merge_non_adjacent", splitOut,
        listOf(cmd("add_clip", json{{"trackId", "t1"}, {"startTick", 2400}, {"lengthTicks", 100}}),
               cmd("merge_clips", json{{"firstClipId", "c2"}, {"secondClipId", "c12"}})), errOut);
    CHECK_TRUE("v0.7.0 split/merge", "merge non-adjacent: non-zero exit", nonAdjacent.exitCode != 0);
    CHECK_EQ("v0.7.0 split/merge", "merge non-adjacent: exact stderr", nonAdjacent.err,
             std::string("error: clip 'c12' must start at the end of clip 'c2'\n"));
    CHECK_EQ("v0.7.0 split/merge", "merge non-adjacent: stdout empty", nonAdjacent.out, std::string());
    CHECK_TRUE("v0.7.0 split/merge", "merge non-adjacent: no output written", !fs::exists(errOut));
}

void testV07UnsupportedVersion6() {
    const fs::path inPath = gTmpDir / "v07_version6.json";
    const fs::path outJson = gTmpDir / "v07_version6_edit_out.json";
    const fs::path outMid = gTmpDir / "v07_version6.mid";
    json doc = parseJsonOrNull(kBaseV2);
    doc["version"] = 6;
    writeTextFile(inPath, doc.dump());
    const std::string exactError = "error: Project JSON: unsupported version 6\n";

    const RunResult showRun = runCli({"show", inPath.string()});
    CHECK_TRUE("v0.7.0 version 6", "show version 6 non-zero", showRun.exitCode != 0);
    CHECK_EQ("v0.7.0 version 6", "show version 6 exact stderr", showRun.err, exactError);
    CHECK_EQ("v0.7.0 version 6", "show version 6 stdout empty", showRun.out, std::string());

    fs::remove(outJson);
    const RunResult editRun = runEdit("v07_version6", inPath, json::array(), outJson);
    CHECK_TRUE("v0.7.0 version 6", "edit version 6 non-zero", editRun.exitCode != 0);
    CHECK_EQ("v0.7.0 version 6", "edit version 6 exact stderr", editRun.err, exactError);
    CHECK_TRUE("v0.7.0 version 6", "edit version 6 no output written", !fs::exists(outJson));

    fs::remove(outMid);
    const RunResult exportRun = runCli({"json2midi", inPath.string(), outMid.string()});
    CHECK_TRUE("v0.7.0 version 6", "json2midi version 6 non-zero", exportRun.exitCode != 0);
    CHECK_EQ("v0.7.0 version 6", "json2midi version 6 exact stderr", exportRun.err, exactError);
    CHECK_TRUE("v0.7.0 version 6", "json2midi version 6 no output written", !fs::exists(outMid));
}

// ---------- v0.8.0: audio sources/clips, clip loops, sampler, WAV audio render ----------
// Builds a v5 project with the given audio sources and tracks.
json v4AudioProject(const json& audioSources, const json& tracks) {
    json project;
    project["format"] = "daw.project";
    project["version"] = 5;
    project["ppq"] = 960;
    project["nextId"] = 1000;
    project["tempoMap"] = json::array({{{"tick", 0}, {"microsecondsPerQuarter", 500000}}});
    project["timeSignatures"] = json::array({{{"tick", 0}, {"numerator", 4}, {"denominator", 4}}});
    project["keySignatures"] = json::array();
    project["markers"] = json::array();
    project["audioSources"] = audioSources;
    project["tracks"] = tracks;
    return project;
}

json v4AudioClip(const std::string& id, std::int64_t startTick, std::int64_t lengthTicks,
                 const std::string& sourceId) {
    return json{{"id", id}, {"startTick", startTick}, {"lengthTicks", lengthTicks},
                {"notes", json::array()}, {"controlEvents", json::array()},
                {"kind", "audio"}, {"sourceId", sourceId}, {"sourceOffsetTicks", 0},
                {"gain", 1.0}, {"fadeInTicks", 0}, {"fadeOutTicks", 0},
                {"loopEnabled", false}, {"loopTicks", 0}};
}

void testV08AudioCommandsViaEdit() {
    // Base project with two tracks (t1/c2 Piano, t7/c8 Bass), no audio sources.
    const fs::path basePath = gTmpDir / "v08_base.json";
    writeTextFile(basePath, kBaseV2);
    const fs::path outPath = gTmpDir / "v08_audio_edit_out.json";

    // add_audio_source creates s-prefixed IDs; add_audio_clip creates a clip with defaults.
    fs::remove(outPath);
    const json batch = listOf(
        cmd("add_audio_source", json{{"path", "kick.wav"}, {"sampleRate", 48000}, {"channels", 2}, {"frameCount", 4800}}),
        cmd("add_audio_source", json{{"path", "snare.wav"}, {"sampleRate", 44100}, {"channels", 2}, {"frameCount", 22050}}),
        cmd("add_audio_clip", json{{"trackId", "t1"}, {"startTick", 480}, {"lengthTicks", 480}, {"sourceId", "s10"}}),
        cmd("add_audio_clip", json{{"trackId", "t1"}, {"startTick", 0}, {"lengthTicks", 240}, {"sourceId", "s11"},
                                   {"gain", 0.5}, {"fadeInTicks", 120}, {"fadeOutTicks", 60},
                                   {"loopEnabled", true}, {"loopTicks", 120}}));
    const RunResult run = runEdit("v08_audio_add", basePath, batch, outPath);
    CHECK_EQ("v0.8.0 audio", "audio add batch exit 0", run.exitCode, 0);
    CHECK_EQ("v0.8.0 audio", "audio add batch stderr empty", run.err, std::string());
    CHECK_EQ("v0.8.0 audio", "audio add batch summary tracks/notes/controlEvents/created", run.out,
             std::string("tracks=2 notes=3 controlEvents=2 created=s10,s11,c12,c13\n"));
    CHECK_TRUE("v0.8.0 audio", "audio add batch output written", fs::exists(outPath));
    if (!fs::exists(outPath)) return;
    const json saved = parseJsonOrNull(readTextFile(outPath));
    CHECK_EQ("v0.8.0 audio", "saved version 5", saved.value("version", -1), 5);
    CHECK_EQ("v0.8.0 audio", "saved nextId 14", saved.value("nextId", -1), 14);
    CHECK_EQ("v0.8.0 audio", "saved audioSources count 2", saved["audioSources"].size(), 2U);
    if (saved["audioSources"].size() == 2U) {
        CHECK_EQ("v0.8.0 audio", "source 0 id", saved["audioSources"][0].value("id", ""), std::string("s10"));
        CHECK_EQ("v0.8.0 audio", "source 0 path", saved["audioSources"][0].value("path", ""), std::string("kick.wav"));
        CHECK_EQ("v0.8.0 audio", "source 0 sampleRate", saved["audioSources"][0].value("sampleRate", -1), 48000);
        CHECK_EQ("v0.8.0 audio", "source 0 channels", saved["audioSources"][0].value("channels", -1), 2);
        CHECK_EQ("v0.8.0 audio", "source 0 frameCount", saved["audioSources"][0].value("frameCount", -1), 4800);
        CHECK_EQ("v0.8.0 audio", "source 1 id", saved["audioSources"][1].value("id", ""), std::string("s11"));
        CHECK_EQ("v0.8.0 audio", "source 1 path", saved["audioSources"][1].value("path", ""), std::string("snare.wav"));
        CHECK_EQ("v0.8.0 audio", "source 1 sampleRate", saved["audioSources"][1].value("sampleRate", -1), 44100);
        CHECK_EQ("v0.8.0 audio", "source 1 frameCount", saved["audioSources"][1].value("frameCount", -1), 22050);
    }
    const json* clipDefault = findClip(saved, "c12");
    CHECK_TRUE("v0.8.0 audio", "default audio clip c12 exists", clipDefault != nullptr);
    if (clipDefault) {
        CHECK_EQ("v0.8.0 audio", "c12 kind audio", clipDefault->value("kind", ""), std::string("audio"));
        CHECK_EQ("v0.8.0 audio", "c12 sourceId", clipDefault->value("sourceId", ""), std::string("s10"));
        CHECK_EQ("v0.8.0 audio", "c12 startTick", clipDefault->value("startTick", -1), 480);
        CHECK_EQ("v0.8.0 audio", "c12 lengthTicks", clipDefault->value("lengthTicks", -1), 480);
        CHECK_EQ("v0.8.0 audio", "c12 sourceOffsetTicks default", clipDefault->value("sourceOffsetTicks", -1), 0);
        CHECK_EQ("v0.8.0 audio", "c12 gain default", clipDefault->value("gain", -1.0), 1.0);
        CHECK_EQ("v0.8.0 audio", "c12 fadeInTicks default", clipDefault->value("fadeInTicks", -1), 0);
        CHECK_EQ("v0.8.0 audio", "c12 fadeOutTicks default", clipDefault->value("fadeOutTicks", -1), 0);
        CHECK_EQ("v0.8.0 audio", "c12 loopEnabled default", clipDefault->value("loopEnabled", true), false);
        CHECK_EQ("v0.8.0 audio", "c12 loopTicks default", clipDefault->value("loopTicks", -1), 0);
        CHECK_EQ("v0.8.0 audio", "c12 notes empty", (*clipDefault)["notes"].size(), 0U);
        CHECK_EQ("v0.8.0 audio", "c12 controlEvents empty", (*clipDefault)["controlEvents"].size(), 0U);
    }
    const json* clipFull = findClip(saved, "c13");
    CHECK_TRUE("v0.8.0 audio", "full audio clip c13 exists", clipFull != nullptr);
    if (clipFull) {
        CHECK_EQ("v0.8.0 audio", "c13 sourceId", clipFull->value("sourceId", ""), std::string("s11"));
        CHECK_EQ("v0.8.0 audio", "c13 gain", clipFull->value("gain", -1.0), 0.5);
        CHECK_EQ("v0.8.0 audio", "c13 fadeInTicks", clipFull->value("fadeInTicks", -1), 120);
        CHECK_EQ("v0.8.0 audio", "c13 fadeOutTicks", clipFull->value("fadeOutTicks", -1), 60);
        CHECK_EQ("v0.8.0 audio", "c13 loopEnabled", clipFull->value("loopEnabled", false), true);
        CHECK_EQ("v0.8.0 audio", "c13 loopTicks", clipFull->value("loopTicks", -1), 120);
    }
    // Clips are sorted by startTick then id: c13 (0) before c2 (100) before c12 (480).
    if (saved["tracks"][0]["clips"].size() == 3U) {
        CHECK_EQ("v0.8.0 audio", "track t1 clip order 0", saved["tracks"][0]["clips"][0].value("id", ""), std::string("c13"));
        CHECK_EQ("v0.8.0 audio", "track t1 clip order 1", saved["tracks"][0]["clips"][1].value("id", ""), std::string("c2"));
        CHECK_EQ("v0.8.0 audio", "track t1 clip order 2", saved["tracks"][0]["clips"][2].value("id", ""), std::string("c12"));
    } else {
        CHECK_TRUE("v0.8.0 audio", "track t1 has 3 clips", false);
    }
    {
        const std::string savedText = readTextFile(outPath);
        CHECK_TRUE("v0.8.0 audio", "saved text has non-empty audioSources block",
                   savedText.find("  \"audioSources\": [\n    { \"id\": \"s10\"") != std::string::npos);
        CHECK_TRUE("v0.8.0 audio", "saved text audioSources before tracks",
                   savedText.find("\"audioSources\"") < savedText.find("\"tracks\""));
    }

    // get_clip query returns the 8 new fields; list_audio_sources returns the sources.
    const fs::path queryPath = gTmpDir / "v08_audio_query.json";
    writeTextFile(queryPath,
                  R"({"schema":1,"queries":[{"op":"list_audio_sources"},{"op":"get_clip","args":{"clipId":"c13"}}]})");
    const RunResult queryRun = runCli({"query", outPath.string(), queryPath.string()});
    CHECK_EQ("v0.8.0 audio", "query audio clip exit 0", queryRun.exitCode, 0);
    CHECK_EQ("v0.8.0 audio", "query audio clip stderr empty", queryRun.err, std::string());
    CHECK_EQ("v0.8.0 audio", "query audio clip exact output", queryRun.out,
             std::string("[[{\"id\":\"s10\",\"path\":\"kick.wav\",\"sampleRate\":48000,\"channels\":2,\"frameCount\":4800},"
                         "{\"id\":\"s11\",\"path\":\"snare.wav\",\"sampleRate\":44100,\"channels\":2,\"frameCount\":22050}],"
                         "{\"id\":\"c13\",\"startTick\":0,\"lengthTicks\":240,\"notes\":[],\"controlEvents\":[],"
                         "\"kind\":\"audio\",\"sourceId\":\"s11\",\"sourceOffsetTicks\":0,\"gain\":0.5,"
                         "\"fadeInTicks\":120,\"fadeOutTicks\":60,\"loopEnabled\":true,\"loopTicks\":120}]\n"));

    const RunResult showAudioRun = runCli({"show", outPath.string()});
    CHECK_EQ("v0.8.0 audio", "show after audio add exit 0", showAudioRun.exitCode, 0);
    CHECK_EQ("v0.8.0 audio", "show line unchanged by audio (no source count)", showAudioRun.out,
             std::string("ppq=960 tracks=2 clips=4 notes=3 controlEvents=2\n"));
    writeTextFile(queryPath, R"({"schema":1,"queries":[{"op":"get_project_summary"}]})");
    const RunResult summaryRun = runCli({"query", outPath.string(), queryPath.string()});
    CHECK_EQ("v0.8.0 audio", "summary query exit 0", summaryRun.exitCode, 0);
    CHECK_EQ("v0.8.0 audio", "summary shape unchanged (no audioSources count)", summaryRun.out,
             std::string("[{\"ppq\":960,\"tracks\":2,\"clips\":4,\"notes\":3,\"controlEvents\":2}]\n"));

    // set_audio_clip changes only given fields; set_clip_loop works for audio and midi clips.
    const fs::path out2 = gTmpDir / "v08_audio_edit_out2.json";
    fs::remove(out2);
    const json batch2 = listOf(
        cmd("set_audio_clip", json{{"clipId", "c13"}, {"sourceId", "s10"}, {"sourceOffsetTicks", 60},
                                   {"gain", 0.25}, {"fadeInTicks", 30}, {"fadeOutTicks", 10}}),
        cmd("set_clip_loop", json{{"clipId", "c13"}, {"loopEnabled", false}, {"loopTicks", 0}}),
        cmd("set_clip_loop", json{{"clipId", "c2"}, {"loopEnabled", true}, {"loopTicks", 240}}),
        cmd("move_clip", json{{"clipId", "c13"}, {"startTick", 960}}),
        cmd("resize_clip", json{{"clipId", "c13"}, {"lengthTicks", 120}}));
    const RunResult run2 = runEdit("v08_audio_set", outPath, batch2, out2);
    CHECK_EQ("v0.8.0 audio", "audio set batch exit 0", run2.exitCode, 0);
    CHECK_EQ("v0.8.0 audio", "audio set batch stderr empty", run2.err, std::string());
    CHECK_EQ("v0.8.0 audio", "audio set batch summary", run2.out,
             std::string("tracks=2 notes=3 controlEvents=2 created=\n"));
    if (fs::exists(out2)) {
        const json saved2 = parseJsonOrNull(readTextFile(out2));
        const json* updated = findClip(saved2, "c13");
        CHECK_TRUE("v0.8.0 audio", "updated audio clip c13 exists", updated != nullptr);
        if (updated) {
            CHECK_EQ("v0.8.0 audio", "c13 updated sourceId", updated->value("sourceId", ""), std::string("s10"));
            CHECK_EQ("v0.8.0 audio", "c13 updated sourceOffsetTicks", updated->value("sourceOffsetTicks", -1), 60);
            CHECK_EQ("v0.8.0 audio", "c13 updated gain", updated->value("gain", -1.0), 0.25);
            CHECK_EQ("v0.8.0 audio", "c13 updated fadeInTicks", updated->value("fadeInTicks", -1), 30);
            CHECK_EQ("v0.8.0 audio", "c13 updated fadeOutTicks", updated->value("fadeOutTicks", -1), 10);
            CHECK_EQ("v0.8.0 audio", "c13 loop disabled", updated->value("loopEnabled", true), false);
            CHECK_EQ("v0.8.0 audio", "c13 loopTicks 0", updated->value("loopTicks", -1), 0);
            CHECK_EQ("v0.8.0 audio", "c13 moved startTick", updated->value("startTick", -1), 960);
            CHECK_EQ("v0.8.0 audio", "c13 resized lengthTicks", updated->value("lengthTicks", -1), 120);
            CHECK_EQ("v0.8.0 audio", "c13 notes still empty", (*updated)["notes"].size(), 0U);
        }
        const json* midiLoop = findClip(saved2, "c2");
        CHECK_TRUE("v0.8.0 audio", "midi clip c2 exists", midiLoop != nullptr);
        if (midiLoop) {
            CHECK_EQ("v0.8.0 audio", "c2 loopEnabled true", midiLoop->value("loopEnabled", false), true);
            CHECK_EQ("v0.8.0 audio", "c2 loopTicks 240", midiLoop->value("loopTicks", -1), 240);
            CHECK_EQ("v0.8.0 audio", "c2 midi fields unchanged", midiLoop->value("kind", ""), std::string("midi"));
        }
        // set_audio_clip with no optional fields succeeds and leaves content unchanged.
        const fs::path out3 = gTmpDir / "v08_audio_noop_out.json";
        fs::remove(out3);
        const RunResult noop = runEdit("v08_audio_noop", out2,
            listOf(cmd("set_audio_clip", json{{"clipId", "c13"}})), out3);
        CHECK_EQ("v0.8.0 audio", "set_audio_clip no fields exit 0", noop.exitCode, 0);
        CHECK_EQ("v0.8.0 audio", "set_audio_clip no fields stderr empty", noop.err, std::string());
        if (fs::exists(out3)) {
            CHECK_EQ("v0.8.0 audio", "set_audio_clip no fields content unchanged",
                     parseJsonOrNull(readTextFile(out3)), saved2);
        } else {
            CHECK_TRUE("v0.8.0 audio", "set_audio_clip no fields output written", false);
        }
    } else {
        CHECK_TRUE("v0.8.0 audio", "audio set batch output written", false);
    }

    // remove_clip on an audio clip then remove_audio_source succeeds; nextId not reused.
    if (fs::exists(out2)) {
        const fs::path out4 = gTmpDir / "v08_audio_remove_out.json";
        fs::remove(out4);
        const RunResult rmRun = runEdit("v08_audio_remove", out2,
            listOf(cmd("remove_clip", json{{"clipId", "c12"}}),
                   cmd("remove_clip", json{{"clipId", "c13"}}),
                   cmd("remove_audio_source", json{{"sourceId", "s10"}})), out4);
        CHECK_EQ("v0.8.0 audio", "remove unreferenced source exit 0", rmRun.exitCode, 0);
        CHECK_EQ("v0.8.0 audio", "remove unreferenced source stderr empty", rmRun.err, std::string());
        if (fs::exists(out4)) {
            const json rem = parseJsonOrNull(readTextFile(out4));
            CHECK_EQ("v0.8.0 audio", "one source remains", rem["audioSources"].size(), 1U);
            if (rem["audioSources"].size() == 1U) {
                CHECK_EQ("v0.8.0 audio", "remaining source s11", rem["audioSources"][0].value("id", ""), std::string("s11"));
            }
            CHECK_EQ("v0.8.0 audio", "removed source not in use by clip", findClip(rem, "c13") == nullptr, true);
        }
    }
}

void testV08AudioCommandErrorsViaEdit() {
    // A v4 project with source s10 referenced by audio clip c11 on track t1.
    const fs::path projectPath = gTmpDir / "v08_err_project.json";
    const json source = json{{"id", "s10"}, {"path", "kick.wav"}, {"sampleRate", 48000},
                             {"channels", 2}, {"frameCount", 4800}};
    const json clip = v4AudioClip("c11", 480, 480, "s10");
    json midiClip = v2Clip("c2", 0, 480, json::array({v2Note("n3", 60, 100, 0, 240)}));
    const json project = v4AudioProject(
        json::array({source}),
        json::array({v2Track("t1", json::array({midiClip, clip}))}));
    writeTextFile(projectPath, project.dump());
    // Sanity: the fixture itself is accepted with no stderr.
    const RunResult showRun = runCli({"show", projectPath.string()});
    CHECK_EQ("v0.8.0 audio errors", "fixture show exit 0", showRun.exitCode, 0);
    CHECK_EQ("v0.8.0 audio errors", "fixture show stderr empty", showRun.err, std::string());
    CHECK_EQ("v0.8.0 audio errors", "fixture show line", showRun.out,
             std::string("ppq=960 tracks=1 clips=2 notes=1 controlEvents=0\n"));

    const fs::path errOut = gTmpDir / "v08_err_out.json";
    struct ErrCase {
        const char* name;
        json commands;
        const char* stderrText;
    };
    const std::vector<ErrCase> cases = {
        {"remove source in use by audio clip",
         listOf(cmd("remove_audio_source", json{{"sourceId", "s10"}})),
         "error: audio source 's10' is in use\n"},
        {"remove unknown source",
         listOf(cmd("remove_audio_source", json{{"sourceId", "s99"}})),
         "error: audio source 's99' does not exist\n"},
        {"add audio clip unknown source",
         listOf(cmd("add_audio_clip", json{{"trackId", "t1"}, {"startTick", 0}, {"lengthTicks", 480}, {"sourceId", "s99"}})),
         "error: audio clip source 's99' does not exist\n"},
        {"add audio clip empty source",
         listOf(cmd("add_audio_clip", json{{"trackId", "t1"}, {"startTick", 0}, {"lengthTicks", 480}, {"sourceId", ""}})),
         "error: audio clip source '' does not exist\n"},
        {"add audio clip unknown track",
         listOf(cmd("add_audio_clip", json{{"trackId", "t99"}, {"startTick", 0}, {"lengthTicks", 480}, {"sourceId", "s10"}})),
         "error: track 't99' does not exist\n"},
        {"add audio clip loop enabled zero loopTicks",
         listOf(cmd("add_audio_clip", json{{"trackId", "t1"}, {"startTick", 0}, {"lengthTicks", 480},
                                           {"sourceId", "s10"}, {"loopEnabled", true}, {"loopTicks", 0}})),
         "error: clip loopTicks must be positive when loop is enabled\n"},
        {"add audio clip loop disabled nonzero loopTicks",
         listOf(cmd("add_audio_clip", json{{"trackId", "t1"}, {"startTick", 0}, {"lengthTicks", 480},
                                           {"sourceId", "s10"}, {"loopEnabled", false}, {"loopTicks", 10}})),
         "error: clip loopTicks must be 0 when loop is disabled\n"},
        {"add audio clip negative gain",
         listOf(cmd("add_audio_clip", json{{"trackId", "t1"}, {"startTick", 0}, {"lengthTicks", 480},
                                           {"sourceId", "s10"}, {"gain", -0.5}})),
         "error: audio clip gain must not be negative\n"},
        {"add audio clip negative offset",
         listOf(cmd("add_audio_clip", json{{"trackId", "t1"}, {"startTick", 0}, {"lengthTicks", 480},
                                           {"sourceId", "s10"}, {"sourceOffsetTicks", -1}})),
         "error: sourceOffsetTicks out of range 0..0x0FFFFFFF\n"},
        {"add audio clip exceeding kMaxTick",
         listOf(cmd("add_audio_clip", json{{"trackId", "t1"}, {"startTick", 100}, {"lengthTicks", 268435400},
                                           {"sourceId", "s10"}})),
         "error: clip startTick + lengthTicks exceeds 0x0FFFFFFF\n"},
        {"set audio clip on midi clip",
         listOf(cmd("set_audio_clip", json{{"clipId", "c2"}, {"gain", 0.5}})),
         "error: clip 'c2' is not an audio clip\n"},
        {"set audio clip unknown source",
         listOf(cmd("set_audio_clip", json{{"clipId", "c11"}, {"sourceId", "s99"}})),
         "error: audio clip source 's99' does not exist\n"},
        {"set audio clip empty source",
         listOf(cmd("set_audio_clip", json{{"clipId", "c11"}, {"sourceId", ""}})),
         "error: audio clip source '' does not exist\n"},
        {"set clip loop enabled zero loopTicks",
         listOf(cmd("set_clip_loop", json{{"clipId", "c2"}, {"loopEnabled", true}, {"loopTicks", 0}})),
         "error: clip loopTicks must be positive when loop is enabled\n"},
        {"set clip loop disabled nonzero loopTicks",
         listOf(cmd("set_clip_loop", json{{"clipId", "c2"}, {"loopEnabled", false}, {"loopTicks", 10}})),
         "error: clip loopTicks must be 0 when loop is disabled\n"},
        {"set clip loop ticks out of range",
         listOf(cmd("set_clip_loop", json{{"clipId", "c11"}, {"loopEnabled", false}, {"loopTicks", 268435456}})),
         "error: clip loopTicks out of range 0..0x0FFFFFFF\n"},
        {"split audio clip rejected",
         listOf(cmd("split_clip", json{{"clipId", "c11"}, {"tick", 240}})),
         "error: clip 'c11' is not a midi clip\n"},
        {"add notes to audio clip rejected",
         listOf(cmd("add_notes", json{{"clipId", "c11"},
                                      {"notes", json::array({json{{"pitch", 60}, {"velocity", 100},
                                                                  {"startTick", 0}, {"durationTicks", 10}}})}})),
         "error: clip 'c11' is not a midi clip\n"},
        {"sampler instrument unknown source via set_track_instrument",
         listOf(cmd("set_track_instrument", json{{"trackId", "t1"},
                                                 {"instrument", json{{"id", "builtin.sampler"}, {"preset", "s9"}}}})),
         "error: sampler source 's9' does not exist\n"},
        {"sampler instrument unknown source via add_track",
         listOf(cmd("add_track", json{{"name", "Sampler"},
                                      {"instrument", json{{"id", "builtin.sampler"}, {"preset", "s9"}}}})),
         "error: sampler source 's9' does not exist\n"},
    };
    for (const auto& c : cases) {
        fs::remove(errOut);
        const RunResult errRun = runEdit("v08_audio_err", projectPath, c.commands, errOut);
        CHECK_TRUE("v0.8.0 audio errors", std::string(c.name) + ": non-zero exit", errRun.exitCode != 0);
        CHECK_EQ("v0.8.0 audio errors", std::string(c.name) + ": exact stderr", errRun.err, std::string(c.stderrText));
        CHECK_EQ("v0.8.0 audio errors", std::string(c.name) + ": stdout empty", errRun.out, std::string());
        CHECK_TRUE("v0.8.0 audio errors", std::string(c.name) + ": no output written", !fs::exists(errOut));
    }

    // A batch whose later command fails leaves no side effects: the first source add must not persist.
    fs::remove(errOut);
    const RunResult rollback = runEdit("v08_audio_rollback", projectPath,
        listOf(cmd("add_audio_source", json{{"path", "extra.wav"}, {"sampleRate", 48000}, {"channels", 2}, {"frameCount", 10}}),
               cmd("remove_audio_source", json{{"sourceId", "s10"}})), errOut);
    CHECK_EQ("v0.8.0 audio errors", "failed batch exits 1", rollback.exitCode, 1);
    CHECK_EQ("v0.8.0 audio errors", "failed batch stderr", rollback.err,
             std::string("error: audio source 's10' is in use\n"));
    CHECK_TRUE("v0.8.0 audio errors", "failed batch writes nothing", !fs::exists(errOut));

    // A source referenced only by a builtin.sampler track cannot be removed.
    const fs::path samplerPath = gTmpDir / "v08_err_sampler_ref.json";
    writeTextFile(samplerPath, v4AudioProject(
        json::array({source}),
        json::array({v2Track("t1", json::array(), 1.0, 0.0, false, false, "builtin.sampler", "s10")})).dump());
    fs::remove(errOut);
    const RunResult samplerRm = runEdit("v08_audio_err_sampler", samplerPath,
        listOf(cmd("remove_audio_source", json{{"sourceId", "s10"}})), errOut);
    CHECK_EQ("v0.8.0 audio errors", "remove source used by sampler exits 1", samplerRm.exitCode, 1);
    CHECK_EQ("v0.8.0 audio errors", "remove source used by sampler stderr", samplerRm.err,
             std::string("error: audio source 's10' is in use\n"));
    CHECK_TRUE("v0.8.0 audio errors", "remove source used by sampler writes nothing", !fs::exists(errOut));
}

void testV08ListAudioSourcesQuery() {
    const fs::path emptyPath = gTmpDir / "v08_list_sources_empty.json";
    const fs::path projectPath = gTmpDir / "v08_list_sources.json";
    const fs::path queryPath = gTmpDir / "v08_list_sources_query.json";
    writeTextFile(emptyPath, kEmptyV2);

    const json sources = json::array({
        json{{"id", "s5"}, {"path", "tone.wav"}, {"sampleRate", 48000}, {"channels", 2}, {"frameCount", 4}},
        json{{"id", "s10"}, {"path", "dir/kick sweep.wav"}, {"sampleRate", 44100}, {"channels", 2}, {"frameCount", 22050}},
    });
    const json clip = v4AudioClip("c6", 0, 4, "s5");
    writeTextFile(projectPath, v4AudioProject(sources, json::array({v2Track("t1", json::array({clip}))})).dump());

    // Empty project -> [[]].
    writeTextFile(queryPath, R"({"schema":1,"queries":[{"op":"list_audio_sources"}]})");
    const RunResult emptyRun = runCli({"query", emptyPath.string(), queryPath.string()});
    CHECK_EQ("v0.8.0 list_audio_sources", "empty project exit 0", emptyRun.exitCode, 0);
    CHECK_EQ("v0.8.0 list_audio_sources", "empty project stderr empty", emptyRun.err, std::string());
    CHECK_EQ("v0.8.0 list_audio_sources", "empty project output", emptyRun.out, std::string("[[]]\n"));

    // Source array in project order with fixed key order id/path/sampleRate/channels/frameCount.
    const std::string expected =
        "[{\"id\":\"s5\",\"path\":\"tone.wav\",\"sampleRate\":48000,\"channels\":2,\"frameCount\":4},"
        "{\"id\":\"s10\",\"path\":\"dir/kick sweep.wav\",\"sampleRate\":44100,\"channels\":2,\"frameCount\":22050}]";
    const RunResult listRun = runCli({"query", projectPath.string(), queryPath.string()});
    CHECK_EQ("v0.8.0 list_audio_sources", "list_audio_sources exit 0", listRun.exitCode, 0);
    CHECK_EQ("v0.8.0 list_audio_sources", "list_audio_sources stderr empty", listRun.err, std::string());
    CHECK_EQ("v0.8.0 list_audio_sources", "list_audio_sources exact output", listRun.out, "[" + expected + "]\n");
    CHECK_EQ("v0.8.0 list_audio_sources", "list_audio_sources source key order",
             objectKeys(listRun.out, "0/0"),
             (std::vector<std::string>{"id", "path", "sampleRate", "channels", "frameCount"}));
    CHECK_EQ("v0.8.0 list_audio_sources", "list_audio_sources preserves project order",
             objectKeys(listRun.out, "0/1"),
             (std::vector<std::string>{"id", "path", "sampleRate", "channels", "frameCount"}));
    CHECK_TRUE("v0.8.0 list_audio_sources", "second source is s10",
               listRun.out.find("\"id\":\"s10\"") != std::string::npos);

    // args {} and unknown args fields are equivalent.
    writeTextFile(queryPath, R"({"schema":1,"queries":[{"op":"list_audio_sources","args":{}}]})");
    const RunResult argsObjRun = runCli({"query", projectPath.string(), queryPath.string()});
    CHECK_EQ("v0.8.0 list_audio_sources", "args {} exit 0", argsObjRun.exitCode, 0);
    CHECK_EQ("v0.8.0 list_audio_sources", "args {} output", argsObjRun.out, "[" + expected + "]\n");

    writeTextFile(queryPath, R"({"schema":1,"queries":[{"op":"list_audio_sources","args":{"futureArg":42}}]})");
    const RunResult unknownArgRun = runCli({"query", projectPath.string(), queryPath.string()});
    CHECK_EQ("v0.8.0 list_audio_sources", "unknown arg ignored exit 0", unknownArgRun.exitCode, 0);
    CHECK_EQ("v0.8.0 list_audio_sources", "unknown arg ignored output", unknownArgRun.out, "[" + expected + "]\n");

    // Mixed with get_clip: each clip carries the 8 audio fields; source array follows in order.
    writeTextFile(queryPath,
                  R"({"schema":1,"queries":[{"op":"get_clip","args":{"clipId":"c6"}},{"op":"list_audio_sources"}]})");
    const RunResult mixedRun = runCli({"query", projectPath.string(), queryPath.string()});
    CHECK_EQ("v0.8.0 list_audio_sources", "mixed query exit 0", mixedRun.exitCode, 0);
    CHECK_EQ("v0.8.0 list_audio_sources", "mixed query stderr empty", mixedRun.err, std::string());
    CHECK_EQ("v0.8.0 list_audio_sources", "mixed query exact output", mixedRun.out,
             std::string("[{\"id\":\"c6\",\"startTick\":0,\"lengthTicks\":4,\"notes\":[],\"controlEvents\":[],"
                         "\"kind\":\"audio\",\"sourceId\":\"s5\",\"sourceOffsetTicks\":0,\"gain\":1.0,"
                         "\"fadeInTicks\":0,\"fadeOutTicks\":0,\"loopEnabled\":false,\"loopTicks\":0}," +
                         expected + "]\n"));
    // Non-object args (array, null, string, number) fail with the documented error and no stdout.
    for (const char* badArgs : {"[]", "null", "\"x\"", "1"}) {
        writeTextFile(queryPath, std::string(R"({"schema":1,"queries":[{"op":"list_audio_sources","args":)") + badArgs + "}]}");
        const RunResult badRun = runCli({"query", projectPath.string(), queryPath.string()});
        CHECK_TRUE("v0.8.0 list_audio_sources", std::string("args ") + badArgs + ": non-zero exit", badRun.exitCode != 0);
        CHECK_EQ("v0.8.0 list_audio_sources", std::string("args ") + badArgs + ": exact stderr", badRun.err,
                 std::string("error: Query JSON: queries[0].args must be an object\n"));
        CHECK_EQ("v0.8.0 list_audio_sources", std::string("args ") + badArgs + ": stdout empty", badRun.out, std::string());
    }
}

void testV08V3ToV4MigrationNotice() {
    // A v3 document (no audioSources, clips with the 5 original keys) migrates to the canonical v4 fixture.
    json v3Doc = parseJsonOrNull(kBaseV2);
    v3Doc["version"] = 3;
    v3Doc.erase("audioSources");
    for (auto& track : v3Doc["tracks"]) {
        track.erase("effects");
        for (auto& clip : track["clips"]) {
            for (const char* key : {"kind", "sourceId", "sourceOffsetTicks", "gain",
                                    "fadeInTicks", "fadeOutTicks", "loopEnabled", "loopTicks"}) {
                clip.erase(key);
            }
        }
    }
    const fs::path v3Path = gTmpDir / "v08_v3_in.json";
    const fs::path editOut = gTmpDir / "v08_v3_edit_out.json";
    writeTextFile(v3Path, v3Doc.dump());

    const std::string notice = "note: migrated project from version 3 to version 5\n";
    const RunResult showRun = runCli({"show", v3Path.string()});
    CHECK_EQ("v0.8.0 migration", "show v3 exit 0", showRun.exitCode, 0);
    CHECK_EQ("v0.8.0 migration", "show v3 exact migration notice", showRun.err, notice);
    CHECK_EQ("v0.8.0 migration", "show v3 summary", showRun.out,
             std::string("ppq=960 tracks=2 clips=2 notes=3 controlEvents=2\n"));

    fs::remove(editOut);
    const RunResult editRun = runEdit("v08_v3_mig", v3Path, json::array(), editOut);
    CHECK_EQ("v0.8.0 migration", "edit v3 exit 0", editRun.exitCode, 0);
    CHECK_EQ("v0.8.0 migration", "edit v3 exact migration notice", editRun.err, notice);
    CHECK_EQ("v0.8.0 migration", "edit v3 summary", editRun.out,
             std::string("tracks=2 notes=3 controlEvents=2 created=\n"));
    CHECK_TRUE("v0.8.0 migration", "edit v3 output written", fs::exists(editOut));
    if (fs::exists(editOut)) {
        const std::string saved = readTextFile(editOut);
        CHECK_EQ("v0.8.0 migration", "v3 migrated output equals canonical v4 fixture", saved, kBaseV2);
        CHECK_TRUE("v0.8.0 migration", "v3 migrated output version 5 text",
                   saved.find("\"version\": 5,") != std::string::npos);
        CHECK_TRUE("v0.8.0 migration", "v3 migrated output empty audioSources text",
                   saved.find("\"audioSources\": [\n  ],\n") != std::string::npos);
        const json parsed = parseJsonOrNull(saved);
        CHECK_EQ("v0.8.0 migration", "v3 migrated output version 5", parsed.value("version", -1), 5);
        CHECK_EQ("v0.8.0 migration", "v3 migrated output audioSources empty",
                 parsed.contains("audioSources") ? parsed["audioSources"].size() : 99U, 0U);
        const json* clip = findClip(parsed, "c2");
        CHECK_TRUE("v0.8.0 migration", "migrated clip c2 present", clip != nullptr);
        if (clip) {
            CHECK_EQ("v0.8.0 migration", "migrated clip kind midi", clip->value("kind", ""), std::string("midi"));
            CHECK_EQ("v0.8.0 migration", "migrated clip sourceId empty", clip->value("sourceId", "x"), std::string(""));
            CHECK_EQ("v0.8.0 migration", "migrated clip sourceOffsetTicks 0", clip->value("sourceOffsetTicks", -1), 0);
            CHECK_EQ("v0.8.0 migration", "migrated clip gain 1.0", clip->value("gain", -1.0), 1.0);
            CHECK_EQ("v0.8.0 migration", "migrated clip fadeInTicks 0", clip->value("fadeInTicks", -1), 0);
            CHECK_EQ("v0.8.0 migration", "migrated clip fadeOutTicks 0", clip->value("fadeOutTicks", -1), 0);
            CHECK_EQ("v0.8.0 migration", "migrated clip loopEnabled false", clip->value("loopEnabled", true), false);
            CHECK_EQ("v0.8.0 migration", "migrated clip loopTicks 0", clip->value("loopTicks", -1), 0);
        }
        // Re-reading the saved v4 file produces no migration notice.
        const RunResult reread = runCli({"show", editOut.string()});
        CHECK_EQ("v0.8.0 migration", "re-read saved v4 exit 0", reread.exitCode, 0);
        CHECK_EQ("v0.8.0 migration", "re-read saved v4 no notice", reread.err, std::string());
    }
    // notes on a v3 file also prints the v3 -> v4 notice.
    const RunResult notesRun = runCli({"notes", v3Path.string(), "c2"});
    CHECK_EQ("v0.8.0 migration", "notes v3 exit 0", notesRun.exitCode, 0);
    CHECK_EQ("v0.8.0 migration", "notes v3 exact migration notice", notesRun.err, notice);
}

void testV08MidiLoopRender() {
    // clip [0, 480), loop 240: note n3 (rel 0, dur 240) repeats at ticks 0 and 240;
    // note n4 (rel 300 >= loopTicks) is hidden and must not affect the output.
    const json notesWithHidden = json::array({
        v2Note("n3", 60, 100, 0, 240, 0),
        v2Note("n4", 64, 100, 300, 100, 0),
    });
    json loopClip = v2Clip("c2", 0, 480, notesWithHidden);
    loopClip["loopEnabled"] = true;
    loopClip["loopTicks"] = 240;
    const json loopProject = v2Project(json::array({v2Track("t1", json::array({loopClip}))}));

    json noHiddenClip = v2Clip("c2", 0, 480, json::array({v2Note("n3", 60, 100, 0, 240, 0)}));
    noHiddenClip["loopEnabled"] = true;
    noHiddenClip["loopTicks"] = 240;
    const json noHiddenProject = v2Project(json::array({v2Track("t1", json::array({noHiddenClip}))}));

    const RenderFile withHidden = renderProject("v08_loop_hidden", loopProject);
    const RenderFile withoutHidden = renderProject("v08_loop_nohidden", noHiddenProject);
    CHECK_EQ("v0.8.0 loop", "loop render exit 0", withHidden.run.exitCode, 0);
    CHECK_EQ("v0.8.0 loop", "loop render stderr empty", withHidden.run.err, std::string());
    CHECK_EQ("v0.8.0 loop", "loop render exact summary line", withHidden.run.out,
             std::string("rendered: sampleRate=48000 channels=2 frames=14400 duration=0.300s\n"));
    CHECK_EQ("v0.8.0 loop", "loop WAV length 44 + 14400 * 4", withHidden.bytes.size(), static_cast<std::size_t>(57644));
    CHECK_TRUE("v0.8.0 loop", "loop WAV parses as 16-bit stereo RIFF", withHidden.wav.valid);
    if (withHidden.wav.valid) {
        CHECK_EQ("v0.8.0 loop", "loop WAV frame count 14400", withHidden.wav.frameCount, 14400U);
        CHECK_EQ("v0.8.0 loop", "loop WAV data length 57600", readLe32(withHidden.bytes, 40), 57600U);
    }
    CHECK_EQ("v0.8.0 loop", "hidden-note render exit 0", withoutHidden.run.exitCode, 0);
    CHECK_EQ("v0.8.0 loop", "hidden note does not change summary", withoutHidden.run.out, withHidden.run.out);
    CHECK_TRUE("v0.8.0 loop", "hidden note (rel >= loopTicks) produces byte-identical WAV",
               !withoutHidden.bytes.empty() && withoutHidden.bytes == withHidden.bytes);

    // The loop output equals a plain clip containing the two repeated notes explicitly at ticks 0 and 240.
    const json explicitClip = v2Clip("c2", 0, 480, json::array({
        v2Note("n3", 60, 100, 0, 240, 0),
        v2Note("n5", 60, 100, 240, 240, 0),
    }));
    const RenderFile explicitRender = renderProject(
        "v08_loop_explicit", v2Project(json::array({v2Track("t1", json::array({explicitClip}))})));
    CHECK_EQ("v0.8.0 loop", "explicit render exit 0", explicitRender.run.exitCode, 0);
    CHECK_TRUE("v0.8.0 loop", "loop render equals explicit repeated-notes render",
               !explicitRender.bytes.empty() && explicitRender.bytes == withHidden.bytes);
}

void testV08AudioClipAndSamplerRender() {
    // Four-frame source at 48 kHz: frames (16384, 16384) each (0.5 after int16 decode).
    const fs::path wavPath = gTmpDir / "v08_tone.wav";
    writePcmWav(wavPath, {{16384, 16384}, {16384, 16384}, {16384, 16384}, {16384, 16384}});
    const json source = json{{"id", "s5"}, {"path", "v08_tone.wav"}, {"sampleRate", 48000},
                             {"channels", 2}, {"frameCount", 4}};

    // Audio clip: startTick 0, lengthTicks 4 (100 frames), gain 1.0.
    const json audioClip = v4AudioClip("c6", 0, 4, "s5");
    const RenderFile clipRender = renderProject(
        "v08_audio_clip", v4AudioProject(json::array({source}),
                                         json::array({v2Track("t1", json::array({audioClip}))})));
    CHECK_EQ("v0.8.0 audio render", "audio clip render exit 0", clipRender.run.exitCode, 0);
    CHECK_EQ("v0.8.0 audio render", "audio clip render stderr empty", clipRender.run.err, std::string());
    CHECK_EQ("v0.8.0 audio render", "audio clip render exact summary line", clipRender.run.out,
             std::string("rendered: sampleRate=48000 channels=2 frames=100 duration=0.002s\n"));
    CHECK_EQ("v0.8.0 audio render", "audio clip WAV length 44 + 100 * 4", clipRender.bytes.size(),
             static_cast<std::size_t>(44 + 100 * 4));
    CHECK_TRUE("v0.8.0 audio render", "audio clip WAV parses as 16-bit stereo RIFF", clipRender.wav.valid);
    if (clipRender.wav.valid) {
        CHECK_EQ("v0.8.0 audio render", "audio clip WAV frame count 100", clipRender.wav.frameCount, 100U);
        CHECK_EQ("v0.8.0 audio render", "audio clip WAV data length 400", readLe32(clipRender.bytes, 40), 400U);
        for (std::size_t i = 0; i < 4 && i < clipRender.wav.left.size(); ++i) {
            CHECK_EQ("v0.8.0 audio render", "audio clip frame " + std::to_string(i) + " left 16384",
                     clipRender.wav.left[i], static_cast<std::int16_t>(16384));
            CHECK_EQ("v0.8.0 audio render", "audio clip frame " + std::to_string(i) + " right 16384",
                     clipRender.wav.right[i], static_cast<std::int16_t>(16384));
        }
        bool restSilent = true;
        for (std::size_t i = 4; i < clipRender.wav.left.size(); ++i) {
            if (clipRender.wav.left[i] != 0 || clipRender.wav.right[i] != 0) restSilent = false;
        }
        CHECK_TRUE("v0.8.0 audio render", "audio clip frames 4..99 are silent", restSilent);
    }

    // Audio clip gain 0.5 halves the sample.
    json halfClip = v4AudioClip("c6", 0, 4, "s5");
    halfClip["gain"] = 0.5;
    const RenderFile halfRender = renderProject(
        "v08_audio_clip_half", v4AudioProject(json::array({source}),
                                              json::array({v2Track("t1", json::array({halfClip}))})));
    CHECK_EQ("v0.8.0 audio render", "half gain render exit 0", halfRender.run.exitCode, 0);
    CHECK_EQ("v0.8.0 audio render", "half gain render summary", halfRender.run.out,
             std::string("rendered: sampleRate=48000 channels=2 frames=100 duration=0.002s\n"));
    CHECK_TRUE("v0.8.0 audio render", "half gain WAV parses", halfRender.wav.valid);
    if (halfRender.wav.valid) {
        bool firstFour = halfRender.wav.left.size() >= 4;
        for (std::size_t i = 0; firstFour && i < 4; ++i) {
            if (halfRender.wav.left[i] != 8192 || halfRender.wav.right[i] != 8192) firstFour = false;
        }
        CHECK_TRUE("v0.8.0 audio render", "half gain frames 0..3 are 8192", firstFour);
        bool restSilent = true;
        for (std::size_t i = 4; i < halfRender.wav.left.size(); ++i) {
            if (halfRender.wav.left[i] != 0 || halfRender.wav.right[i] != 0) restSilent = false;
        }
        CHECK_TRUE("v0.8.0 audio render", "half gain frames 4..99 are silent", restSilent);
    }

    // Sampler: builtin.sampler preset s5, note pitch 60 velocity 127 duration 4 ticks (100 frames).
    // Root pitch 60 plays 1:1; amplitude 127/127 * 0.1 = 0.1; 16384/32767 * 0.1 -> 1638 in int16.
    const json samplerNote = v2Note("n3", 60, 127, 0, 4, 0);
    const json samplerClip = v2Clip("c6", 0, 4, json::array({samplerNote}));
    const json samplerTrack = v2Track("t1", json::array({samplerClip}), 1.0, 0.0, false, false,
                                      "builtin.sampler", "s5");
    const RenderFile samplerRender = renderProject(
        "v08_sampler", v4AudioProject(json::array({source}), json::array({samplerTrack})));
    CHECK_EQ("v0.8.0 sampler render", "sampler render exit 0", samplerRender.run.exitCode, 0);
    CHECK_EQ("v0.8.0 sampler render", "sampler render stderr empty", samplerRender.run.err, std::string());
    CHECK_EQ("v0.8.0 sampler render", "sampler render exact summary line", samplerRender.run.out,
             std::string("rendered: sampleRate=48000 channels=2 frames=100 duration=0.002s\n"));
    CHECK_EQ("v0.8.0 sampler render", "sampler WAV length 44 + 100 * 4", samplerRender.bytes.size(),
             static_cast<std::size_t>(44 + 100 * 4));
    CHECK_TRUE("v0.8.0 sampler render", "sampler WAV parses as 16-bit stereo RIFF", samplerRender.wav.valid);
    if (samplerRender.wav.valid) {
        CHECK_EQ("v0.8.0 sampler render", "sampler WAV frame count 100", samplerRender.wav.frameCount, 100U);
        for (std::size_t i = 0; i < 4 && i < samplerRender.wav.left.size(); ++i) {
            CHECK_EQ("v0.8.0 sampler render", "sampler frame " + std::to_string(i) + " left 1638",
                     samplerRender.wav.left[i], static_cast<std::int16_t>(1638));
            CHECK_EQ("v0.8.0 sampler render", "sampler frame " + std::to_string(i) + " right 1638",
                     samplerRender.wav.right[i], static_cast<std::int16_t>(1638));
        }
        bool restSilent = true;
        for (std::size_t i = 4; i < samplerRender.wav.left.size(); ++i) {
            if (samplerRender.wav.left[i] != 0 || samplerRender.wav.right[i] != 0) restSilent = false;
        }
        CHECK_TRUE("v0.8.0 sampler render", "sampler frames 4..99 are silent (source exhausted)", restSilent);
    }

    // Ramp source [32767, 16384, -16384, -32767] at pitch 60 velocity 127 maps to
    // [3277, 1638, -1638, -3277] in int16 (sample / 32767 * 0.1 * 32767).
    const fs::path rampPath = gTmpDir / "v08_ramp.wav";
    writePcmWav(rampPath, {{32767, 32767}, {16384, 16384}, {-16384, -16384}, {-32767, -32767}});
    const json rampSource = json{{"id", "s5"}, {"path", "v08_ramp.wav"}, {"sampleRate", 48000},
                                 {"channels", 2}, {"frameCount", 4}};
    const RenderFile rampRender = renderProject(
        "v08_sampler_ramp", v4AudioProject(json::array({rampSource}), json::array({samplerTrack})));
    CHECK_EQ("v0.8.0 sampler render", "ramp render exit 0", rampRender.run.exitCode, 0);
    CHECK_EQ("v0.8.0 sampler render", "ramp render summary", rampRender.run.out,
             std::string("rendered: sampleRate=48000 channels=2 frames=100 duration=0.002s\n"));
    CHECK_TRUE("v0.8.0 sampler render", "ramp WAV parses", rampRender.wav.valid);
    if (rampRender.wav.valid && rampRender.wav.left.size() >= 4) {
        const std::int16_t expected[4] = {3277, 1638, -1638, -3277};
        for (std::size_t i = 0; i < 4; ++i) {
            CHECK_EQ("v0.8.0 sampler render", "ramp frame " + std::to_string(i) + " left",
                     rampRender.wav.left[i], expected[i]);
            CHECK_EQ("v0.8.0 sampler render", "ramp frame " + std::to_string(i) + " right",
                     rampRender.wav.right[i], expected[i]);
        }
    } else {
        CHECK_TRUE("v0.8.0 sampler render", "ramp WAV has at least 4 frames", false);
    }

    // Missing source file: exit 1, stderr names the resolved path, no WAV written.
    const fs::path missingProjectPath = gTmpDir / "v08_missing_source.json";
    const json missingSource = json{{"id", "s5"}, {"path", "v08_does_not_exist.wav"}, {"sampleRate", 48000},
                                    {"channels", 2}, {"frameCount", 4}};
    writeTextFile(missingProjectPath, v4AudioProject(json::array({missingSource}),
                                                     json::array({v2Track("t1", json::array({audioClip}))})).dump());
    const fs::path missingWav = gTmpDir / "v08_missing_source.wav";
    fs::remove(missingWav);
    const RunResult missingRun = runCli({"render", missingProjectPath.string(), missingWav.string()});
    CHECK_EQ("v0.8.0 audio render", "missing source exit 1", missingRun.exitCode, 1);
    CHECK_EQ("v0.8.0 audio render", "missing source stdout empty", missingRun.out, std::string());
    CHECK_TRUE("v0.8.0 audio render", "missing source stderr starts with error: WAV: cannot open file:",
               missingRun.err.rfind("error: WAV: cannot open file:", 0) == 0);
    CHECK_TRUE("v0.8.0 audio render", "missing source stderr names the resolved file",
               missingRun.err.find("v08_does_not_exist.wav") != std::string::npos);
    CHECK_TRUE("v0.8.0 audio render", "missing source writes no WAV", !fs::exists(missingWav));

    // Source metadata mismatch (frameCount 5 vs 4 in the WAV): exit 1, buildRenderSnapshot error.
    const fs::path mismatchProjectPath = gTmpDir / "v08_mismatch_source.json";
    const json mismatchSource = json{{"id", "s5"}, {"path", "v08_tone.wav"}, {"sampleRate", 48000},
                                     {"channels", 2}, {"frameCount", 5}};
    writeTextFile(mismatchProjectPath, v4AudioProject(json::array({mismatchSource}),
                                                      json::array({v2Track("t1", json::array({audioClip}))})).dump());
    const fs::path mismatchWav = gTmpDir / "v08_mismatch_source.wav";
    fs::remove(mismatchWav);
    const RunResult mismatchRun = runCli({"render", mismatchProjectPath.string(), mismatchWav.string()});
    CHECK_EQ("v0.8.0 audio render", "metadata mismatch exit 1", mismatchRun.exitCode, 1);
    CHECK_EQ("v0.8.0 audio render", "metadata mismatch stderr", mismatchRun.err,
             std::string("error: render snapshot: audio data for 's5' does not match the project\n"));
    CHECK_TRUE("v0.8.0 audio render", "metadata mismatch writes no WAV", !fs::exists(mismatchWav));
}

// ---------- v0.9.0: per-track effects (schema v5, effect commands, query, migration, render) ----------

// Exact compact Track JSON (as produced by QueryJson::track) for kBaseV2's t1 with the
// effects [f11 delay(disabled, default parameters), f10 eq(lowGainDb 3, midQ 2.5)].
const char* const kEffectsTrackT1Compact =
    "{\"id\":\"t1\",\"name\":\"Piano\",\"channel\":0,\"gain\":1.0,\"pan\":0.0,\"mute\":false,\"solo\":false,"
    "\"route\":\"master\",\"instrument\":{\"id\":\"builtin.synth\",\"preset\":\"default\"},\"effects\":["
    "{\"id\":\"f11\",\"kind\":\"delay\",\"enabled\":false,\"parameters\":[{\"name\":\"delayMs\",\"value\":250.0},"
    "{\"name\":\"feedback\",\"value\":0.3},{\"name\":\"mix\",\"value\":0.5}]},"
    "{\"id\":\"f10\",\"kind\":\"eq\",\"enabled\":true,\"parameters\":[{\"name\":\"highFreqHz\",\"value\":6000.0},"
    "{\"name\":\"highGainDb\",\"value\":0.0},{\"name\":\"lowFreqHz\",\"value\":120.0},"
    "{\"name\":\"lowGainDb\",\"value\":3.0},{\"name\":\"midFreqHz\",\"value\":1000.0},"
    "{\"name\":\"midGainDb\",\"value\":0.0},{\"name\":\"midQ\",\"value\":2.5}]}],"
    "\"clips\":[{\"id\":\"c2\",\"startTick\":100,\"lengthTicks\":1000,\"notes\":["
    "{\"id\":\"n3\",\"pitch\":60,\"velocity\":100,\"channel\":0,\"startTick\":0,\"durationTicks\":480},"
    "{\"id\":\"n4\",\"pitch\":64,\"velocity\":90,\"channel\":1,\"startTick\":480,\"durationTicks\":200}],"
    "\"controlEvents\":[{\"id\":\"e5\",\"tick\":0,\"type\":\"control_change\",\"channel\":0,\"number\":7,"
    "\"value\":100},{\"id\":\"e6\",\"tick\":100,\"type\":\"program_change\",\"channel\":0,\"program\":3}],"
    "\"kind\":\"midi\",\"sourceId\":\"\",\"sourceOffsetTicks\":0,\"gain\":1.0,\"fadeInTicks\":0,"
    "\"fadeOutTicks\":0,\"loopEnabled\":false,\"loopTicks\":0}],\"automation\":[]}";

const char* const kPlainTrackT7Compact =
    "{\"id\":\"t7\",\"name\":\"Bass\",\"channel\":2,\"gain\":1.0,\"pan\":0.0,\"mute\":false,\"solo\":false,"
    "\"route\":\"master\",\"instrument\":{\"id\":\"builtin.synth\",\"preset\":\"default\"},\"effects\":[],"
    "\"clips\":[{\"id\":\"c8\",\"startTick\":0,\"lengthTicks\":500,\"notes\":["
    "{\"id\":\"n9\",\"pitch\":36,\"velocity\":80,\"channel\":2,\"startTick\":0,\"durationTicks\":500}],"
    "\"controlEvents\":[],\"kind\":\"midi\",\"sourceId\":\"\",\"sourceOffsetTicks\":0,\"gain\":1.0,"
    "\"fadeInTicks\":0,\"fadeOutTicks\":0,\"loopEnabled\":false,\"loopTicks\":0}],\"automation\":[]}";

json v2EffectParam(const std::string& name, double value) {
    return json{{"name", name}, {"value", value}};
}

json v2Effect(const std::string& id, const std::string& kind, bool enabled, const json& parameters) {
    json effect;
    effect["id"] = id;
    effect["kind"] = kind;
    effect["enabled"] = enabled;
    effect["parameters"] = parameters;
    return effect;
}

void testV09EffectsCommandsViaEdit() {
    const fs::path basePath = gTmpDir / "v09_effects_base.json";
    writeTextFile(basePath, kBaseV2);
    const fs::path outPath = gTmpDir / "v09_effects_add_out.json";
    const fs::path outRemoved = gTmpDir / "v09_effects_removed_out.json";
    const fs::path outTrackRemoved = gTmpDir / "v09_effects_track_removed_out.json";

    // kBaseV2 has nextId 10: add_effect eq allocates f10, add_effect delay allocates f11.
    fs::remove(outPath);
    const json batch = listOf(
        cmd("add_effect", json{{"trackId", "t1"}, {"kind", "eq"},
                               {"parameters", listOf(v2EffectParam("lowGainDb", 3.0))}}),
        cmd("add_effect", json{{"trackId", "t1"}, {"kind", "delay"}}),
        cmd("set_effect_enabled", json{{"effectId", "f11"}, {"enabled", false}}),
        cmd("set_effect_param", json{{"effectId", "f10"}, {"name", "midQ"}, {"value", 2.5}}),
        cmd("move_effect", json{{"effectId", "f11"}, {"index", 0}}));
    const RunResult run = runEdit("v09_effects_add", basePath, batch, outPath);
    CHECK_EQ("v0.9.0 effects", "effect batch exit 0", run.exitCode, 0);
    CHECK_EQ("v0.9.0 effects", "effect batch stderr empty", run.err, std::string());
    CHECK_EQ("v0.9.0 effects", "effect batch summary tracks/notes/controlEvents/created", run.out,
             std::string("tracks=2 notes=3 controlEvents=2 created=f10,f11\n"));
    CHECK_TRUE("v0.9.0 effects", "effect batch output written", fs::exists(outPath));
    if (!fs::exists(outPath)) return;

    const std::string savedText = readTextFile(outPath);
    const json saved = parseJsonOrNull(savedText);
    CHECK_EQ("v0.9.0 effects", "saved version 5", saved.value("version", -1), 5);
    CHECK_EQ("v0.9.0 effects", "saved nextId 12 after f10 f11", saved.value("nextId", -1), 12);
    if (saved.is_object() && saved["tracks"].size() == 2U) {
        const json& t1 = saved["tracks"][0];
        CHECK_EQ("v0.9.0 effects", "t1 effects count 2", t1["effects"].size(), 2U);
        const json& t7 = saved["tracks"][1];
        CHECK_EQ("v0.9.0 effects", "t7 effects empty", t7["effects"].size(), 0U);
        if (t1["effects"].size() == 2U) {
            // move_effect reorders the chain: [f11, f10].
            const json& first = t1["effects"][0];
            const json& second = t1["effects"][1];
            CHECK_EQ("v0.9.0 effects", "effect order first id f11", first.value("id", ""), std::string("f11"));
            CHECK_EQ("v0.9.0 effects", "effect order second id f10", second.value("id", ""), std::string("f10"));
            CHECK_EQ("v0.9.0 effects", "f11 kind delay", first.value("kind", ""), std::string("delay"));
            CHECK_EQ("v0.9.0 effects", "f11 enabled false", first.value("enabled", true), false);
            CHECK_EQ("v0.9.0 effects", "f11 parameters count 3", first["parameters"].size(), 3U);
            if (first["parameters"].size() == 3U) {
                CHECK_EQ("v0.9.0 effects", "f11 param 0 delayMs name",
                         first["parameters"][0].value("name", ""), std::string("delayMs"));
                CHECK_EQ("v0.9.0 effects", "f11 param 0 delayMs value",
                         first["parameters"][0].value("value", -1.0), 250.0);
                CHECK_EQ("v0.9.0 effects", "f11 param 1 feedback name",
                         first["parameters"][1].value("name", ""), std::string("feedback"));
                CHECK_EQ("v0.9.0 effects", "f11 param 1 feedback value",
                         first["parameters"][1].value("value", -1.0), 0.3);
                CHECK_EQ("v0.9.0 effects", "f11 param 2 mix name",
                         first["parameters"][2].value("name", ""), std::string("mix"));
                CHECK_EQ("v0.9.0 effects", "f11 param 2 mix value",
                         first["parameters"][2].value("value", -1.0), 0.5);
            }
            CHECK_EQ("v0.9.0 effects", "f10 kind eq", second.value("kind", ""), std::string("eq"));
            CHECK_EQ("v0.9.0 effects", "f10 enabled true", second.value("enabled", false), true);
            CHECK_EQ("v0.9.0 effects", "f10 parameters count 7", second["parameters"].size(), 7U);
            if (second["parameters"].size() == 7U) {
                const char* names[7] = {"highFreqHz", "highGainDb", "lowFreqHz", "lowGainDb",
                                        "midFreqHz", "midGainDb", "midQ"};
                for (int pi = 0; pi < 7; ++pi) {
                    CHECK_EQ("v0.9.0 effects", "f10 param " + std::to_string(pi) + " sorted name",
                             second["parameters"][pi].value("name", ""), std::string(names[pi]));
                }
                CHECK_EQ("v0.9.0 effects", "f10 lowFreqHz default",
                         second["parameters"][2].value("value", -1.0), 120.0);
                CHECK_EQ("v0.9.0 effects", "f10 lowGainDb 3.0",
                         second["parameters"][3].value("value", -99.0), 3.0);
                CHECK_EQ("v0.9.0 effects", "f10 midFreqHz default",
                         second["parameters"][4].value("value", -1.0), 1000.0);
                CHECK_EQ("v0.9.0 effects", "f10 midQ 2.5",
                         second["parameters"][6].value("value", -99.0), 2.5);
            }
        }
    }
    CHECK_TRUE("v0.9.0 effects", "saved text has effects array right after instrument",
               savedText.find("\"instrument\": { \"id\": \"builtin.synth\", \"preset\": \"default\" },\n"
                              "      \"effects\": [") != std::string::npos);
    CHECK_TRUE("v0.9.0 effects", "saved text writes f11 block before f10 block",
               savedText.find("\"id\": \"f11\"") != std::string::npos &&
                   savedText.find("\"id\": \"f11\"") < savedText.find("\"id\": \"f10\""));

    // remove_effect f11 leaves only f10; nextId is not rolled back.
    fs::remove(outRemoved);
    const RunResult removeRun = runEdit("v09_effects_remove", outPath,
        listOf(cmd("remove_effect", json{{"effectId", "f11"}})), outRemoved);
    CHECK_EQ("v0.9.0 effects", "remove_effect exit 0", removeRun.exitCode, 0);
    CHECK_EQ("v0.9.0 effects", "remove_effect stderr empty", removeRun.err, std::string());
    CHECK_EQ("v0.9.0 effects", "remove_effect summary", removeRun.out,
             std::string("tracks=2 notes=3 controlEvents=2 created=\n"));
    if (fs::exists(outRemoved)) {
        const json removed = parseJsonOrNull(readTextFile(outRemoved));
        if (removed.is_object() && removed["tracks"].size() == 2U) {
            CHECK_EQ("v0.9.0 effects", "remove_effect leaves one effect",
                     removed["tracks"][0]["effects"].size(), 1U);
            if (removed["tracks"][0]["effects"].size() == 1U) {
                CHECK_EQ("v0.9.0 effects", "remaining effect id f10",
                         removed["tracks"][0]["effects"][0].value("id", ""), std::string("f10"));
            }
            CHECK_EQ("v0.9.0 effects", "remove_effect keeps nextId", removed.value("nextId", -1), 12);
        }
    } else {
        CHECK_TRUE("v0.9.0 effects", "remove_effect output written", false);
    }

    // remove_track t1 removes its two effects with the track; nextId stays 12.
    fs::remove(outTrackRemoved);
    const RunResult trackRemoveRun = runEdit("v09_effects_track_remove", outPath,
        listOf(cmd("remove_track", json{{"trackId", "t1"}})), outTrackRemoved);
    CHECK_EQ("v0.9.0 effects", "remove_track with effects exit 0", trackRemoveRun.exitCode, 0);
    CHECK_EQ("v0.9.0 effects", "remove_track with effects stderr empty", trackRemoveRun.err, std::string());
    CHECK_EQ("v0.9.0 effects", "remove_track with effects summary", trackRemoveRun.out,
             std::string("tracks=1 notes=1 controlEvents=0 created=\n"));
    if (fs::exists(outTrackRemoved)) {
        const std::string text = readTextFile(outTrackRemoved);
        const json after = parseJsonOrNull(text);
        CHECK_EQ("v0.9.0 effects", "remove_track leaves t7 only", after["tracks"].size(), 1U);
        CHECK_EQ("v0.9.0 effects", "remove_track nextId kept", after.value("nextId", -1), 12);
        CHECK_TRUE("v0.9.0 effects", "removed track effects gone from text",
                   text.find("\"f10\"") == std::string::npos && text.find("\"f11\"") == std::string::npos);
        if (after.is_object() && after["tracks"].size() == 1U) {
            CHECK_EQ("v0.9.0 effects", "remaining track t7", after["tracks"][0].value("id", ""), std::string("t7"));
            CHECK_EQ("v0.9.0 effects", "remaining track effects empty", after["tracks"][0]["effects"].size(), 0U);
        }
    } else {
        CHECK_TRUE("v0.9.0 effects", "remove_track output written", false);
    }

    // All four kinds on the empty track t7: compressor (defaults), reverb (partial parameters),
    // eq (two explicit parameters); truncated kind is the default preset.
    const fs::path outKinds = gTmpDir / "v09_effects_kinds_out.json";
    fs::remove(outKinds);
    const json kindsBatch = listOf(
        cmd("add_effect", json{{"trackId", "t7"}, {"kind", "compressor"}}),
        cmd("add_effect", json{{"trackId", "t7"}, {"kind", "reverb"},
                               {"parameters", listOf(v2EffectParam("roomSize", 0.3),
                                                     v2EffectParam("damping", 0.1),
                                                     v2EffectParam("mix", 0.25))}}),
        cmd("add_effect", json{{"trackId", "t7"}, {"kind", "eq"},
                               {"parameters", listOf(v2EffectParam("highGainDb", -1.5),
                                                     v2EffectParam("lowGainDb", 2.0))}}));
    const RunResult kindsRun = runEdit("v09_effects_kinds", basePath, kindsBatch, outKinds);
    CHECK_EQ("v0.9.0 effects", "add compressor/reverb/eq exit 0", kindsRun.exitCode, 0);
    CHECK_EQ("v0.9.0 effects", "add compressor/reverb/eq stderr empty", kindsRun.err, std::string());
    CHECK_EQ("v0.9.0 effects", "add compressor/reverb/eq summary", kindsRun.out,
             std::string("tracks=2 notes=3 controlEvents=2 created=f10,f11,f12\n"));
    if (fs::exists(outKinds)) {
        const json kinds = parseJsonOrNull(readTextFile(outKinds));
        if (kinds.is_object() && kinds["tracks"].size() == 2U) {
            const json& effs = kinds["tracks"][1]["effects"];
            CHECK_EQ("v0.9.0 effects", "t7 chain has 3 effects in append order", effs.size(), 3U);
            if (effs.size() == 3U) {
                CHECK_EQ("v0.9.0 effects", "t7 chain 0 compressor", effs[0].value("kind", ""),
                         std::string("compressor"));
                CHECK_EQ("v0.9.0 effects", "t7 chain 0 id f10", effs[0].value("id", ""), std::string("f10"));
                CHECK_EQ("v0.9.0 effects", "compressor parameters count 5", effs[0]["parameters"].size(), 5U);
                if (effs[0]["parameters"].size() == 5U) {
                    CHECK_EQ("v0.9.0 effects", "compressor param 0 attackMs name",
                             effs[0]["parameters"][0].value("name", ""), std::string("attackMs"));
                    CHECK_EQ("v0.9.0 effects", "compressor ratio default 4",
                             effs[0]["parameters"][2].value("value", -1.0), 4.0);
                    CHECK_EQ("v0.9.0 effects", "compressor thresholdDb default -18",
                             effs[0]["parameters"][4].value("value", 1.0), -18.0);
                }
                CHECK_EQ("v0.9.0 effects", "t7 chain 1 reverb", effs[1].value("kind", ""),
                         std::string("reverb"));
                CHECK_EQ("v0.9.0 effects", "reverb parameters count 4", effs[1]["parameters"].size(), 4U);
                if (effs[1]["parameters"].size() == 4U) {
                    CHECK_EQ("v0.9.0 effects", "reverb damping 0.1",
                             effs[1]["parameters"][0].value("value", -1.0), 0.1);
                    CHECK_EQ("v0.9.0 effects", "reverb mix 0.25",
                             effs[1]["parameters"][1].value("value", -1.0), 0.25);
                    CHECK_EQ("v0.9.0 effects", "reverb roomSize 0.3",
                             effs[1]["parameters"][2].value("value", -1.0), 0.3);
                    CHECK_EQ("v0.9.0 effects", "reverb width default 1.0",
                             effs[1]["parameters"][3].value("value", -1.0), 1.0);
                }
                CHECK_EQ("v0.9.0 effects", "t7 chain 2 eq", effs[2].value("kind", ""), std::string("eq"));
            }
        }
    } else {
        CHECK_TRUE("v0.9.0 effects", "add compressor/reverb/eq output written", false);
    }
}

void testV09EffectsCommandErrorsViaEdit() {
    const fs::path basePath = gTmpDir / "v09_err_base.json";
    writeTextFile(basePath, kBaseV2);
    const fs::path outPath = gTmpDir / "v09_err_out.json";

    struct Case {
        const char* name;
        json commands;
        const char* stderrText;
    };
    const std::vector<Case> cases = {
        {"add_effect unknown kind", listOf(cmd("add_effect", json{{"trackId", "t1"}, {"kind", "flanger"}})),
         "error: unknown effect kind 'flanger'\n"},
        {"add_effect unknown track", listOf(cmd("add_effect", json{{"trackId", "t99"}, {"kind", "eq"}})),
         "error: track 't99' does not exist\n"},
        {"add_effect unknown parameter name",
         listOf(cmd("add_effect", json{{"trackId", "t1"}, {"kind", "eq"},
                                       {"parameters", listOf(v2EffectParam("bogus", 1.0))}})),
         "error: effect parameter 'bogus' is not valid for eq\n"},
        {"add_effect out of range parameter",
         listOf(cmd("add_effect", json{{"trackId", "t1"}, {"kind", "delay"},
                                       {"parameters", listOf(v2EffectParam("mix", 1.5))}})),
         "error: effect parameter 'mix' out of range 0..1\n"},
        {"add_effect huge out-of-range parameter",
         listOf(cmd("add_effect", json{{"trackId", "t1"}, {"kind", "delay"},
                                       {"parameters", listOf(v2EffectParam("mix", 1e308))}})),
         "error: effect parameter 'mix' out of range 0..1\n"},
        {"add_effect delayMs below range",
         listOf(cmd("add_effect", json{{"trackId", "t1"}, {"kind", "delay"},
                                       {"parameters", listOf(v2EffectParam("delayMs", 0.0))}})),
         "error: effect parameter 'delayMs' out of range 1..2000\n"},
        {"remove_effect unknown id", listOf(cmd("remove_effect", json{{"effectId", "f99"}})),
         "error: effect 'f99' does not exist\n"},
        {"set_effect_enabled unknown id",
         listOf(cmd("set_effect_enabled", json{{"effectId", "f99"}, {"enabled", false}})),
         "error: effect 'f99' does not exist\n"},
        {"set_effect_param unknown effect",
         listOf(cmd("set_effect_param", json{{"effectId", "f99"}, {"name", "lowGainDb"}, {"value", 1.0}})),
         "error: effect 'f99' does not exist\n"},
        {"move_effect unknown effect",
         listOf(cmd("move_effect", json{{"effectId", "f99"}, {"index", 0}})),
         "error: effect 'f99' does not exist\n"},
        {"set_effect_param invalid parameter name",
         listOf(cmd("add_effect", json{{"trackId", "t1"}, {"kind", "eq"}}),
                cmd("set_effect_param", json{{"effectId", "f10"}, {"name", "bogus"}, {"value", 1.0}})),
         "error: effect parameter 'bogus' is not valid for eq\n"},
        {"set_effect_param parameter of another kind",
         listOf(cmd("add_effect", json{{"trackId", "t1"}, {"kind", "eq"}}),
                cmd("set_effect_param", json{{"effectId", "f10"}, {"name", "delayMs"}, {"value", 100.0}})),
         "error: effect parameter 'delayMs' is not valid for eq\n"},
        {"set_effect_param out of range",
         listOf(cmd("add_effect", json{{"trackId", "t1"}, {"kind", "eq"}}),
                cmd("set_effect_param", json{{"effectId", "f10"}, {"name", "lowGainDb"}, {"value", 19.0}})),
         "error: effect parameter 'lowGainDb' out of range -18..18\n"},
        {"move_effect index out of range (1 effect)",
         listOf(cmd("add_effect", json{{"trackId", "t1"}, {"kind", "eq"}}),
                cmd("move_effect", json{{"effectId", "f10"}, {"index", 1}})),
         "error: effect index out of range 0..0\n"},
        {"move_effect negative index",
         listOf(cmd("add_effect", json{{"trackId", "t1"}, {"kind", "eq"}}),
                cmd("move_effect", json{{"effectId", "f10"}, {"index", -1}})),
         "error: effect index out of range 0..0\n"},
        {"move_effect index out of range (2 effects)",
         listOf(cmd("add_effect", json{{"trackId", "t1"}, {"kind", "eq"}}),
                cmd("add_effect", json{{"trackId", "t1"}, {"kind", "delay"}}),
                cmd("move_effect", json{{"effectId", "f10"}, {"index", 2}})),
         "error: effect index out of range 0..1\n"},
    };
    for (const auto& c : cases) {
        fs::remove(outPath);
        const RunResult run = runEdit("v09_effect_err", basePath, c.commands, outPath);
        CHECK_TRUE("v0.9.0 effects errors", std::string(c.name) + ": non-zero exit", run.exitCode != 0);
        CHECK_EQ("v0.9.0 effects errors", std::string(c.name) + ": exact stderr", run.err,
                 std::string(c.stderrText));
        CHECK_EQ("v0.9.0 effects errors", std::string(c.name) + ": stdout empty", run.out, std::string());
        CHECK_TRUE("v0.9.0 effects errors", std::string(c.name) + ": no output written", !fs::exists(outPath));
    }

    // Batch atomicity: a failing effect command midway must not persist earlier effect changes.
    {
        fs::remove(outPath);
        const json batch = listOf(
            cmd("add_effect", json{{"trackId", "t1"}, {"kind", "eq"}}),
            cmd("set_effect_enabled", json{{"effectId", "f10"}, {"enabled", false}}),
            cmd("set_effect_param", json{{"effectId", "f10"}, {"name", "lowGainDb"}, {"value", 99.0}}));
        const RunResult run = runEdit("v09_effect_rollback", basePath, batch, outPath);
        CHECK_EQ("v0.9.0 effects errors", "failing effect batch exits 1", run.exitCode, 1);
        CHECK_EQ("v0.9.0 effects errors", "failing effect batch exact stderr", run.err,
                 std::string("error: effect parameter 'lowGainDb' out of range -18..18\n"));
        CHECK_TRUE("v0.9.0 effects errors", "failing effect batch writes nothing", !fs::exists(outPath));
    }

    // Command JSON schema errors for the 5 effect ops.
    struct SchemaCase {
        const char* name;
        json commands;
    };
    const std::vector<SchemaCase> schemaCases = {
        {"add_effect missing trackId", listOf(cmd("add_effect", json{{"kind", "eq"}}))},
        {"add_effect missing kind", listOf(cmd("add_effect", json{{"trackId", "t1"}}))},
        {"add_effect kind not string", listOf(cmd("add_effect", json{{"trackId", "t1"}, {"kind", 7}}))},
        {"add_effect parameters not array",
         listOf(cmd("add_effect", json{{"trackId", "t1"}, {"kind", "eq"}, {"parameters", json::object()}}))},
        {"add_effect parameter entry not object",
         listOf(cmd("add_effect", json{{"trackId", "t1"}, {"kind", "eq"}, {"parameters", json::array({1})}}))},
        {"add_effect parameter name not string",
         listOf(cmd("add_effect", json{{"trackId", "t1"}, {"kind", "eq"},
                                       {"parameters", json::array({json{{"name", 1}, {"value", 1.0}}})}}))},
        {"add_effect parameter value not number",
         listOf(cmd("add_effect", json{{"trackId", "t1"}, {"kind", "eq"},
                                       {"parameters", json::array({json{{"name", "lowGainDb"}, {"value", "x"}}})}}))},
        {"remove_effect missing effectId", listOf(cmd("remove_effect", json::object()))},
        {"set_effect_enabled missing enabled",
         listOf(cmd("set_effect_enabled", json{{"effectId", "f10"}}))},
        {"set_effect_enabled enabled not bool",
         listOf(cmd("set_effect_enabled", json{{"effectId", "f10"}, {"enabled", 1}}))},
        {"set_effect_param missing name",
         listOf(cmd("set_effect_param", json{{"effectId", "f10"}, {"value", 1.0}}))},
        {"set_effect_param missing value",
         listOf(cmd("set_effect_param", json{{"effectId", "f10"}, {"name", "lowGainDb"}}))},
        {"set_effect_param value not number",
         listOf(cmd("set_effect_param", json{{"effectId", "f10"}, {"name", "lowGainDb"}, {"value", "x"}}))},
        {"move_effect missing index",
         listOf(cmd("move_effect", json{{"effectId", "f10"}}))},
        {"move_effect index not integer",
         listOf(cmd("move_effect", json{{"effectId", "f10"}, {"index", 0.5}}))},
    };
    for (const auto& c : schemaCases) {
        fs::remove(outPath);
        const RunResult run = runEdit("v09_effect_schema", basePath, c.commands, outPath);
        CHECK_TRUE("v0.9.0 effects errors", std::string(c.name) + ": schema error non-zero",
                   run.exitCode != 0);
        CHECK_TRUE("v0.9.0 effects errors", std::string(c.name) + ": schema error mentions Command JSON",
                   run.err.find("error: Command JSON:") != std::string::npos);
        CHECK_EQ("v0.9.0 effects errors", std::string(c.name) + ": stdout empty", run.out, std::string());
        CHECK_TRUE("v0.9.0 effects errors", std::string(c.name) + ": no output written",
                   !fs::exists(outPath));
    }

    // Non-finite numbers cannot be written in JSON; the parser rejects an overflowing literal
    // (1e400) as a Command JSON error and writes nothing.
    {
        fs::remove(outPath);
        const std::string overflowCommands =
            R"({"schema":1,"baseVersion":0,"commands":[{"op":"add_effect","args":{"trackId":"t1","kind":"delay","parameters":[{"name":"mix","value":1e400}]}}]})";
        const RunResult run = runEditText("v09_effect_overflow", basePath, overflowCommands, outPath);
        CHECK_EQ("v0.9.0 effects errors", "add_effect 1e400 literal exit 1", run.exitCode, 1);
        CHECK_TRUE("v0.9.0 effects errors", "add_effect 1e400 literal Command JSON error",
                   run.err.rfind("error: Command JSON:", 0) == 0 &&
                       run.err.find("1e400") != std::string::npos);
        CHECK_EQ("v0.9.0 effects errors", "add_effect 1e400 literal stdout empty", run.out, std::string());
        CHECK_TRUE("v0.9.0 effects errors", "add_effect 1e400 literal no output written",
                   !fs::exists(outPath));
    }
}

void testV09EffectsQueryOutput() {
    const fs::path basePath = gTmpDir / "v09_query_base.json";
    const fs::path projectPath = gTmpDir / "v09_query_project.json";
    const fs::path queryPath = gTmpDir / "v09_query.json";
    writeTextFile(basePath, kBaseV2);
    fs::remove(projectPath);
    const json batch = listOf(
        cmd("add_effect", json{{"trackId", "t1"}, {"kind", "eq"},
                               {"parameters", listOf(v2EffectParam("lowGainDb", 3.0))}}),
        cmd("add_effect", json{{"trackId", "t1"}, {"kind", "delay"}}),
        cmd("set_effect_enabled", json{{"effectId", "f11"}, {"enabled", false}}),
        cmd("set_effect_param", json{{"effectId", "f10"}, {"name", "midQ"}, {"value", 2.5}}),
        cmd("move_effect", json{{"effectId", "f11"}, {"index", 0}}));
    const RunResult editRun = runEdit("v09_query_build", basePath, batch, projectPath);
    CHECK_EQ("v0.9.0 effects query", "query fixture edit exit 0", editRun.exitCode, 0);
    if (!fs::exists(projectPath)) {
        CHECK_TRUE("v0.9.0 effects query", "query fixture written", false);
        return;
    }

    // get_track exact output with non-empty effects (key order id/kind/enabled/parameters).
    writeTextFile(queryPath, R"({"schema":1,"queries":[{"op":"get_track","args":{"trackId":"t1"}}]})");
    const RunResult getRun = runCli({"query", projectPath.string(), queryPath.string()});
    CHECK_EQ("v0.9.0 effects query", "get_track exit 0", getRun.exitCode, 0);
    CHECK_EQ("v0.9.0 effects query", "get_track stderr empty", getRun.err, std::string());
    CHECK_EQ("v0.9.0 effects query", "get_track exact output", getRun.out,
             std::string("[") + kEffectsTrackT1Compact + "]\n");
    CHECK_EQ("v0.9.0 effects query", "get_track key order",
             objectKeys(getRun.out, "0"),
             (std::vector<std::string>{"id", "name", "channel", "gain", "pan", "mute", "solo", "route",
                                       "instrument", "effects", "clips", "automation"}));
    CHECK_EQ("v0.9.0 effects query", "get_track effect key order",
             objectKeys(getRun.out, "0/effects/0"),
             (std::vector<std::string>{"id", "kind", "enabled", "parameters"}));
    CHECK_EQ("v0.9.0 effects query", "get_track parameter key order",
             objectKeys(getRun.out, "0/effects/1/parameters/0"),
             (std::vector<std::string>{"name", "value"}));

    // list_tracks exact output: t1 carries effects, t7 has "effects":[].
    writeTextFile(queryPath, R"({"schema":1,"queries":[{"op":"list_tracks"}]})");
    const RunResult listRun = runCli({"query", projectPath.string(), queryPath.string()});
    CHECK_EQ("v0.9.0 effects query", "list_tracks exit 0", listRun.exitCode, 0);
    CHECK_EQ("v0.9.0 effects query", "list_tracks stderr empty", listRun.err, std::string());
    CHECK_EQ("v0.9.0 effects query", "list_tracks exact output", listRun.out,
             std::string("[[") + kEffectsTrackT1Compact + "," + kPlainTrackT7Compact + "]]\n");
    CHECK_TRUE("v0.9.0 effects query", "list_tracks second track has empty effects before clips",
               listRun.out.find("\"effects\":[],\"clips\":[{\"id\":\"c8\"") != std::string::npos);

    // get_track on the empty-effects track: effects is [] between instrument and clips.
    writeTextFile(queryPath, R"({"schema":1,"queries":[{"op":"get_track","args":{"trackId":"t7"}}]})");
    const RunResult emptyRun = runCli({"query", projectPath.string(), queryPath.string()});
    CHECK_EQ("v0.9.0 effects query", "get_track empty effects exit 0", emptyRun.exitCode, 0);
    CHECK_EQ("v0.9.0 effects query", "get_track empty effects exact output", emptyRun.out,
             std::string("[") + kPlainTrackT7Compact + "]\n");
}

void testV09V4ToV5Migration() {
    // A genuine v4 document: version 4 and no Track effects.
    json v4Doc = parseJsonOrNull(kBaseV2);
    v4Doc["version"] = 4;
    for (auto& track : v4Doc["tracks"]) track.erase("effects");
    const fs::path v4Path = gTmpDir / "v09_v4_in.json";
    const fs::path editOut = gTmpDir / "v09_v4_edit_out.json";
    writeTextFile(v4Path, v4Doc.dump());

    const std::string notice = "note: migrated project from version 4 to version 5\n";
    const RunResult showRun = runCli({"show", v4Path.string()});
    CHECK_EQ("v0.9.0 migration", "show v4 exit 0", showRun.exitCode, 0);
    CHECK_EQ("v0.9.0 migration", "show v4 exact migration notice", showRun.err, notice);
    CHECK_EQ("v0.9.0 migration", "show v4 summary", showRun.out,
             std::string("ppq=960 tracks=2 clips=2 notes=3 controlEvents=2\n"));

    fs::remove(editOut);
    const RunResult editRun = runEdit("v09_v4_mig", v4Path, json::array(), editOut);
    CHECK_EQ("v0.9.0 migration", "edit v4 exit 0", editRun.exitCode, 0);
    CHECK_EQ("v0.9.0 migration", "edit v4 exact migration notice", editRun.err, notice);
    CHECK_EQ("v0.9.0 migration", "edit v4 summary", editRun.out,
             std::string("tracks=2 notes=3 controlEvents=2 created=\n"));
    CHECK_TRUE("v0.9.0 migration", "edit v4 output written", fs::exists(editOut));
    if (fs::exists(editOut)) {
        const std::string saved = readTextFile(editOut);
        CHECK_TRUE("v0.9.0 migration", "v4 migrated output has version 5 text",
                   saved.find("\"version\": 5,") != std::string::npos);
        CHECK_EQ("v0.9.0 migration", "v4 migrated output equals canonical v5 fixture", saved, kBaseV2);
        const json parsed = parseJsonOrNull(saved);
        CHECK_EQ("v0.9.0 migration", "v4 migrated output version 5", parsed.value("version", -1), 5);
        if (parsed.is_object() && parsed["tracks"].size() == 2U) {
            for (std::size_t ti = 0; ti < 2U; ++ti) {
                CHECK_EQ("v0.9.0 migration", "migrated track " + std::to_string(ti) + " effects empty",
                         parsed["tracks"][ti]["effects"].size(), 0U);
            }
        }
        int effectsLines = 0;
        const std::string needle = "\"effects\": [],\n";
        for (std::size_t pos = saved.find(needle); pos != std::string::npos;
             pos = saved.find(needle, pos + needle.size())) {
            ++effectsLines;
        }
        CHECK_EQ("v0.9.0 migration", "v4 migrated output has two empty effects lines", effectsLines, 2);
        const RunResult reread = runCli({"show", editOut.string()});
        CHECK_EQ("v0.9.0 migration", "re-read saved v5 exit 0", reread.exitCode, 0);
        CHECK_EQ("v0.9.0 migration", "re-read saved v5 no notice", reread.err, std::string());
    }

    // A v4 document carrying a stray effects array still loads (v4 ignores effects), then
    // migrates to empty effects; the output is the same canonical v5 text.
    json strayDoc = parseJsonOrNull(kBaseV2);
    strayDoc["version"] = 4;
    strayDoc["tracks"][0].erase("effects");
    strayDoc["tracks"][1].erase("effects");
    strayDoc["tracks"][0]["effects"] = json::array({
        v2Effect("f20", "delay", true,
                 json::array({v2EffectParam("delayMs", 250.0), v2EffectParam("feedback", 0.3),
                              v2EffectParam("mix", 0.5)}))});
    const fs::path strayPath = gTmpDir / "v09_v4_stray_in.json";
    const fs::path strayOut = gTmpDir / "v09_v4_stray_out.json";
    writeTextFile(strayPath, strayDoc.dump());
    fs::remove(strayOut);
    const RunResult strayRun = runEdit("v09_v4_stray", strayPath, json::array(), strayOut);
    CHECK_EQ("v0.9.0 migration", "v4 stray effects exit 0", strayRun.exitCode, 0);
    CHECK_EQ("v0.9.0 migration", "v4 stray effects exact migration notice", strayRun.err, notice);
    if (fs::exists(strayOut)) {
        const std::string straySaved = readTextFile(strayOut);
        CHECK_TRUE("v0.9.0 migration", "v4 stray effects dropped from output",
                   straySaved.find("\"f20\"") == std::string::npos &&
                       straySaved.find("\"delay\"") == std::string::npos);
        CHECK_EQ("v0.9.0 migration", "v4 stray effects output equals canonical v5 fixture",
                 straySaved, kBaseV2);
    } else {
        CHECK_TRUE("v0.9.0 migration", "v4 stray effects output written", false);
    }

    // v5 input is read directly with no migration notice.
    const fs::path v5Path = gTmpDir / "v09_v5_in.json";
    writeTextFile(v5Path, kBaseV2);
    const RunResult v5Show = runCli({"show", v5Path.string()});
    CHECK_EQ("v0.9.0 migration", "show v5 exit 0", v5Show.exitCode, 0);
    CHECK_EQ("v0.9.0 migration", "show v5 no migration notice", v5Show.err, std::string());
    const RunResult v5Notes = runCli({"notes", v5Path.string(), "c2"});
    CHECK_EQ("v0.9.0 migration", "notes v5 exit 0", v5Notes.exitCode, 0);
    CHECK_EQ("v0.9.0 migration", "notes v5 no migration notice", v5Notes.err, std::string());
}

void testV09EffectsRender() {
    // Dry project: one track t1, clip c2 with one note pitch 60 vel 100 0..480 (120 BPM, PPQ 960).
    const json dryProject = dataModelExampleProject();
    const RenderFile dry = renderProject("v09_dry", dryProject);
    CHECK_EQ("v0.9.0 render", "dry render exit 0", dry.run.exitCode, 0);
    CHECK_EQ("v0.9.0 render", "dry render stderr empty", dry.run.err, std::string());
    CHECK_EQ("v0.9.0 render", "dry render summary", dry.run.out,
             std::string("rendered: sampleRate=48000 channels=2 frames=14400 duration=0.300s\n"));
    CHECK_TRUE("v0.9.0 render", "dry WAV parses", dry.wav.valid);
    if (!dry.wav.valid) return;
    CHECK_EQ("v0.9.0 render", "dry frame count 14400", dry.wav.frameCount, 14400U);

    auto withEffects = [&](const json& effects) {
        json project = dryProject;
        project["tracks"][0]["effects"] = effects;
        return project;
    };
    const json delayParams = listOf(v2EffectParam("delayMs", 10.0), v2EffectParam("feedback", 0.0),
                                    v2EffectParam("mix", 1.0));
    const json eqParams = listOf(v2EffectParam("highFreqHz", 6000.0), v2EffectParam("highGainDb", 0.0),
                                 v2EffectParam("lowFreqHz", 120.0), v2EffectParam("lowGainDb", 6.0),
                                 v2EffectParam("midFreqHz", 1000.0), v2EffectParam("midGainDb", 0.0),
                                 v2EffectParam("midQ", 0.70710678));

    // delay enabled (delayMs 10 -> D = 480 frames at 48 kHz, feedback 0, mix 1): the output is the
    // dry signal shifted by 480 frames (the dry first non-zero frame is 2, so 2 + 480 = 482).
    const RenderFile delayOn = renderProject("v09_delay_on",
        withEffects(json::array({v2Effect("f10", "delay", true, delayParams)})));
    CHECK_EQ("v0.9.0 render", "delay render exit 0", delayOn.run.exitCode, 0);
    CHECK_EQ("v0.9.0 render", "delay render stderr empty", delayOn.run.err, std::string());
    CHECK_EQ("v0.9.0 render", "delay render frames unchanged", delayOn.run.out, dry.run.out);
    CHECK_TRUE("v0.9.0 render", "delay WAV parses", delayOn.wav.valid);
    CHECK_TRUE("v0.9.0 render", "delay enabled WAV differs from dry",
               !delayOn.bytes.empty() && delayOn.bytes != dry.bytes);
    if (delayOn.wav.valid) {
        CHECK_EQ("v0.9.0 render", "delay WAV frame count same as dry",
                 delayOn.wav.frameCount, dry.wav.frameCount);
        CHECK_EQ("v0.9.0 render", "delay first non-zero frame 482", firstNonZeroLeft(delayOn.wav), 482);
        bool silentBefore = true;
        for (std::size_t i = 0; i < 480 && i < delayOn.wav.left.size(); ++i) {
            if (delayOn.wav.left[i] != 0 || delayOn.wav.right[i] != 0) silentBefore = false;
        }
        CHECK_TRUE("v0.9.0 render", "delay output frames 0..479 silent", silentBefore);
        CHECK_TRUE("v0.9.0 render", "delay echo appears at frame 482",
                   delayOn.wav.left.size() > 482 && delayOn.wav.left[482] != 0 &&
                       delayOn.wav.right[482] != 0);
        // mix 1, feedback 0: frames 480..14399 equal dry frames 0..13919.
        bool shifted = delayOn.wav.left.size() == dry.wav.left.size() &&
                       delayOn.wav.frameCount == dry.wav.frameCount;
        for (std::size_t i = 480; shifted && i < dry.wav.left.size(); ++i) {
            if (delayOn.wav.left[i] != dry.wav.left[i - 480] ||
                delayOn.wav.right[i] != dry.wav.right[i - 480]) {
                shifted = false;
            }
        }
        CHECK_TRUE("v0.9.0 render", "delay (mix 1, feedback 0) is dry shifted by 480 frames", shifted);
    }

    // Same delay disabled is a bypass: byte-identical to the dry render, same summary.
    const RenderFile delayOff = renderProject("v09_delay_off",
        withEffects(json::array({v2Effect("f10", "delay", false, delayParams)})));
    CHECK_EQ("v0.9.0 render", "delay disabled render exit 0", delayOff.run.exitCode, 0);
    CHECK_EQ("v0.9.0 render", "delay disabled render stderr empty", delayOff.run.err, std::string());
    CHECK_EQ("v0.9.0 render", "delay disabled render frames unchanged", delayOff.run.out, dry.run.out);
    CHECK_TRUE("v0.9.0 render", "delay disabled WAV byte-identical to dry",
               !delayOff.bytes.empty() && delayOff.bytes == dry.bytes);

    // eq (low shelf +6 dB) enabled changes the WAV; frames= unchanged; disabled equals dry.
    const RenderFile eqOn = renderProject("v09_eq_on",
        withEffects(json::array({v2Effect("f10", "eq", true, eqParams)})));
    CHECK_EQ("v0.9.0 render", "eq render exit 0", eqOn.run.exitCode, 0);
    CHECK_EQ("v0.9.0 render", "eq render stderr empty", eqOn.run.err, std::string());
    CHECK_EQ("v0.9.0 render", "eq render frames unchanged", eqOn.run.out, dry.run.out);
    CHECK_TRUE("v0.9.0 render", "eq enabled WAV differs from dry",
               !eqOn.bytes.empty() && eqOn.bytes != dry.bytes);
    CHECK_TRUE("v0.9.0 render", "eq render WAV parses", eqOn.wav.valid);
    if (eqOn.wav.valid) {
        CHECK_EQ("v0.9.0 render", "eq WAV frame count same as dry", eqOn.wav.frameCount, dry.wav.frameCount);
    }
    const RenderFile eqOff = renderProject("v09_eq_off",
        withEffects(json::array({v2Effect("f10", "eq", false, eqParams)})));
    CHECK_EQ("v0.9.0 render", "eq disabled render exit 0", eqOff.run.exitCode, 0);
    CHECK_EQ("v0.9.0 render", "eq disabled render summary", eqOff.run.out, dry.run.out);
    CHECK_TRUE("v0.9.0 render", "eq disabled WAV byte-identical to dry",
               !eqOff.bytes.empty() && eqOff.bytes == dry.bytes);

    // Identity eq (all gains 0) and delay mix 0 both render the dry signal.
    const json identityEqParams = listOf(v2EffectParam("highFreqHz", 6000.0), v2EffectParam("highGainDb", 0.0),
                                         v2EffectParam("lowFreqHz", 120.0), v2EffectParam("lowGainDb", 0.0),
                                         v2EffectParam("midFreqHz", 1000.0), v2EffectParam("midGainDb", 0.0),
                                         v2EffectParam("midQ", 0.70710678));
    const RenderFile identityEq = renderProject("v09_eq_identity",
        withEffects(json::array({v2Effect("f10", "eq", true, identityEqParams)})));
    CHECK_EQ("v0.9.0 render", "identity eq render exit 0", identityEq.run.exitCode, 0);
    CHECK_EQ("v0.9.0 render", "identity eq frames unchanged", identityEq.run.out, dry.run.out);
    CHECK_TRUE("v0.9.0 render", "identity eq WAV byte-identical to dry",
               !identityEq.bytes.empty() && identityEq.bytes == dry.bytes);

    const RenderFile delayMix0 = renderProject("v09_delay_mix0",
        withEffects(json::array({v2Effect("f10", "delay", true,
                                          listOf(v2EffectParam("delayMs", 10.0),
                                                 v2EffectParam("feedback", 0.3),
                                                 v2EffectParam("mix", 0.0)))})));
    CHECK_EQ("v0.9.0 render", "delay mix 0 render exit 0", delayMix0.run.exitCode, 0);
    CHECK_EQ("v0.9.0 render", "delay mix 0 frames unchanged", delayMix0.run.out, dry.run.out);
    CHECK_TRUE("v0.9.0 render", "delay mix 0 WAV byte-identical to dry",
               !delayMix0.bytes.empty() && delayMix0.bytes == dry.bytes);

    // enabled: false set through edit (set_effect_enabled) on a saved v5 delay project renders dry.
    const fs::path delayOnProject = gTmpDir / "v09_delay_on_project.json";
    writeTextFile(delayOnProject, withEffects(json::array({v2Effect("f10", "delay", true, delayParams)})).dump());
    const fs::path delayBypassOut = gTmpDir / "v09_delay_bypass_proj.json";
    fs::remove(delayBypassOut);
    const RunResult bypassEdit = runEdit("v09_delay_bypass", delayOnProject,
        listOf(cmd("set_effect_enabled", json{{"effectId", "f10"}, {"enabled", false}})), delayBypassOut);
    CHECK_EQ("v0.9.0 render", "disable delay via edit exit 0", bypassEdit.exitCode, 0);
    if (fs::exists(delayBypassOut)) {
        const RenderFile bypassRender = renderProjectText("v09_delay_bypass_render",
                                                          readTextFile(delayBypassOut));
        CHECK_EQ("v0.9.0 render", "disabled-via-edit delay render exit 0", bypassRender.run.exitCode, 0);
        CHECK_EQ("v0.9.0 render", "disabled-via-edit delay frames unchanged", bypassRender.run.out, dry.run.out);
        CHECK_TRUE("v0.9.0 render", "disabled-via-edit delay WAV byte-identical to dry",
                   !bypassRender.bytes.empty() && bypassRender.bytes == dry.bytes);
    } else {
        CHECK_TRUE("v0.9.0 render", "disable delay via edit output written", false);
    }

    // Chain order changes the render. delay (linear time shift with echoes) and eq (LTI) commute,
    // so the non-linear compressor is used: [delay(feedback 0.5), compressor] and the reverse
    // order differ; frames= is unchanged in both orders.
    const json fxDelay = v2Effect("f10", "delay", true,
        listOf(v2EffectParam("delayMs", 10.0), v2EffectParam("feedback", 0.5), v2EffectParam("mix", 1.0)));
    const json fxComp = v2Effect("f11", "compressor", true,
        listOf(v2EffectParam("attackMs", 0.1), v2EffectParam("makeupGainDb", 0.0),
               v2EffectParam("ratio", 10.0), v2EffectParam("releaseMs", 1.0),
               v2EffectParam("thresholdDb", -40.0)));
    const RenderFile chainA = renderProject("v09_chain_a",
        withEffects(json::array({fxDelay, fxComp})));
    const RenderFile chainB = renderProject("v09_chain_b",
        withEffects(json::array({fxComp, fxDelay})));
    CHECK_EQ("v0.9.0 render", "chain A render exit 0", chainA.run.exitCode, 0);
    CHECK_EQ("v0.9.0 render", "chain B render exit 0", chainB.run.exitCode, 0);
    CHECK_EQ("v0.9.0 render", "chain A stderr empty", chainA.run.err, std::string());
    CHECK_EQ("v0.9.0 render", "chain B stderr empty", chainB.run.err, std::string());
    CHECK_EQ("v0.9.0 render", "chain A frames unchanged", chainA.run.out, dry.run.out);
    CHECK_EQ("v0.9.0 render", "chain B frames unchanged", chainB.run.out, dry.run.out);
    CHECK_TRUE("v0.9.0 render", "delay->compressor WAV differs from dry",
               !chainA.bytes.empty() && chainA.bytes != dry.bytes);
    CHECK_TRUE("v0.9.0 render", "compressor->delay WAV differs from dry",
               !chainB.bytes.empty() && chainB.bytes != dry.bytes);
    CHECK_TRUE("v0.9.0 render", "delay->compressor and compressor->delay WAVs differ",
               !chainA.bytes.empty() && !chainB.bytes.empty() && chainA.bytes != chainB.bytes);

    // Invalid effect data is rejected before rendering and writes no WAV.
    {
        json bad = withEffects(json::array({v2Effect("f10", "flanger", true, json::array())}));
        const RenderFile badRender = renderProject("v09_bad_kind", bad);
        CHECK_TRUE("v0.9.0 render", "unknown effect kind render non-zero", badRender.run.exitCode != 0);
        CHECK_TRUE("v0.9.0 render", "unknown effect kind no WAV", !fs::exists(badRender.wavPath));
        CHECK_TRUE("v0.9.0 render", "unknown effect kind stderr mentions kind",
                   badRender.run.err.find("flanger") != std::string::npos);
    }
    {
        json bad = withEffects(json::array({v2Effect("f10", "eq", true,
            listOf(v2EffectParam("highFreqHz", 6000.0), v2EffectParam("highGainDb", 0.0),
                   v2EffectParam("lowFreqHz", 120.0), v2EffectParam("lowGainDb", 99.0),
                   v2EffectParam("midFreqHz", 1000.0), v2EffectParam("midGainDb", 0.0),
                   v2EffectParam("midQ", 0.70710678)))}));
        const RenderFile badRender = renderProject("v09_bad_param", bad);
        CHECK_TRUE("v0.9.0 render", "out of range eq param render non-zero", badRender.run.exitCode != 0);
        CHECK_TRUE("v0.9.0 render", "out of range eq param no WAV", !fs::exists(badRender.wavPath));
        CHECK_TRUE("v0.9.0 render", "out of range eq param stderr mentions parameter",
                   badRender.run.err.find("lowGainDb") != std::string::npos);
    }
}

void testV091() {
    const std::string group = "v0.9.1 audit fix";

    // Valid inputs reused by the directory-path checks: a canonical v5 project and an empty command batch.
    const fs::path validPath = gTmpDir / "v091_valid.json";
    writeTextFile(validPath, kBaseV2);
    const fs::path emptyCommandsPath = gTmpDir / "v091_empty_commands.json";
    writeTextFile(emptyCommandsPath, commandFile(json::array()).dump());

    // Duplicate automation lane on one track: the project is rejected with the frozen 16.3 message.
    {
        const fs::path dupPath = gTmpDir / "v091_dup_lane.json";
        const fs::path dupOut = gTmpDir / "v091_dup_lane_out.json";
        fs::remove(dupOut);
        json dupDoc = parseJsonOrNull(kBaseV2);
        dupDoc["nextId"] = 12;
        dupDoc["tracks"][0]["automation"] = json::array(
            {json{{"id", "a10"}, {"parameter", "gain"}, {"points", json::array()}},
             json{{"id", "a11"}, {"parameter", "gain"}, {"points", json::array()}}});
        writeTextFile(dupPath, dupDoc.dump());

        const std::string expectedErr =
            "error: Project JSON: automation parameter 'gain' is duplicated at /tracks/0/automation/1\n";
        const RunResult showRun = runCli({"show", dupPath.string()});
        CHECK_TRUE(group, "duplicate automation lane: show non-zero exit", showRun.exitCode != 0);
        CHECK_EQ(group, "duplicate automation lane: show exact stderr", showRun.err, expectedErr);
        CHECK_EQ(group, "duplicate automation lane: show no stdout", showRun.out, std::string());

        const RunResult editRun =
            runCli({"edit", dupPath.string(), emptyCommandsPath.string(), dupOut.string()});
        CHECK_TRUE(group, "duplicate automation lane: edit non-zero exit", editRun.exitCode != 0);
        CHECK_EQ(group, "duplicate automation lane: edit exact stderr", editRun.err, expectedErr);
        CHECK_TRUE(group, "duplicate automation lane: edit writes no output", !fs::exists(dupOut));
    }
    // Distinct parameters in ascending order (gain then pan) stay valid.
    {
        const fs::path okPath = gTmpDir / "v091_ok_lanes.json";
        json okDoc = parseJsonOrNull(kBaseV2);
        okDoc["nextId"] = 12;
        okDoc["tracks"][0]["automation"] = json::array(
            {json{{"id", "a10"}, {"parameter", "gain"}, {"points", json::array()}},
             json{{"id", "a11"}, {"parameter", "pan"}, {"points", json::array()}}});
        writeTextFile(okPath, okDoc.dump());
        const RunResult showRun = runCli({"show", okPath.string()});
        CHECK_EQ(group, "distinct automation lanes: show exit 0", showRun.exitCode, 0);
        CHECK_EQ(group, "distinct automation lanes: show no stderr", showRun.err, std::string());
    }

    // Directory path as an input file: each entry point reports cannot open file (data-models 16.4).
    const fs::path dirIn = gTmpDir / "v091_dir_in";
    fs::remove_all(dirIn);
    fs::create_directories(dirIn);
    const std::string dirInText = dirIn.string();
    {
        const RunResult showRun = runCli({"show", dirInText});
        CHECK_TRUE(group, "show directory input: non-zero exit", showRun.exitCode != 0);
        CHECK_EQ(group, "show directory input: exact stderr", showRun.err,
                 std::string("error: Project JSON: cannot open file: ") + dirInText + "\n");
    }
    {
        const RunResult queryRun = runCli({"query", validPath.string(), dirInText});
        CHECK_TRUE(group, "query directory input: non-zero exit", queryRun.exitCode != 0);
        CHECK_EQ(group, "query directory input: exact stderr", queryRun.err,
                 std::string("error: cannot open file: ") + dirInText + "\n");
    }
    {
        const fs::path midiOut = gTmpDir / "v091_dir_in_out.json";
        fs::remove(midiOut);
        const RunResult run = runCli({"midi2json", dirInText, midiOut.string()});
        CHECK_TRUE(group, "midi2json directory input: non-zero exit", run.exitCode != 0);
        CHECK_EQ(group, "midi2json directory input: exact stderr", run.err,
                 std::string("error: SMF: cannot open file: ") + dirInText + "\n");
        CHECK_TRUE(group, "midi2json directory input: writes no output", !fs::exists(midiOut));
    }

    // Directory path as an output file: failure keeps the directory and leaves no .tmp behind.
    const fs::path dirOut = gTmpDir / "v091_dir_out";
    fs::remove_all(dirOut);
    fs::create_directories(dirOut);
    const std::string dirOutText = dirOut.string();
    {
        const RunResult run = runCli({"json2midi", validPath.string(), dirOutText});
        CHECK_TRUE(group, "json2midi directory output: non-zero exit", run.exitCode != 0);
        CHECK_EQ(group, "json2midi directory output: exact stderr", run.err,
                 std::string("error: output path is a directory: ") + dirOutText + "\n");
        CHECK_TRUE(group, "json2midi directory output: directory retained", fs::is_directory(dirOut));
        CHECK_TRUE(group, "json2midi directory output: no .tmp file", !fs::exists(gTmpDir / "v091_dir_out.tmp"));
    }
    const fs::path dirOut2 = gTmpDir / "v091_dir_out2";
    fs::remove_all(dirOut2);
    fs::create_directories(dirOut2);
    const std::string dirOut2Text = dirOut2.string();
    {
        const RunResult run =
            runCli({"edit", validPath.string(), emptyCommandsPath.string(), dirOut2Text});
        CHECK_TRUE(group, "edit directory output: non-zero exit", run.exitCode != 0);
        CHECK_EQ(group, "edit directory output: exact stderr", run.err,
                 std::string("error: Project JSON: output path is a directory: ") + dirOut2Text + "\n");
        CHECK_TRUE(group, "edit directory output: directory retained", fs::is_directory(dirOut2));
        CHECK_TRUE(group, "edit directory output: no .tmp file", !fs::exists(gTmpDir / "v091_dir_out2.tmp"));
    }
}

void testV092(const std::string& cliPath) {
    (void)cliPath;  // the suite drives the CLI through gCliPath / runCli; kept for the issue signature
    const std::string group = "v0.9.2 test feedback fix";

    // Valid inputs reused by the v0.9.2 visibility checks: a canonical v5 project and an empty command batch.
    const fs::path validPath = gTmpDir / "v092_valid.json";
    writeTextFile(validPath, kBaseV2);
    const fs::path emptyCommandsPath = gTmpDir / "v092_empty_commands.json";
    writeTextFile(emptyCommandsPath, commandFile(json::array()).dump());

    // Entries in `dir` named "<base>.<digits>.tmp"; a user's preset "<base>.tmp" has no numeric segment.
    auto numberedTemps = [](const fs::path& dir, const std::string& base) {
        std::vector<std::string> names;
        const std::string prefix = base + ".";
        std::error_code ec;
        for (const auto& entry : fs::directory_iterator(dir, ec)) {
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
                const std::string swap = names[j];
                names[j] = names[j - 1];
                names[j - 1] = swap;
            }
        }
        return names;
    };
    auto entryCount = [](const fs::path& dir) {
        std::size_t count = 0;
        std::error_code ec;
        for (const auto& entry : fs::directory_iterator(dir, ec)) {
            (void)entry;
            ++count;
        }
        return count;
    };

    // FR-1 (docs/requirements.md v0.9.2, docs/data-models.md 17.1): atomic writes leave the user's
    // pre-existing .tmp files untouched and leave no numbered temp file behind.
    const fs::path atomicDir = gTmpDir / "v092_atomic";
    fs::create_directories(atomicDir);
    {
        const fs::path outDir = atomicDir / "json2midi";
        fs::create_directories(outDir);
        const fs::path outMid = outDir / "out.mid";
        writeTextFile(outDir / "out.mid.tmp", "keep me");
        writeTextFile(outDir / "out.mid.1.tmp", "keep me 1");
        const RunResult run = runCli({"json2midi", validPath.string(), outMid.string()});
        CHECK_EQ(group, "json2midi keeps user .tmp: exit 0", run.exitCode, 0);
        CHECK_EQ(group, "json2midi keeps user .tmp: stderr empty", run.err, std::string());
        CHECK_EQ(group, "json2midi keeps user .tmp: preset .tmp content", readTextFile(outDir / "out.mid.tmp"), std::string("keep me"));
        CHECK_EQ(group, "json2midi keeps user .tmp: preset .1.tmp content", readTextFile(outDir / "out.mid.1.tmp"), std::string("keep me 1"));
        CHECK_EQ(group, "json2midi keeps user .tmp: only preset numbered temp remains",
                 numberedTemps(outDir, "out.mid"), (std::vector<std::string>{"out.mid.1.tmp"}));
        CHECK_EQ(group, "json2midi keeps user .tmp: directory entries", entryCount(outDir), 3U);
        CHECK_TRUE(group, "json2midi keeps user .tmp: target written",
                   fs::exists(outMid) && readTextFile(outMid).rfind("MThd", 0) == 0);
    }
    {
        const fs::path outDir = atomicDir / "render";
        fs::create_directories(outDir);
        const fs::path outWav = outDir / "out.wav";
        writeTextFile(outDir / "out.wav.tmp", "keep me");
        writeTextFile(outDir / "out.wav.1.tmp", "keep me 1");
        const RunResult run = runCli({"render", validPath.string(), outWav.string()});
        CHECK_EQ(group, "render keeps user .tmp: exit 0", run.exitCode, 0);
        CHECK_EQ(group, "render keeps user .tmp: stderr empty", run.err, std::string());
        CHECK_EQ(group, "render keeps user .tmp: preset .tmp content", readTextFile(outDir / "out.wav.tmp"), std::string("keep me"));
        CHECK_EQ(group, "render keeps user .tmp: preset .1.tmp content", readTextFile(outDir / "out.wav.1.tmp"), std::string("keep me 1"));
        CHECK_EQ(group, "render keeps user .tmp: only preset numbered temp remains",
                 numberedTemps(outDir, "out.wav"), (std::vector<std::string>{"out.wav.1.tmp"}));
        CHECK_EQ(group, "render keeps user .tmp: directory entries", entryCount(outDir), 3U);
        const WavInfo wav = fs::exists(outWav) ? parseWav(readBytesFile(outWav)) : WavInfo();
        CHECK_TRUE(group, "render keeps user .tmp: target is a 16-bit stereo WAV", wav.valid);
        if (wav.valid) CHECK_EQ(group, "render keeps user .tmp: frame count 21900", wav.frameCount, 21900U);
    }
    {
        const fs::path outDir = atomicDir / "edit";
        fs::create_directories(outDir);
        const fs::path outJson = outDir / "out.json";
        writeTextFile(outDir / "out.json.tmp", "keep me");
        writeTextFile(outDir / "out.json.1.tmp", "keep me 1");
        const RunResult run = runCli({"edit", validPath.string(), emptyCommandsPath.string(), outJson.string()});
        CHECK_EQ(group, "edit keeps user .tmp: exit 0", run.exitCode, 0);
        CHECK_EQ(group, "edit keeps user .tmp: stderr empty", run.err, std::string());
        CHECK_EQ(group, "edit keeps user .tmp: preset .tmp content", readTextFile(outDir / "out.json.tmp"), std::string("keep me"));
        CHECK_EQ(group, "edit keeps user .tmp: preset .1.tmp content", readTextFile(outDir / "out.json.1.tmp"), std::string("keep me 1"));
        CHECK_EQ(group, "edit keeps user .tmp: only preset numbered temp remains",
                 numberedTemps(outDir, "out.json"), (std::vector<std::string>{"out.json.1.tmp"}));
        CHECK_EQ(group, "edit keeps user .tmp: directory entries", entryCount(outDir), 3U);
        CHECK_EQ(group, "edit keeps user .tmp: target written",
                 parseJsonOrNull(readTextFile(outJson)), parseJsonOrNull(kBaseV2));
    }

    // FR-1: a directory target fails with the frozen message before any temp file is created; the
    // directory and the preset .tmp files beside it stay untouched (prefixes per data-models 17.1).
    const fs::path dirTargets = atomicDir / "dir_targets";
    fs::create_directories(dirTargets);
    {
        const fs::path target = dirTargets / "render_target";
        fs::create_directories(target);
        writeTextFile(dirTargets / "render_target.tmp", "keep me");
        writeTextFile(dirTargets / "render_target.1.tmp", "keep me 1");
        const RunResult run = runCli({"render", validPath.string(), target.string()});
        CHECK_TRUE(group, "render directory target: non-zero exit", run.exitCode != 0);
        CHECK_EQ(group, "render directory target: exact stderr", run.err,
                 std::string("error: WavWriter: output path is a directory: ") + target.string() + "\n");
        CHECK_TRUE(group, "render directory target: directory retained", fs::is_directory(target));
        CHECK_EQ(group, "render directory target: directory stays empty", entryCount(target), 0U);
        CHECK_EQ(group, "render directory target: preset .tmp preserved", readTextFile(dirTargets / "render_target.tmp"), std::string("keep me"));
        CHECK_EQ(group, "render directory target: preset .1.tmp preserved", readTextFile(dirTargets / "render_target.1.tmp"), std::string("keep me 1"));
        CHECK_EQ(group, "render directory target: no new numbered temp file",
                 numberedTemps(dirTargets, "render_target"), (std::vector<std::string>{"render_target.1.tmp"}));
    }
    {
        const fs::path target = dirTargets / "edit_target";
        fs::create_directories(target);
        writeTextFile(dirTargets / "edit_target.tmp", "keep me");
        writeTextFile(dirTargets / "edit_target.1.tmp", "keep me 1");
        const RunResult run = runCli({"edit", validPath.string(), emptyCommandsPath.string(), target.string()});
        CHECK_TRUE(group, "edit directory target: non-zero exit", run.exitCode != 0);
        CHECK_EQ(group, "edit directory target: exact stderr", run.err,
                 std::string("error: Project JSON: output path is a directory: ") + target.string() + "\n");
        CHECK_TRUE(group, "edit directory target: directory retained", fs::is_directory(target));
        CHECK_EQ(group, "edit directory target: directory stays empty", entryCount(target), 0U);
        CHECK_EQ(group, "edit directory target: preset .tmp preserved", readTextFile(dirTargets / "edit_target.tmp"), std::string("keep me"));
        CHECK_EQ(group, "edit directory target: preset .1.tmp preserved", readTextFile(dirTargets / "edit_target.1.tmp"), std::string("keep me 1"));
        CHECK_EQ(group, "edit directory target: no new numbered temp file",
                 numberedTemps(dirTargets, "edit_target"), (std::vector<std::string>{"edit_target.1.tmp"}));
    }
    {
        const fs::path target = dirTargets / "json2midi_target";
        fs::create_directories(target);
        writeTextFile(dirTargets / "json2midi_target.tmp", "keep me");
        writeTextFile(dirTargets / "json2midi_target.1.tmp", "keep me 1");
        const RunResult run = runCli({"json2midi", validPath.string(), target.string()});
        CHECK_TRUE(group, "json2midi directory target: non-zero exit", run.exitCode != 0);
        CHECK_EQ(group, "json2midi directory target: exact stderr", run.err,
                 std::string("error: output path is a directory: ") + target.string() + "\n");
        CHECK_TRUE(group, "json2midi directory target: directory retained", fs::is_directory(target));
        CHECK_EQ(group, "json2midi directory target: directory stays empty", entryCount(target), 0U);
        CHECK_EQ(group, "json2midi directory target: preset .tmp preserved", readTextFile(dirTargets / "json2midi_target.tmp"), std::string("keep me"));
        CHECK_EQ(group, "json2midi directory target: preset .1.tmp preserved", readTextFile(dirTargets / "json2midi_target.1.tmp"), std::string("keep me 1"));
        CHECK_EQ(group, "json2midi directory target: no new numbered temp file",
                 numberedTemps(dirTargets, "json2midi_target"), (std::vector<std::string>{"json2midi_target.1.tmp"}));
    }

    // FR-2 (docs/requirements.md v0.9.2 FR-2, data-models 17.2): saving the project into another
    // directory rebases audioSources[].path to ../v092_a/take.wav, so the edited project renders
    // the original +1000 source rather than v092_b's same-named -1000 decoy.
    {
        const fs::path dirA = gTmpDir / "v092_a";
        const fs::path dirB = gTmpDir / "v092_b";
        fs::create_directories(dirA);
        fs::create_directories(dirB);
        const std::pair<std::int16_t, std::int16_t> plusFrame{1000, 1000};
        const std::pair<std::int16_t, std::int16_t> minusFrame{-1000, -1000};
        writePcmWav(dirA / "take.wav", std::vector<std::pair<std::int16_t, std::int16_t>>(100, plusFrame));
        writePcmWav(dirB / "take.wav", std::vector<std::pair<std::int16_t, std::int16_t>>(100, minusFrame));
        const json source = json{{"id", "s4"}, {"path", "take.wav"}, {"sampleRate", 48000},
                                 {"channels", 2}, {"frameCount", 100}};
        json track = v2Track("t1", json::array({v4AudioClip("c5", 0, 4, "s4")}));
        track["name"] = "Audio";
        const json project = v4AudioProject(json::array({source}), json::array({track}));
        writeTextFile(dirA / "project.json", project.dump());

        const fs::path wavA = gTmpDir / "v092_a_rendered.wav";
        const fs::path wavB = gTmpDir / "v092_b_rendered.wav";
        fs::remove(wavA);
        fs::remove(wavB);
        const RunResult renderA = runCli({"render", (dirA / "project.json").string(), wavA.string()});
        CHECK_EQ(group, "cross-dir save: render source project exit 0", renderA.exitCode, 0);
        CHECK_EQ(group, "cross-dir save: render source project stderr empty", renderA.err, std::string());

        const fs::path edited = dirB / "edited.json";
        fs::remove(edited);
        const RunResult editRun = runCli({"edit", (dirA / "project.json").string(),
                                          emptyCommandsPath.string(), edited.string()});
        CHECK_EQ(group, "cross-dir save: edit exit 0", editRun.exitCode, 0);
        CHECK_EQ(group, "cross-dir save: edit stderr empty", editRun.err, std::string());
        const json editedJson = fs::exists(edited) ? parseJsonOrNull(readTextFile(edited)) : json();
        CHECK_TRUE(group, "cross-dir save: edited output parses", editedJson.is_object());
        if (editedJson.is_object() && editedJson.contains("audioSources") &&
            editedJson["audioSources"].size() == 1U) {
            CHECK_EQ(group, "cross-dir save: audio source id kept", editedJson["audioSources"][0].value("id", ""), std::string("s4"));
            CHECK_EQ(group, "cross-dir save: audio source path rebased", editedJson["audioSources"][0].value("path", ""),
                     std::string("../v092_a/take.wav"));
        } else {
            CHECK_TRUE(group, "cross-dir save: edited output has one audio source", false);
        }

        const RunResult renderB = runCli({"render", edited.string(), wavB.string()});
        CHECK_EQ(group, "cross-dir save: render edited project exit 0", renderB.exitCode, 0);
        CHECK_EQ(group, "cross-dir save: render edited project stderr empty", renderB.err, std::string());
        const WavBytes bytesA = fs::exists(wavA) ? readBytesFile(wavA) : WavBytes();
        const WavBytes bytesB = fs::exists(wavB) ? readBytesFile(wavB) : WavBytes();
        CHECK_TRUE(group, "cross-dir save: a.wav non-empty", !bytesA.empty());
        CHECK_TRUE(group, "cross-dir save: b.wav byte-identical to a.wav", !bytesB.empty() && bytesB == bytesA);
        const WavInfo infoA = parseWav(bytesA);
        const WavInfo infoB = parseWav(bytesB);
        CHECK_TRUE(group, "cross-dir save: a.wav parses", infoA.valid);
        CHECK_TRUE(group, "cross-dir save: b.wav parses", infoB.valid);
        if (infoA.valid) {
            CHECK_EQ(group, "cross-dir save: a.wav frame count 100", infoA.frameCount, 100U);
            CHECK_EQ(group, "cross-dir save: a.wav first left sample +1000", infoA.left[0], static_cast<std::int16_t>(1000));
            CHECK_EQ(group, "cross-dir save: a.wav first right sample +1000", infoA.right[0], static_cast<std::int16_t>(1000));
        }
        if (infoB.valid) {
            CHECK_EQ(group, "cross-dir save: b.wav first left sample +1000 (original source, not the v092_b -1000 decoy)",
                     infoB.left[0], static_cast<std::int16_t>(1000));
            CHECK_EQ(group, "cross-dir save: b.wav first right sample +1000", infoB.right[0], static_cast<std::int16_t>(1000));
        }
        if (bytesA.size() >= 46U) {
            CHECK_EQ(group, "cross-dir save: first PCM sample at offset 44 is +1000 (LE)", readLe16(bytesA, 44),
                     static_cast<std::uint16_t>(1000));
        } else {
            CHECK_TRUE(group, "cross-dir save: a.wav has PCM samples", false);
        }
    }

    // FR-3 (docs/requirements.md v0.9.2 FR-3, data-models 17.3): a GBK (non-UTF-8) SMF track name is
    // replaced with the default name Track 1, reported as a warning, and the JSON stays readable.
    {
        const Bytes gbkTrack = bytes({0x00, 0xFF, 0x03, 0x04, 0xD2, 0xF4, 0xC9, 0xAB,
                                      0x00, 0x90, 0x3C, 0x64, 0x81, 0x70, 0x80, 0x3C, 0x00,
                                      0x00, 0xFF, 0x2F, 0x00});
        const fs::path inMid = gTmpDir / "v092_gbk.mid";
        const fs::path outJson = gTmpDir / "v092_gbk.json";
        fs::remove(outJson);
        writeBytesFile(inMid, smf(0, 960, {gbkTrack}));
        const RunResult run = runCli({"midi2json", inMid.string(), outJson.string()});
        CHECK_EQ(group, "GBK track name: midi2json exit 0", run.exitCode, 0);
        CHECK_TRUE(group, "GBK track name: stderr contains non-UTF-8 warning",
                   run.err.find("warning: SMF track 1: non-UTF-8 track name replaced with \"Track 1\"") != std::string::npos);
        CHECK_EQ(group, "GBK track name: exact stderr", run.err,
                 std::string("warning: SMF track 1: non-UTF-8 track name replaced with \"Track 1\"\n"));
        CHECK_TRUE(group, "GBK track name: output JSON written", fs::exists(outJson));
        const json parsed = fs::exists(outJson) ? parseJsonOrNull(readTextFile(outJson)) : json();
        CHECK_TRUE(group, "GBK track name: output parses", parsed.is_object());
        if (parsed.is_object() && parsed.contains("tracks") && parsed["tracks"].size() == 1U) {
            CHECK_EQ(group, "GBK track name: replaced with Track 1", parsed["tracks"][0].value("name", ""), std::string("Track 1"));
        } else {
            CHECK_TRUE(group, "GBK track name: one track present", false);
        }
        const RunResult showRun = runCli({"show", outJson.string()});
        CHECK_EQ(group, "GBK track name: show exit 0", showRun.exitCode, 0);
        CHECK_EQ(group, "GBK track name: show stderr empty", showRun.err, std::string());
        CHECK_TRUE(group, "GBK track name: show stdout contains tracks=1", showRun.out.find("tracks=1") != std::string::npos);
    }

    // FR-8 (docs/requirements.md v0.9.2 FR-8, data-models 17.8): the imported clip covers the trailing
    // CC64 release at relative tick 960 (length 961), so render sustains it to 26400 frames.
    {
        const Bytes pedalTrack = bytes({0x00, 0xB0, 0x40, 0x7F,
                                        0x00, 0x90, 0x3C, 0x64,
                                        0x81, 0x70, 0x80, 0x3C, 0x00,
                                        0x85, 0x50, 0xB0, 0x40, 0x00,
                                        0x00, 0xFF, 0x2F, 0x00});
        CHECK_EQ(group, "trailing CC64: fixture track length 0x16", pedalTrack.size(), static_cast<std::size_t>(0x16));
        const fs::path inMid = gTmpDir / "v092_pedal.mid";
        const fs::path outJson = gTmpDir / "v092_pedal.json";
        const fs::path outWav = gTmpDir / "v092_pedal.wav";
        fs::remove(outJson);
        fs::remove(outWav);
        writeBytesFile(inMid, smf(0, 960, {pedalTrack}));
        const RunResult run = runCli({"midi2json", inMid.string(), outJson.string()});
        CHECK_EQ(group, "trailing CC64: midi2json exit 0", run.exitCode, 0);
        CHECK_EQ(group, "trailing CC64: midi2json stderr empty", run.err, std::string());
        const json parsed = fs::exists(outJson) ? parseJsonOrNull(readTextFile(outJson)) : json();
        CHECK_TRUE(group, "trailing CC64: project parses", parsed.is_object());
        if (parsed.is_object() && parsed.contains("tracks") && parsed["tracks"].size() == 1U &&
            parsed["tracks"][0].contains("clips") && parsed["tracks"][0]["clips"].size() == 1U) {
            const json& clip = parsed["tracks"][0]["clips"][0];
            CHECK_EQ(group, "trailing CC64: clip lengthTicks 961", clip.value("lengthTicks", -1), 961);
            bool releaseInsideClip = false;
            if (clip.contains("controlEvents") && clip["controlEvents"].is_array()) {
                for (const auto& ev : clip["controlEvents"]) {
                    if (ev.value("type", "") == "control_change" && ev.value("number", -1) == 64 &&
                        ev.value("value", -1) == 0 && ev.value("tick", -1) == 960) {
                        releaseInsideClip = true;
                    }
                }
            }
            CHECK_TRUE(group, "trailing CC64: CC64 release at relative tick 960 inside clip window", releaseInsideClip);
        } else {
            CHECK_TRUE(group, "trailing CC64: one track with one clip", false);
        }
        const RunResult renderRun = runCli({"render", outJson.string(), outWav.string()});
        CHECK_EQ(group, "trailing CC64: render exit 0", renderRun.exitCode, 0);
        CHECK_EQ(group, "trailing CC64: render stderr empty", renderRun.err, std::string());
        CHECK_TRUE(group, "trailing CC64: render stdout contains frames=26400",
                   renderRun.out.find("frames=26400") != std::string::npos);
        CHECK_EQ(group, "trailing CC64: render exact summary", renderRun.out,
                 std::string("rendered: sampleRate=48000 channels=2 frames=26400 duration=0.550s\n"));
        const WavInfo wav = fs::exists(outWav) ? parseWav(readBytesFile(outWav)) : WavInfo();
        CHECK_TRUE(group, "trailing CC64: WAV parses", wav.valid);
        if (wav.valid) CHECK_EQ(group, "trailing CC64: WAV frame count 26400", wav.frameCount, 26400U);
    }

    // FR-6 (docs/requirements.md v0.9.2 FR-6, data-models 17.6): a raw NUL byte (and anything after
    // it) is rejected by all three JSON entry points with the layer's exact message.
    {
        const fs::path cleanQuery = gTmpDir / "v092_valid_query.json";
        writeTextFile(cleanQuery, "{\"schema\":1,\"queries\":[{\"op\":\"list_tracks\"}]}");
        const RunResult cleanQueryRun = runCli({"query", validPath.string(), cleanQuery.string()});
        CHECK_EQ(group, "raw NUL: valid query input still exits 0", cleanQueryRun.exitCode, 0);

        const fs::path nulProject = gTmpDir / "v092_nul_project.json";
        const fs::path nulCommands = gTmpDir / "v092_nul_commands.json";
        const fs::path nulQuery = gTmpDir / "v092_nul_query.json";
        writeTextFile(nulProject, kBaseV2 + std::string(1, '\0') + "garbage");
        writeTextFile(nulCommands, commandFile(json::array()).dump() + std::string(1, '\0') + "garbage");
        writeTextFile(nulQuery, readTextFile(cleanQuery) + std::string(1, '\0') + "garbage");

        const RunResult showRun = runCli({"show", nulProject.string()});
        CHECK_TRUE(group, "raw NUL project: show non-zero exit", showRun.exitCode != 0);
        CHECK_EQ(group, "raw NUL project: show exact stderr", showRun.err,
                 std::string("error: Project JSON: invalid JSON: raw NUL byte in input\n"));
        CHECK_EQ(group, "raw NUL project: show no stdout", showRun.out, std::string());

        const fs::path editOut = gTmpDir / "v092_nul_edit_out.json";
        fs::remove(editOut);
        const RunResult editRun = runCli({"edit", validPath.string(), nulCommands.string(), editOut.string()});
        CHECK_TRUE(group, "raw NUL commands: edit non-zero exit", editRun.exitCode != 0);
        CHECK_EQ(group, "raw NUL commands: edit exact stderr", editRun.err,
                 std::string("error: Command JSON: invalid JSON: raw NUL byte in input\n"));
        CHECK_TRUE(group, "raw NUL commands: edit writes no output", !fs::exists(editOut));

        const RunResult queryRun = runCli({"query", validPath.string(), nulQuery.string()});
        CHECK_TRUE(group, "raw NUL query: query non-zero exit", queryRun.exitCode != 0);
        CHECK_EQ(group, "raw NUL query: query exact stderr", queryRun.err,
                 std::string("error: Query JSON: invalid JSON: raw NUL byte in input\n"));
        CHECK_EQ(group, "raw NUL query: query no stdout", queryRun.out, std::string());

        // json2midi is the Project JSON export path: it loads the project through ProjectJson::read.
        const fs::path j2mOut = gTmpDir / "v092_nul_out.mid";
        fs::remove(j2mOut);
        const RunResult j2mRun = runCli({"json2midi", nulProject.string(), j2mOut.string()});
        CHECK_TRUE(group, "raw NUL project: json2midi non-zero exit", j2mRun.exitCode != 0);
        CHECK_EQ(group, "raw NUL project: json2midi exact stderr", j2mRun.err,
                 std::string("error: Project JSON: invalid JSON: raw NUL byte in input\n"));
        CHECK_TRUE(group, "raw NUL project: json2midi writes no output", !fs::exists(j2mOut));

        // midi2json reads SMF, not Project JSON: the JSON text fails in the SMF reader and still
        // writes no output. (The issue draft named midi2json for the Project JSON message; the
        // Project JSON entry on the export path is json2midi, checked above.)
        const fs::path m2jOut = gTmpDir / "v092_nul_out.json";
        fs::remove(m2jOut);
        const RunResult m2jRun = runCli({"midi2json", nulProject.string(), m2jOut.string()});
        CHECK_TRUE(group, "raw NUL project: midi2json non-zero exit", m2jRun.exitCode != 0);
        CHECK_TRUE(group, "raw NUL project: midi2json writes no output", !fs::exists(m2jOut));
    }

    // FR-12 (docs/requirements.md v0.9.2 FR-12, data-models 17.12): a status byte in a channel
    // message data position (bend low byte 0x80) is a parse error with the exact message.
    {
        const Bytes badBendTrack = bytes({0x00, 0xE0, 0x80, 0x00, 0x00, 0x90, 0x3C, 0x64,
                                          0x81, 0x70, 0x80, 0x3C, 0x00, 0x00, 0xFF, 0x2F, 0x00});
        CHECK_EQ(group, "SMF data byte: bad-bend track length 0x11", badBendTrack.size(), static_cast<std::size_t>(0x11));
        const fs::path badIn = gTmpDir / "v092_bend.mid";
        const fs::path badOut = gTmpDir / "v092_bend.json";
        fs::remove(badOut);
        writeBytesFile(badIn, smf(0, 960, {badBendTrack}));
        const RunResult badRun = runCli({"midi2json", badIn.string(), badOut.string()});
        CHECK_TRUE(group, "SMF data byte: 0x80 data byte non-zero exit", badRun.exitCode != 0);
        CHECK_EQ(group, "SMF data byte: exact stderr", badRun.err,
                 std::string("error: SMF: data byte out of range: 0x80\n"));
        CHECK_TRUE(group, "SMF data byte: no output written", !fs::exists(badOut));

        // Control: the same bend with data bytes 00 01 (value (1 << 7) | 0 = 128) parses.
        const Bytes okBendTrack = bytes({0x00, 0xE0, 0x00, 0x01, 0x00, 0x90, 0x3C, 0x64,
                                         0x81, 0x70, 0x80, 0x3C, 0x00, 0x00, 0xFF, 0x2F, 0x00});
        CHECK_EQ(group, "SMF data byte: legal-bend track length 0x11", okBendTrack.size(), static_cast<std::size_t>(0x11));
        const fs::path okIn = gTmpDir / "v092_bend_ok.mid";
        const fs::path okOut = gTmpDir / "v092_bend_ok.json";
        fs::remove(okOut);
        writeBytesFile(okIn, smf(0, 960, {okBendTrack}));
        const RunResult okRun = runCli({"midi2json", okIn.string(), okOut.string()});
        CHECK_EQ(group, "SMF data byte: legal bend exit 0", okRun.exitCode, 0);
        CHECK_EQ(group, "SMF data byte: legal bend stderr empty", okRun.err, std::string());
        const json okJson = fs::exists(okOut) ? parseJsonOrNull(readTextFile(okOut)) : json();
        CHECK_TRUE(group, "SMF data byte: legal bend project parses", okJson.is_object());
        bool bendParsed = false;
        if (okJson.is_object() && okJson.contains("tracks") && okJson["tracks"].size() == 1U &&
            okJson["tracks"][0].contains("clips") && okJson["tracks"][0]["clips"].size() == 1U &&
            okJson["tracks"][0]["clips"][0].contains("controlEvents")) {
            for (const auto& ev : okJson["tracks"][0]["clips"][0]["controlEvents"]) {
                if (ev.value("type", "") == "pitch_bend" && ev.value("value", -1) == 128) bendParsed = true;
            }
        }
        CHECK_TRUE(group, "SMF data byte: legal bend yields pitch_bend value 128", bendParsed);
    }
}

void testV010(const std::string& cliPath) {
    (void)cliPath;  // the suite drives the CLI through gCliPath / runCli; kept for the issue signature
    const std::string group = "v0.10.0 android audio and autosave";

    // Valid project (kBaseV2: 2 tracks, 2 clips, 3 notes, 2 control events) written to disk.
    const fs::path validPath = gTmpDir / "v010_valid.json";
    writeTextFile(validPath, kBaseV2);
    const std::string validText = readTextFile(validPath);

    // The second project text (for generation 2) is the fixture with track t1 renamed through
    // the CLI's `edit` command, so the recovered text equals a project the CLI itself wrote.
    const fs::path renameCmd = gTmpDir / "v010_rename_commands.json";
    const json renameCommands =
        commandFile(json::array({cmd("set_track_name", json{{"trackId", "t1"}, {"name", "Renamed"}})}));
    writeTextFile(renameCmd, renameCommands.dump());
    const fs::path changedPath = gTmpDir / "v010_changed.json";
    const RunResult editRun = runCli({"edit", validPath.string(), renameCmd.string(), changedPath.string()});
    CHECK_EQ(group, "edit changed project: exit 0", editRun.exitCode, 0);
    const std::string changedText = readTextFile(changedPath);
    CHECK_TRUE(group, "changed project text differs from original", changedText != validText);

    const fs::path slotPath = gTmpDir / "v010_slot.autosave";
    fs::remove(slotPath);
    {
        const RunResult run = runCli({"autosave", "save", validPath.string(), slotPath.string()});
        CHECK_EQ(group, "autosave save: exit 0", run.exitCode, 0);
        CHECK_EQ(group, "autosave save: exact stdout", run.out, std::string("autosave: generation=1\n"));
        CHECK_EQ(group, "autosave save: stderr empty", run.err, std::string());
    }
    {
        const RunResult run = runCli({"autosave", "save", changedPath.string(), slotPath.string()});
        CHECK_EQ(group, "autosave save changed: exit 0", run.exitCode, 0);
        CHECK_EQ(group, "autosave save changed: exact stdout", run.out, std::string("autosave: generation=2\n"));
        CHECK_EQ(group, "autosave save changed: stderr empty", run.err, std::string());
    }

    // Recover the generation-2 slot: counts are the kBaseV2 fixture's.
    const fs::path outPath = gTmpDir / "v010_recovered.json";
    fs::remove(outPath);
    {
        const RunResult run = runCli({"autosave", "recover", slotPath.string(), outPath.string()});
        CHECK_EQ(group, "autosave recover: exit 0", run.exitCode, 0);
        CHECK_EQ(group, "autosave recover: exact stdout", run.out,
                 std::string("recovered: generation=2 tracks=2 notes=3 controlEvents=2\n"));
        CHECK_EQ(group, "autosave recover: stderr empty", run.err, std::string());
        CHECK_TRUE(group, "autosave recover: output written", fs::exists(outPath));
        CHECK_EQ(group, "autosave recover: output text equals current project", readTextFile(outPath), changedText);
    }
    {
        const RunResult run = runCli({"show", outPath.string()});
        CHECK_EQ(group, "autosave recover: show exit 0", run.exitCode, 0);
        CHECK_EQ(group, "autosave recover: show stderr empty", run.err, std::string());
        CHECK_EQ(group, "autosave recover: show summary", run.out,
                 std::string("ppq=960 tracks=2 clips=2 notes=3 controlEvents=2\n"));
    }

    // Recovered output can be edited further (rename t1 to Edited, distinct from the slot text).
    {
        const fs::path editCmd = gTmpDir / "v010_edit_commands.json";
        const json editCommands =
            commandFile(json::array({cmd("set_track_name", json{{"trackId", "t1"}, {"name", "Edited"}})}));
        writeTextFile(editCmd, editCommands.dump());
        const fs::path editOut = gTmpDir / "v010_recovered_edited.json";
        fs::remove(editOut);
        const RunResult run = runCli({"edit", outPath.string(), editCmd.string(), editOut.string()});
        CHECK_EQ(group, "autosave recover then edit: exit 0", run.exitCode, 0);
        CHECK_EQ(group, "autosave recover then edit: stderr empty", run.err, std::string());
        const json edited = fs::exists(editOut) ? parseJsonOrNull(readTextFile(editOut)) : json();
        bool editedName = false;
        for (const auto& track : edited.value("tracks", json::array())) {
            if (track.value("id", "") == "t1" && track.value("name", "") == "Edited") editedName = true;
        }
        CHECK_TRUE(group, "autosave recover then edit: command applied", editedName);
    }

    // Corrupt slot (hand-written bad JSON): error prefix, no output written.
    {
        const fs::path badSlot = gTmpDir / "v010_bad.autosave";
        writeTextFile(badSlot, "{ not valid json");
        const fs::path badOut = gTmpDir / "v010_bad_out.json";
        fs::remove(badOut);
        // The corrupt slot is a fixed error path; the message is asserted by prefix.
        const RunResult run = runCli({"autosave", "recover", badSlot.string(), badOut.string()});
        CHECK_EQ(group, "autosave recover bad slot: exit 1", run.exitCode, 1);
        CHECK_EQ(group, "autosave recover bad slot: stdout empty", run.out, std::string());
        CHECK_TRUE(group, "autosave recover bad slot: stderr prefix",
                   run.err.rfind("error: AutoSave: ", 0) == 0);
        CHECK_TRUE(group, "autosave recover bad slot: no output", !fs::exists(badOut));
    }

    // Missing slot: exact cannot-open message, no output.
    {
        const fs::path missingSlot = gTmpDir / "v010_missing.autosave";
        fs::remove(missingSlot);
        const fs::path missingOut = gTmpDir / "v010_missing_out.json";
        fs::remove(missingOut);
        const RunResult run = runCli({"autosave", "recover", missingSlot.string(), missingOut.string()});
        CHECK_EQ(group, "autosave recover missing slot: exit 1", run.exitCode, 1);
        CHECK_EQ(group, "autosave recover missing slot: stdout empty", run.out, std::string());
        CHECK_EQ(group, "autosave recover missing slot: exact stderr", run.err,
                 std::string("error: AutoSave: cannot open file: ") + missingSlot.string() + "\n");
        CHECK_TRUE(group, "autosave recover missing slot: no output", !fs::exists(missingOut));
    }

    // Slot path is a directory (save and recover): exact directory message.
    {
        const fs::path slotDir = gTmpDir / "v010_slot_dir";
        fs::remove_all(slotDir);
        fs::create_directories(slotDir);
        const RunResult saveRun = runCli({"autosave", "save", validPath.string(), slotDir.string()});
        CHECK_EQ(group, "autosave save slot directory: exit 1", saveRun.exitCode, 1);
        CHECK_EQ(group, "autosave save slot directory: stdout empty", saveRun.out, std::string());
        CHECK_EQ(group, "autosave save slot directory: exact stderr", saveRun.err,
                 std::string("error: AutoSave: output path is a directory: ") + slotDir.string() + "\n");
        CHECK_TRUE(group, "autosave save slot directory: directory retained", fs::is_directory(slotDir));

        const fs::path dirOut = gTmpDir / "v010_slot_dir_out.json";
        fs::remove(dirOut);
        const RunResult recoverRun = runCli({"autosave", "recover", slotDir.string(), dirOut.string()});
        CHECK_EQ(group, "autosave recover slot directory: exit 1", recoverRun.exitCode, 1);
        CHECK_EQ(group, "autosave recover slot directory: exact stderr", recoverRun.err,
                 std::string("error: AutoSave: cannot open file: ") + slotDir.string() + "\n");
        CHECK_TRUE(group, "autosave recover slot directory: no output", !fs::exists(dirOut));
    }

    // Argument count errors: 4 or 6 args, exit 2, stdout empty, stderr contains usage:.
    for (const std::vector<std::string>& args :
         {std::vector<std::string>{"autosave", "save", validPath.string()},
          std::vector<std::string>{"autosave", "save", validPath.string(), slotPath.string(), "extra"},
          std::vector<std::string>{"autosave", "recover", slotPath.string()},
          std::vector<std::string>{"autosave", "recover", slotPath.string(), outPath.string(), "extra"}}) {
        const RunResult run = runCli(args);
        CHECK_EQ(group, "autosave arg count: exit 2", run.exitCode, 2);
        CHECK_EQ(group, "autosave arg count: stdout empty", run.out, std::string());
        CHECK_TRUE(group, "autosave arg count: stderr contains usage:",
                   run.err.find("usage:") != std::string::npos);
    }

    // Unknown subcommand: unknown command line first, then usage.
    {
        const RunResult run = runCli({"autosave", "bogus", "a", "b"});
        CHECK_EQ(group, "autosave bogus: exit 2", run.exitCode, 2);
        CHECK_EQ(group, "autosave bogus: stdout empty", run.out, std::string());
        CHECK_TRUE(group, "autosave bogus: stderr starts with unknown command",
                   run.err.rfind("unknown command: bogus\n", 0) == 0);
        CHECK_TRUE(group, "autosave bogus: stderr contains usage:",
                   run.err.find("usage:") != std::string::npos);
    }

    // Bare `autosave` (2 args): exit 2, stderr contains usage:.
    {
        const RunResult run = runCli({"autosave"});
        CHECK_EQ(group, "bare autosave: exit 2", run.exitCode, 2);
        CHECK_EQ(group, "bare autosave: stdout empty", run.out, std::string());
        CHECK_TRUE(group, "bare autosave: stderr contains usage:",
                   run.err.find("usage:") != std::string::npos);
    }
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::cerr << "usage: acceptance_test <path-to-daw_cli.exe> [group-filter]\n";
        return 2;
    }
    gCliPath = fs::absolute(argv[1]);
    if (!fs::exists(gCliPath)) {
        std::cerr << "daw_cli not found: " << gCliPath.string() << "\n";
        return 2;
    }
    gTmpDir = fs::current_path() / "build" / "acceptance_tmp";
    std::error_code ec;
    fs::remove_all(gTmpDir, ec);
    fs::create_directories(gTmpDir);

    testFormatAndDivisionErrors();
    testFormat0AndVlqRunningStatus();
    testRunningStatusResetByMetaFails();
    testEndOfTrackStopsParsing();
    testTrackNameLastWinsAndFallback();
    testNotePairingSemantics();
    testAllControlEventsMapping();
    testPitchBendCombinationExhaustive();
    testTimelineDefaultsAndScaling();
    testDefaultInsertedWhenFirstTempoAfterTickZero();
    testNonDivisiblePpqRounding();
    testArrangementRules();
    testCanonicalControlOrder();
    testJsonShape();
    testTrackNameEmptyFallsBackAndWarnings();
    testFormatOtherThanZeroAndOneRejected();
    testUnknownMetaAndSysExDoNotCreateTrack();
    testJsonToMidiRejectsPartialOutputWhenInvalid();
    testRoundTripMidiJsonMidiJson();
    testRoundTripJsonMidiJson();
    testJsonToMidiEmptyProjectAllowed();
    testV1MigrationViaCli();
    testV1MigrationEdgeCases();
    testV1JsonValidationErrors();
    testV2JsonValidationErrors();
    testCliShowSummary();
    testCliNotesOutput();
    testCliControlsOutput();
    testCliEditEmptyBatchAndSummary();
    testCliEditAllCommandsBatch();
    testCliEditCommandSemantics();
    testCliEditCommandErrors();
    testCliEditCommandFileErrors();
    testRealMidiFileRoundTrip();
    testUsageErrors();
    testSuccessfulCliReportsCounts();
    testImportIdAssignmentOrder();
    testExportAbsoluteTicksAndSameTickPriority();
    testMidiImportExportRoundTripStability();

    testRenderExampleWavHeaderAndSummary();
    testRenderDeterminism();
    testRenderMultiSegmentTempoFrames();
    testRenderEmptyProject();
    testRenderV1Migration();
    testRenderClipWindow();
    testRenderZeroDurationNote();
    testRenderMixing();
    testRenderAutomation();
    testRenderErrorHandling();
    testRenderPerformance60s();

    testV07V3RoundTripAndSourceVersionHidden();
    testV07V2ToV3Migration();
    testV07V1ToV3Migration();
    testV07MarkerCommands();
    testV07ListMarkersQueryOp();
    testV07QuantizeNotes();
    testV07SplitAndMergeClips();
    testV07UnsupportedVersion6();
    testV08AudioCommandsViaEdit();
    testV08AudioCommandErrorsViaEdit();
    testV08ListAudioSourcesQuery();
    testV08V3ToV4MigrationNotice();
    testV08MidiLoopRender();
    testV08AudioClipAndSamplerRender();
    testV09EffectsCommandsViaEdit();
    testV09EffectsCommandErrorsViaEdit();
    testV09EffectsQueryOutput();
    testV09V4ToV5Migration();
    testV09EffectsRender();
    testV091();
    testV092(gCliPath.string());
    testV010(gCliPath.string());

    std::cout << "\nchecks=" << gChecks << " failures=" << gFailures << "\n";
    return gFailures == 0 ? 0 : 1;
}
