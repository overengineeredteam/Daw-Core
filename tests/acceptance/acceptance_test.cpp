// Black-box acceptance tests for daw_cli midi2json / json2midi.
// Written only from docs/requirements.md and docs/data-models.md.
// Build: g++ -std=c++20 -I third_party tests/acceptance/acceptance_test.cpp -o build/acceptance_test.exe
// Run:   build/acceptance_test.exe build/dev/bin/daw_cli.exe

#include <nlohmann/json.hpp>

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

fs::path gCliPath;
fs::path gTmpDir;

std::string shellQuote(const std::string& s) {
    // Paths are plain ASCII; double quotes keep spaces intact under cmd.exe.
    std::string out = "\"";
    for (char ch : s) {
        if (ch == '"') out.push_back('"');
        out.push_back(ch);
    }
    out.push_back('"');
    return out;
}

RunResult runCli(const std::vector<std::string>& args) {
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
    result.out = readTextFile(outFile);
    result.err = readTextFile(errFile);
    return result;
}

// ---------- JSON helpers ----------

json findNote(const json& project, const std::string& trackName, int pitch, int velocity,
              int channel, int startTick, int durationTicks) {
    if (!project.contains("tracks")) return json();
    for (const auto& track : project["tracks"]) {
        if (track.value("name", "") != trackName) continue;
        for (const auto& note : track["notes"]) {
            if (note.value("pitch", -1) == pitch && note.value("velocity", -1) == velocity &&
                note.value("channel", -1) == channel && note.value("startTick", -1) == startTick &&
                note.value("durationTicks", -1) == durationTicks) {
                return note;
            }
        }
    }
    return json();
}

bool hasNote(const json& project, const std::string& trackName, int pitch, int velocity,
             int channel, int startTick, int durationTicks) {
    return !findNote(project, trackName, pitch, velocity, channel, startTick, durationTicks)
                .is_null();
}

const json* findTrack(const json& project, const std::string& trackName) {
    if (!project.contains("tracks") || !project["tracks"].is_array()) return nullptr;
    for (const auto& track : project["tracks"]) {
        if (track.is_object() && track.value("name", "") == trackName) return &track;
    }
    return nullptr;
}

json findControl(const json* track, const std::string& type, int tick, int channel) {
    if (track == nullptr || !track->contains("controlEvents")) return json();
    for (const auto& control : (*track)["controlEvents"]) {
        if (control.value("type", "") == type && control.value("tick", -1) == tick &&
            control.value("channel", -1) == channel) {
            return control;
        }
    }
    return json();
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

// ---------- Test cases ----------

const char* kF1 = "FR-1 SMF parse";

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
    CHECK_TRUE("FR-2 note pairing", "NoteOn 60 is present with tick-scaled duration",
               hasNote(project, "Track 1", 60, 100, 0, 0, 510));
    CHECK_TRUE("FR-2 note pairing", "running status NoteOn 64 is present",
               hasNote(project, "Track 1", 64, 90, 0, 0, (255 + 0x3FFF) * 2));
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
    addEndOfTrack(track, 48);  // absolute lastTick = 192+48+48+48 = 336? computed below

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
    bool anyPitch64 = false;
    if (const json* piano = findTrack(project, "Piano")) {
        if (piano->contains("notes")) {
            for (const auto& note : (*piano)["notes"]) {
                if (note.value("pitch", -1) == 64) anyPitch64 = true;
            }
        }
    }
    CHECK_TRUE("FR-2 note pairing", "unmatched NoteOff is dropped (no pitch 64 note)",
               !anyPitch64);
    CHECK_TRUE("FR-2 note pairing", "unmatched NoteOn closes at track lastTick (816-768)",
               hasNote(project, "Piano", 66, 110, 0, 768 * 2, 48 * 2));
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
    // Note so track is non-empty (controls already make it non-empty, this adds note).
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

    const json cc = findControl(tr, "control_change", 0, 0);
    CHECK_TRUE("FR-2 controls", "CC event exists at tick 0 ch0", !cc.is_null());
    if (!cc.is_null()) {
        CHECK_EQ("FR-2 controls", "CC number", cc.value("number", -1), 64);
        CHECK_EQ("FR-2 controls", "CC value", cc.value("value", -1), 127);
    }
    const json prog = findControl(tr, "program_change", 20, 2);
    CHECK_TRUE("FR-2 controls", "ProgramChange exists at scaled tick 20 ch2", !prog.is_null());
    if (!prog.is_null()) CHECK_EQ("FR-2 controls", "program value", prog.value("program", -1), 5);

    const json bendMax = findControl(tr, "pitch_bend", 40, 3);
    CHECK_TRUE("FR-2 controls", "pitch_bend max exists at scaled tick 40", !bendMax.is_null());
    if (!bendMax.is_null()) {
        CHECK_EQ("FR-2 controls", "pitch_bend max (0x7F<<7)|0x7F", bendMax.value("value", -1), 16383);
    }
    const json bendCenter = findControl(tr, "pitch_bend", 60, 3);
    CHECK_TRUE("FR-2 controls", "pitch_bend center exists at scaled tick 60", !bendCenter.is_null());
    if (!bendCenter.is_null()) {
        CHECK_EQ("FR-2 controls", "pitch_bend center (data2<<7)|data1", bendCenter.value("value", -1), 8192);
    }

    const json poly = findControl(tr, "poly_pressure", 60, 4);
    CHECK_TRUE("FR-2 controls", "poly_pressure exists at tick 60 ch4", !poly.is_null());
    if (!poly.is_null()) {
        CHECK_EQ("FR-2 controls", "poly_pressure number", poly.value("number", -1), 60);
        CHECK_EQ("FR-2 controls", "poly_pressure value", poly.value("value", -1), 40);
    }
    const json chanPress = findControl(tr, "channel_pressure", 60, 5);
    CHECK_TRUE("FR-2 controls", "channel_pressure exists at tick 60 ch5", !chanPress.is_null());
    if (!chanPress.is_null()) {
        CHECK_EQ("FR-2 controls", "channel_pressure value", chanPress.value("value", -1), 50);
    }
    const json lateCc = findControl(tr, "control_change", 1020, 7);
    CHECK_TRUE("FR-2 controls", "late CC at scaled tick 1020 exists ch7", !lateCc.is_null());
    if (!lateCc.is_null()) {
        CHECK_EQ("FR-2 controls", "late CC number", lateCc.value("number", -1), 7);
        CHECK_EQ("FR-2 controls", "late CC value", lateCc.value("value", -1), 100);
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
    std::vector<int> values;
    for (const auto& ev : (*tr)["controlEvents"]) values.push_back(ev.value("value", -1));
    const std::vector<int> expected = {0, 127, (0x2A << 7) | 0x55, 8193, 16383};
    CHECK_EQ("FR-2 controls", "pitch bend values (sorted canonical order)", values, expected);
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
    CHECK_EQ("FR-2 timeline", "tempoMap size default 1", project["tempoMap"].size(), 1);
    CHECK_EQ("FR-2 timeline", "default tempo tick", project["tempoMap"][0].value("tick", -1), 0);
    CHECK_EQ("FR-2 timeline", "default tempo value",
             project["tempoMap"][0].value("microsecondsPerQuarter", -1), 500000);
    CHECK_EQ("FR-2 timeline", "timeSignatures size default 1", project["timeSignatures"].size(), 1);
    CHECK_EQ("FR-2 timeline", "default numerator", project["timeSignatures"][0].value("numerator", -1), 4);
    CHECK_EQ("FR-2 timeline", "default denominator", project["timeSignatures"][0].value("denominator", -1), 4);
    CHECK_EQ("FR-2 timeline", "keySignatures not defaulted", project["keySignatures"].size(), 0);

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

    CHECK_EQ("FR-2 timeline", "tempoMap entries", rich["tempoMap"].size(), 2);
    CHECK_EQ("FR-2 timeline", "tempo[0] tick", rich["tempoMap"][0].value("tick", -1), 0);
    CHECK_EQ("FR-2 timeline", "tempo[0] later track wins", rich["tempoMap"][0].value("microsecondsPerQuarter", -1), 600000);
    CHECK_EQ("FR-2 timeline", "tempo[1] tick scaled", rich["tempoMap"][1].value("tick", -1), 1920);
    CHECK_EQ("FR-2 timeline", "tempo[1] value", rich["tempoMap"][1].value("microsecondsPerQuarter", -1), 400000);

    CHECK_EQ("FR-2 timeline", "timeSignatures entries", rich["timeSignatures"].size(), 2);
    CHECK_EQ("FR-2 timeline", "timeSig[0] numerator", rich["timeSignatures"][0].value("numerator", -1), 4);
    CHECK_EQ("FR-2 timeline", "timeSig[0] denominator from exponent", rich["timeSignatures"][0].value("denominator", -1), 4);
    CHECK_EQ("FR-2 timeline", "timeSig[1] tick scaled", rich["timeSignatures"][1].value("tick", -1), 2880 * 2);
    CHECK_EQ("FR-2 timeline", "timeSig[1] numerator 3", rich["timeSignatures"][1].value("numerator", -1), 3);

    CHECK_EQ("FR-2 timeline", "keySignatures entries", rich["keySignatures"].size(), 2);
    CHECK_EQ("FR-2 timeline", "key[0] sharpsFlats same-tick later wins", rich["keySignatures"][0].value("sharpsFlats", -99), 2);
    CHECK_EQ("FR-2 timeline", "key[0] minor true", rich["keySignatures"][0].value("minor", false), true);
    CHECK_EQ("FR-2 timeline", "key[1] tick scaled", rich["keySignatures"][1].value("tick", -1), 960 * 2);
    CHECK_EQ("FR-2 timeline", "key[1] sharpsFlats negative two", rich["keySignatures"][1].value("sharpsFlats", -99), -2);
    CHECK_EQ("FR-2 timeline", "key[1] minor false", rich["keySignatures"][1].value("minor", true), false);

    CHECK_EQ("FR-2 tracks", "empty conductor skipped -> 2 tracks", rich["tracks"].size(), 2);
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
    CHECK_EQ("FR-2 timeline", "tempo size 2", project["tempoMap"].size(), 2);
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
    CHECK_EQ("FR-2 tracks", "empty track produces no Track", project["tracks"].size(), 2);
    if (project["tracks"].size() == 2) {
        CHECK_EQ("FR-2 tracks", "first output track is Band", project["tracks"][0].value("name", ""), std::string("Band"));
        CHECK_EQ("FR-2 tracks", "second output track is Bass", project["tracks"][1].value("name", ""), std::string("Bass"));
        CHECK_EQ("FR-2 tracks", "multi-channel notes stay in one track",
                 project["tracks"][0]["notes"].size(), 2);
    }
    // Canonical note order: startTick, pitch, channel, duration, velocity.
    const json* band = findTrack(project, "Band");
    if (band && band->contains("notes") && (*band)["notes"].size() == 2) {
        CHECK_EQ("FR-2 ordering", "notes sorted by pitch (48 before 60)",
                 (*band)["notes"][0].value("pitch", -1), 48);
        CHECK_EQ("FR-2 ordering", "channel 1 note", (*band)["notes"][0].value("channel", -1), 1);
        CHECK_EQ("FR-2 ordering", "second note pitch 60", (*band)["notes"][1].value("pitch", -1), 60);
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
    addEndOfTrack(track, 0);
    const json project = midiToJson("control_order", smf(0, 480, {track}));
    CHECK_TRUE("FR-2 ordering", "control order parsed", project.is_object());
    if (!project.is_object()) return;
    const json* tr = findTrack(project, "Order");
    if (!tr) {
        CHECK_TRUE("FR-2 ordering", "control order track exists", false);
        return;
    }
    std::vector<std::string> types;
    for (const auto& ev : (*tr)["controlEvents"]) types.push_back(ev.value("type", ""));
    const std::vector<std::string> expected = {
        "control_change", "program_change", "pitch_bend", "poly_pressure", "channel_pressure"};
    CHECK_EQ("FR-2 ordering", "canonical control event type order", types, expected);
}

void testJsonShape() {
    Bytes track;
    addMeta(track, 0, 0x03, ascii("Shape"));
    addEvent(track, 0, channelMessage(0x90, 60, 100));
    addEvent(track, 0, channelMessage(0xC0, 3));
    addEvent(track, 480, channelMessage(0x80, 60, 0));
    addEvent(track, 0, channelMessage(0xB0, 64, 127));
    addEndOfTrack(track, 0);
    const json project = midiToJson("shape", smf(0, 480, {track}));
    CHECK_TRUE("FR-3 shape", "shape project parsed", project.is_object());
    if (!project.is_object()) return;
    CHECK_EQ("FR-3 shape", "format field", project.value("format", ""), std::string("daw.project"));
    CHECK_EQ("FR-3 shape", "version field", project.value("version", -1), 1);
    CHECK_EQ("FR-3 shape", "ppq field", project.value("ppq", -1), 960);
    const json* tr = findTrack(project, "Shape");
    CHECK_TRUE("FR-3 shape", "track present", tr != nullptr);
    if (!tr) return;
    CHECK_EQ("FR-3 shape", "track has exactly the required keys", tr->size(), 3U);
    const json* note = tr->contains("notes") && (*tr)["notes"].size() == 1 ? &(*tr)["notes"][0] : nullptr;
    CHECK_TRUE("FR-3 shape", "one note", note != nullptr);
    if (note) {
        CHECK_EQ("FR-3 shape", "note keys count", note->size(), 5U);
        CHECK_EQ("FR-3 shape", "note pitch", note->value("pitch", -1), 60);
        CHECK_EQ("FR-3 shape", "note velocity", note->value("velocity", -1), 100);
        CHECK_EQ("FR-3 shape", "note channel", note->value("channel", -1), 0);
        CHECK_EQ("FR-3 shape", "note startTick", note->value("startTick", -1), 0);
        CHECK_EQ("FR-3 shape", "note durationTicks", note->value("durationTicks", -1), 960);
    }
    const json cc = findControl(tr, "control_change", 960, 0);
    if (!cc.is_null()) {
        CHECK_EQ("FR-3 shape", "control_change keys count", cc.size(), 5U);
        CHECK_EQ("FR-3 shape", "control_change has no program key", cc.contains("program"), false);
    } else {
        CHECK_TRUE("FR-3 shape", "control_change present", false);
    }
    const json prog = findControl(tr, "program_change", 0, 0);
    if (!prog.is_null()) {
        CHECK_EQ("FR-3 shape", "program_change keys count", prog.size(), 4U);
        CHECK_EQ("FR-3 shape", "program_change has no number key", prog.contains("number"), false);
    } else {
        CHECK_TRUE("FR-3 shape", "program_change present", false);
    }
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
    CHECK_EQ("FR-2 tracks", "meta-only track creates no Track", project["tracks"].size(), 0);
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
                 reloaded["tracks"].size(), 2);
        CHECK_EQ("FR-4 export", "exported ppq 960", reloaded.value("ppq", -1), 960);
    } else {
        CHECK_TRUE("FR-4 export", "exported MIDI parses via midi2json", false);
    }
}

void testRoundTripJsonMidiJson() {
    const std::string original =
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
        "        { \"pitch\": 60, \"velocity\": 100, \"channel\": 0, \"startTick\": 0, \"durationTicks\": 960 },\n"
        "        { \"pitch\": 62, \"velocity\": 90, \"channel\": 1, \"startTick\": 960, \"durationTicks\": 480 },\n"
        "        { \"pitch\": 64, \"velocity\": 80, \"channel\": 2, \"startTick\": 960, \"durationTicks\": 0 }\n"
        "      ],\n"
        "      \"controlEvents\": [\n"
        "        { \"tick\": 0, \"type\": \"program_change\", \"channel\": 2, \"program\": 5 },\n"
        "        { \"tick\": 480, \"type\": \"control_change\", \"channel\": 2, \"number\": 7, \"value\": 100 },\n"
        "        { \"tick\": 720, \"type\": \"pitch_bend\", \"channel\": 2, \"value\": 8192 },\n"
        "        { \"tick\": 840, \"type\": \"poly_pressure\", \"channel\": 2, \"number\": 60, \"value\": 40 },\n"
        "        { \"tick\": 900, \"type\": \"channel_pressure\", \"channel\": 2, \"value\": 50 }\n"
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

    const fs::path inJson = gTmpDir / "j2m_in.json";
    const fs::path mid = gTmpDir / "j2m.mid";
    const fs::path outJson = gTmpDir / "j2m_out.json";
    fs::remove(mid);
    fs::remove(outJson);
    writeTextFile(inJson, original);

    const RunResult r1 = runCli({"json2midi", inJson.string(), mid.string()});
    CHECK_EQ("FR-4/FR-6 roundtrip", "json2midi exit", r1.exitCode, 0);
    CHECK_TRUE("FR-4/FR-6 roundtrip", "json2midi produced file", fs::exists(mid));
    if (!fs::exists(mid)) return;
    const RunResult r2 = runCli({"midi2json", mid.string(), outJson.string()});
    CHECK_EQ("FR-4/FR-6 roundtrip", "midi2json exit", r2.exitCode, 0);
    CHECK_TRUE("FR-4/FR-6 roundtrip", "midi2json produced file", fs::exists(outJson));
    if (!fs::exists(outJson)) return;

    const std::string outText = readTextFile(outJson);
    // The output must describe the same project as the input; the CLI's own
    // serialization format may reorder keys but the project content must match.
    try {
        const json inParsed = json::parse(original);
        const json outParsed = json::parse(outText);
        CHECK_EQ("FR-6 roundtrip", "JSON->MIDI->JSON project content identical", outParsed, inParsed);
    } catch (const std::exception&) {
        CHECK_TRUE("FR-6 roundtrip", "JSON->MIDI->JSON output parses as JSON", false);
    }
    CHECK_EQ("FR-6 roundtrip", "JSON->MIDI->JSON text identical to canonical input", outText, original);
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
    // Empty project is rejected by FR-3? No: tracks may be empty; only tempoMap/timeSignatures must be non-empty.
    const std::string text =
        "{\"format\":\"daw.project\",\"version\":1,\"ppq\":960,"
        "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
        "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],"
        "\"tracks\":[]}";
    const fs::path inJson = gTmpDir / "empty_in.json";
    const fs::path mid = gTmpDir / "empty.mid";
    fs::remove(mid);
    writeTextFile(inJson, text);
    const RunResult r = runCli({"json2midi", inJson.string(), mid.string()});
    CHECK_EQ("FR-4 export", "empty project json2midi exit", r.exitCode, 0);
    if (fs::exists(mid)) {
        const json back = midiToJson("empty_back", readBytesFile(mid));
        CHECK_TRUE("FR-4 export", "empty project MIDI re-imports", back.is_object());
        if (back.is_object()) {
            CHECK_EQ("FR-4 export", "empty project still has no tracks", back["tracks"].size(), 0);
            CHECK_EQ("FR-4 export", "timeline survives", back["tempoMap"][0].value("microsecondsPerQuarter", -1), 500000);
        }
    } else {
        CHECK_TRUE("FR-4 export", "empty project output exists", false);
    }
}

void testJsonValidationErrors() {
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
        {"wrong version",
         "{\"format\":\"daw.project\",\"version\":2,\"ppq\":960,"
         "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
         "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],\"tracks\":[]}"},
        {"wrong ppq",
         "{\"format\":\"daw.project\",\"version\":1,\"ppq\":480,"
         "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
         "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}],\"tracks\":[]}"},
        {"empty tempoMap",
         "{\"format\":\"daw.project\",\"version\":1,\"ppq\":960,"
         "\"tempoMap\":[],"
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
        {"empty track",
         prefix + "[{\"name\":\"T\",\"notes\":[],\"controlEvents\":[]}]}"},
        {"empty track name",
         prefix + "[{\"name\":\"\",\"notes\":[{\"pitch\":60,\"velocity\":100,\"channel\":0,"
                  "\"startTick\":0,\"durationTicks\":10}],\"controlEvents\":[]}]}"},
        {"missing tracks",
         "{\"format\":\"daw.project\",\"version\":1,\"ppq\":960,"
         "\"tempoMap\":[{\"tick\":0,\"microsecondsPerQuarter\":500000}],"
         "\"timeSignatures\":[{\"tick\":0,\"numerator\":4,\"denominator\":4}]}"},
    };

    for (const auto& c : cases) {
        const fs::path inJson = gTmpDir / "invalid.json";
        const fs::path out = gTmpDir / "invalid_out.mid";
        fs::remove(out);
        writeTextFile(inJson, c.json);
        const RunResult run = runCli({"json2midi", inJson.string(), out.string()});
        const std::string group = "FR-3 invalid JSON";
        CHECK_TRUE(group, std::string(c.name) + ": returns non-zero", run.exitCode != 0);
        CHECK_TRUE(group, std::string(c.name) + ": leaves no output file", !fs::exists(out));
        CHECK_TRUE(group, std::string(c.name) + ": prints error to stderr", !run.err.empty());
    }
}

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
    };
    for (const auto& c : cases) {
        const RunResult run = runCli(c.args);
        CHECK_TRUE("FR-5 usage", std::string(c.name) + ": non-zero exit", run.exitCode != 0);
        CHECK_TRUE("FR-5 usage", std::string(c.name) + ": error on stderr", !run.err.empty());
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
    CHECK_TRUE("FR-5 CLI", "midi2json prints counts to stdout",
               run.out.find("tracks=2") != std::string::npos &&
                   run.out.find("notes=4") != std::string::npos &&
                   run.out.find("controlEvents=8") != std::string::npos);
    // stderr may carry parse/import warnings (e.g. dropped lyric/copyright meta); exit stays 0.

    // json2midi prints counts too.
    const fs::path outMid = gTmpDir / "counts.mid.out";
    fs::remove(outMid);
    const RunResult run2 = runCli({"json2midi", outJson.string(), outMid.string()});
    CHECK_EQ("FR-5 CLI", "json2midi exit 0", run2.exitCode, 0);
    CHECK_TRUE("FR-5 CLI", "json2midi prints counts to stdout", !run2.out.empty());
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
    testJsonValidationErrors();
    testUsageErrors();
    testSuccessfulCliReportsCounts();

    std::cout << "\nchecks=" << gChecks << " failures=" << gFailures << "\n";
    return gFailures == 0 ? 0 : 1;
}
