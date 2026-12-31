#include "test_framework.hpp"

#include "daw/core/commands.hpp"
#include "daw/core/document.hpp"
#include "daw/core/editor.hpp"
#include "daw/io/autosave.hpp"
#include "daw/io/project_json.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace daw::core;
using namespace daw::io;
using namespace daw::test;

namespace {

// Small valid project: one track, one clip, one note. serialize() accepts it as-is.
Project makeProject() {
    Project project;
    project.nextId = 4;
    project.tempoMap = {TempoEvent{0, 500000}};
    project.timeSignatures = {TimeSignatureEvent{0, 4, 4}};
    Track track;
    track.id = "t1";
    track.name = "Piano";
    track.channel = 1;
    track.gain = 0.5;
    Clip clip;
    clip.id = "c2";
    clip.startTick = 0;
    clip.lengthTicks = 960;
    clip.notes = {Note{"n3", 60, 100, 0, 0, 960}};
    track.clips = {clip};
    project.tracks = {track};
    return project;
}

std::filesystem::path freshDirectory(const std::string& name) {
    const auto dir = std::filesystem::temp_directory_path() / name;
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
    std::filesystem::create_directories(dir);
    return dir;
}

void writeText(const std::filesystem::path& path, const std::string& text) {
    std::ofstream output(path, std::ios::binary);
    output << text;
}

std::string readBytes(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(input)),
                       std::istreambuf_iterator<char>());
}

std::vector<std::string> directoryEntries(const std::filesystem::path& dir) {
    std::vector<std::string> names;
    for (const auto& entry : std::filesystem::directory_iterator(dir)) {
        names.push_back(entry.path().filename().string());
    }
    return names;
}

template <typename Fn>
std::string autoSaveError(Fn&& fn) {
    try {
        fn();
    } catch (const AutoSaveError& error) {
        return error.what();
    }
    return "<no error>";
}

template <typename Fn>
std::string projectJsonError(Fn&& fn) {
    try {
        fn();
    } catch (const ProjectJsonError& error) {
        return error.what();
    }
    return "<no error>";
}

// Slot string escaping as written by the slot writer.
std::string escapeForSlot(std::string_view value) {
    std::string out;
    out.push_back('"');
    for (const char ch : value) {
        const unsigned char byte = static_cast<unsigned char>(ch);
        switch (ch) {
            case '"':
                out += "\\\"";
                break;
            case '\\':
                out += "\\\\";
                break;
            case '\b':
                out += "\\b";
                break;
            case '\f':
                out += "\\f";
                break;
            case '\n':
                out += "\\n";
                break;
            case '\r':
                out += "\\r";
                break;
            case '\t':
                out += "\\t";
                break;
            default:
                if (byte < 0x20) {
                    static const char* kHex = "0123456789abcdef";
                    out += "\\u00";
                    out.push_back(kHex[(byte >> 4) & 0xF]);
                    out.push_back(kHex[byte & 0xF]);
                } else {
                    out.push_back(ch);
                }
                break;
        }
    }
    out.push_back('"');
    return out;
}

// Hand-written slot with the given raw JSON fragments for each top-level key.
std::string slotWith(
    const std::string& format = "\"daw.autosave\"",
    const std::string& version = "1",
    const std::string& generation = "1",
    const std::string& savedAt = "1798761600",
    const std::string& project = "\"x\"") {
    return "{\"format\":" + format + ",\"version\":" + version + ",\"generation\":" + generation +
           ",\"savedAtEpochSeconds\":" + savedAt + ",\"project\":" + project + "}";
}

// Read error for a hand-written slot text placed in the given slot file.
std::string readSlotTextError(const std::filesystem::path& dir, const std::string& text) {
    const auto slot = dir / "slot.autosave";
    writeText(slot, text);
    return autoSaveError([&] { (void)AutoSave::read(slot); });
}

// Parser message from ProjectJson::read, with the "Project JSON: " prefix swapped for
// "AutoSave: ".
std::string expectedInvalidJson(const std::string& text) {
    const std::string projectMessage = projectJsonError([&] { (void)ProjectJson::read(text); });
    return "AutoSave: " + projectMessage.substr(std::string("Project JSON: ").size());
}

}  // namespace

TEST_CASE(autosaveWriteReadRoundTrip) {
    const auto dir = freshDirectory("daw_autosave_roundtrip");
    const auto slot = dir / "project.autosave";
    const Project project = makeProject();

    const auto before = std::chrono::floor<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    const AutoSaveInfo info = AutoSave::write(slot, project);
    const auto after = std::chrono::floor<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();

    CHECK(AutoSave::kVersion == 1);
    CHECK(info.generation == 1U);
    CHECK(info.savedAtEpochSeconds >= 0);
    CHECK(info.savedAtEpochSeconds >= before - 2);
    CHECK(info.savedAtEpochSeconds <= after + 2);

    const AutoSaveLoad loaded = AutoSave::read(slot);
    CHECK(loaded.project == project);
    CHECK(loaded.info == info);
    CHECK((AutoSaveInfo{1, 0} != AutoSaveInfo{2, 0}));
    CHECK(AutoSaveInfo{} == (AutoSaveInfo{0, 0}));
    CHECK(AutoSave::exists(slot));
}

TEST_CASE(autosaveErrorsDeriveFromRuntimeError) {
    const auto dir = freshDirectory("daw_autosave_error_type");
    bool caught = false;
    try {
        (void)AutoSave::read(dir / "missing.autosave");
    } catch (const std::runtime_error& error) {
        caught = true;
        CHECK(std::string(error.what()) ==
              "AutoSave: cannot open file: " + (dir / "missing.autosave").string());
    }
    CHECK(caught);

    // Missing slot keeps the cannot-open message (same as a directory or unreadable path).
    const auto missing = dir / "missing.autosave";
    CHECK(!AutoSave::exists(missing));
    CHECK(autoSaveError([&] { (void)AutoSave::read(missing); }) ==
          "AutoSave: cannot open file: " + missing.string());
}

TEST_CASE(autosaveConsecutiveWritesIncrementGeneration) {
    const auto dir = freshDirectory("daw_autosave_generations");
    const auto slot = dir / "project.autosave";

    Project first = makeProject();
    CHECK(AutoSave::write(slot, first).generation == 1U);

    Project second = first;
    second.tracks[0].name = "Second";
    CHECK(AutoSave::write(slot, second).generation == 2U);
    CHECK(AutoSave::read(slot).project == second);

    Project third = second;
    third.tracks[0].clips[0].notes[0].velocity = 77;
    const AutoSaveInfo info = AutoSave::write(slot, third);
    CHECK(info.generation == 3U);
    const AutoSaveLoad loaded = AutoSave::read(slot);
    CHECK(loaded.info.generation == 3U);
    CHECK(loaded.info.savedAtEpochSeconds == info.savedAtEpochSeconds);
    CHECK(loaded.project == third);
}

TEST_CASE(autosaveSlotTextHasFixedKeyOrderAndProjectField) {
    const auto dir = freshDirectory("daw_autosave_text");
    const auto slot = dir / "project.autosave";
    // Non-ASCII and escaped characters check the slot keeps the project text byte-identical.
    Project project = makeProject();
    project.tracks[0].name = "Piano \"Q\" \\ 鸟";
    const std::string projectText = ProjectJson::serialize(project);

    const AutoSaveInfo info = AutoSave::write(slot, project);
    const std::string text = readBytes(slot);

    const std::string expected =
        "{\n"
        "  \"format\": \"daw.autosave\",\n"
        "  \"version\": 1,\n"
        "  \"generation\": " + std::to_string(info.generation) + ",\n"
        "  \"savedAtEpochSeconds\": " + std::to_string(info.savedAtEpochSeconds) + ",\n"
        "  \"project\": " + escapeForSlot(projectText) + "\n"
        "}\n";
    CHECK(text == expected);

    // Top-level key order (docs/data-models.md 18.3).
    const auto posOf = [&text](const std::string& needle) { return text.find(needle); };
    const std::size_t pFormat = posOf("\"format\"");
    const std::size_t pVersion = posOf("\"version\"");
    const std::size_t pGeneration = posOf("\"generation\"");
    const std::size_t pSavedAt = posOf("\"savedAtEpochSeconds\"");
    const std::size_t pProject = posOf("\"project\"");
    CHECK(pFormat != std::string::npos);
    CHECK(pFormat < pVersion);
    CHECK(pVersion < pGeneration);
    CHECK(pGeneration < pSavedAt);
    CHECK(pSavedAt < pProject);
    // The project field is the serialize() text followed by the closing newline.
    CHECK(text.find("  \"project\": " + escapeForSlot(projectText) + "\n") != std::string::npos);
    CHECK(projectText.back() == '\n');
    // Round trip restores the non-ASCII and escaped name exactly.
    const AutoSaveLoad loaded = AutoSave::read(slot);
    CHECK(loaded.project.tracks[0].name == project.tracks[0].name);
    CHECK(ProjectJson::serialize(loaded.project) == projectText);
}

TEST_CASE(autosaveReadAcceptsCompactAndUnknownKeys) {
    const auto dir = freshDirectory("daw_autosave_compact");
    const auto slot = dir / "slot.autosave";
    const std::string projectText = ProjectJson::serialize(makeProject());
    // Reading does not depend on whitespace or key order; unknown extra keys are ignored.
    const std::string text =
        "{ \"project\" : " + escapeForSlot(projectText) + " , \"extra\": [1, 2], "
        "\"savedAtEpochSeconds\": 0, \"generation\": 18446744073709551615, "
        "\"version\": 1, \"format\": \"daw.autosave\", \"other\": null }";
    writeText(slot, text);
    const AutoSaveLoad loaded = AutoSave::read(slot);
    CHECK(loaded.info.generation == std::numeric_limits<std::uint64_t>::max());
    CHECK(loaded.info.savedAtEpochSeconds == 0);
    CHECK(loaded.project == makeProject());
}

TEST_CASE(autosaveReadRejectsInvalidJsonAndNul) {
    const auto dir = freshDirectory("daw_autosave_bad_json");

    // Not JSON: same parser message as ProjectJson::read, with the AutoSave prefix.
    const std::string bad = readSlotTextError(dir, "not json");
    CHECK(bad == expectedInvalidJson("not json"));
    CHECK(bad == "AutoSave: invalid JSON: [json.exception.parse_error.101] parse error at line 1, "
                 "column 2: syntax error while parsing value - invalid literal; last read: 'no'");
    CHECK(readSlotTextError(dir, "").rfind("AutoSave: invalid JSON: ", 0) == 0);
    CHECK(readSlotTextError(dir, "").rfind("AutoSave: invalid JSON: raw NUL", 0) != 0);
    CHECK(readSlotTextError(dir, "{\"format\":\"daw.autosave\",}").rfind("AutoSave: invalid JSON: ", 0) == 0);
    CHECK(readSlotTextError(dir, "{").rfind("AutoSave: invalid JSON: ", 0) == 0);

    // Raw NUL bytes are rejected before parsing (docs/data-models.md 17.6).
    std::string trailingNul = slotWith();
    trailingNul.push_back('\0');
    CHECK(readSlotTextError(dir, trailingNul) == "AutoSave: invalid JSON: raw NUL byte in input");
    std::string embeddedNul = slotWith();
    embeddedNul.insert(5, 1, '\0');
    CHECK(readSlotTextError(dir, embeddedNul) == "AutoSave: invalid JSON: raw NUL byte in input");

    // A slot whose embedded project contains an escaped U+0000 (six ASCII chars) in a track name round-trips;
    // the slot file itself holds no raw 0x00 byte.
    Project nulName = makeProject();
    nulName.tracks[0].name = std::string("Pia\0no", 6);
    const auto slot = dir / "escape.autosave";
    AutoSave::write(slot, nulName);
    const std::string slotText = readBytes(slot);
    CHECK(slotText.find("\\u0000") != std::string::npos);
    CHECK(slotText.find('\0') == std::string::npos);
    CHECK(AutoSave::read(slot).project.tracks[0].name == std::string("Pia\0no", 6));
}

TEST_CASE(autosaveReadRejectsNonObjectRoot) {
    const auto dir = freshDirectory("daw_autosave_root");
    for (const std::string& text : {std::string("[]"), std::string("\"x\""), std::string("1"),
                                    std::string("null"), std::string("true")}) {
        CHECK(readSlotTextError(dir, text) == "AutoSave: root must be an object");
    }
}

TEST_CASE(autosaveReadRequiresKeysInFixedOrder) {
    const auto dir = freshDirectory("daw_autosave_missing");

    CHECK(readSlotTextError(dir, "{}") == "AutoSave: format is required at /format");
    CHECK(readSlotTextError(dir, "{\"version\":1,\"generation\":1,\"savedAtEpochSeconds\":0,\"project\":\"x\"}") ==
          "AutoSave: format is required at /format");
    CHECK(readSlotTextError(dir, "{\"format\":\"daw.autosave\",\"generation\":1,\"savedAtEpochSeconds\":0,\"project\":\"x\"}") ==
          "AutoSave: version is required at /version");
    CHECK(readSlotTextError(dir, "{\"format\":\"daw.autosave\",\"version\":1,\"savedAtEpochSeconds\":0,\"project\":\"x\"}") ==
          "AutoSave: generation is required at /generation");
    CHECK(readSlotTextError(dir, "{\"format\":\"daw.autosave\",\"version\":1,\"generation\":1,\"project\":\"x\"}") ==
          "AutoSave: savedAtEpochSeconds is required at /savedAtEpochSeconds");
    CHECK(readSlotTextError(dir, "{\"format\":\"daw.autosave\",\"version\":1,\"generation\":1,\"savedAtEpochSeconds\":0}") ==
          "AutoSave: project is required at /project");

    // Missing middle keys: the earliest key in the fixed order decides the message.
    CHECK(readSlotTextError(dir, "{\"format\":\"daw.autosave\",\"project\":\"x\"}") ==
          "AutoSave: version is required at /version");
    CHECK(readSlotTextError(dir, "{\"format\":\"daw.autosave\",\"version\":1,\"project\":\"x\"}") ==
          "AutoSave: generation is required at /generation");
    CHECK(readSlotTextError(dir, "{\"generation\":1,\"savedAtEpochSeconds\":0,\"project\":\"x\"}") ==
          "AutoSave: format is required at /format");
    CHECK(readSlotTextError(dir, "{\"savedAtEpochSeconds\":0}") ==
          "AutoSave: format is required at /format");

    // A bad earlier value also wins over a missing later key.
    CHECK(readSlotTextError(dir, "{\"format\":\"other\"}") == "AutoSave: unsupported format");
    CHECK(readSlotTextError(dir, "{\"format\":\"daw.autosave\",\"version\":2}") ==
          "AutoSave: unsupported version 2");
    CHECK(readSlotTextError(dir, "{\"format\":\"daw.autosave\",\"version\":1,\"generation\":0}") ==
          "AutoSave: generation must be at least 1 at /generation");
}

TEST_CASE(autosaveReadValidatesFormat) {
    const auto dir = freshDirectory("daw_autosave_format");
    CHECK(readSlotTextError(dir, slotWith("\"other\"")) == "AutoSave: unsupported format");
    CHECK(readSlotTextError(dir, slotWith("\"\"")) == "AutoSave: unsupported format");
    CHECK(readSlotTextError(dir, slotWith("\"DAW.AUTOSAVE\"")) == "AutoSave: unsupported format");
    for (const std::string& value : {std::string("1"), std::string("null"), std::string("true"),
                                     std::string("false"), std::string("[]"), std::string("{}"),
                                     std::string("1.5")}) {
        CHECK(readSlotTextError(dir, slotWith(value)) == "AutoSave: format must be a string at /format");
    }
}

TEST_CASE(autosaveReadValidatesVersion) {
    const auto dir = freshDirectory("daw_autosave_version");
    CHECK(readSlotTextError(dir, slotWith("\"daw.autosave\"", "2")) == "AutoSave: unsupported version 2");
    CHECK(readSlotTextError(dir, slotWith("\"daw.autosave\"", "0")) == "AutoSave: unsupported version 0");
    CHECK(readSlotTextError(dir, slotWith("\"daw.autosave\"", "-1")) == "AutoSave: unsupported version -1");
    CHECK(readSlotTextError(dir, slotWith("\"daw.autosave\"", "1.5")) ==
          "AutoSave: version must be an integer at /version");
    CHECK(readSlotTextError(dir, slotWith("\"daw.autosave\"", "1.0")) ==
          "AutoSave: version must be an integer at /version");
    for (const std::string& value : {std::string("\"1\""), std::string("null"), std::string("true"),
                                     std::string("false"), std::string("[]"), std::string("{}")}) {
        CHECK(readSlotTextError(dir, slotWith("\"daw.autosave\"", value)) ==
              "AutoSave: version must be an integer at /version");
    }
    // Large in-range integers report the value in the unsupported-version message.
    CHECK(readSlotTextError(dir, slotWith("\"daw.autosave\"", "9223372036854775807")) ==
          "AutoSave: unsupported version 9223372036854775807");
    CHECK(readSlotTextError(dir, slotWith("\"daw.autosave\"", "18446744073709551615")) ==
          "AutoSave: unsupported version 18446744073709551615");
}

TEST_CASE(autosaveReadValidatesGeneration) {
    const auto dir = freshDirectory("daw_autosave_generation");
    const std::string projectField = escapeForSlot(ProjectJson::serialize(makeProject()));

    CHECK(readSlotTextError(dir, slotWith("\"daw.autosave\"", "1", "0", "0", projectField)) ==
          "AutoSave: generation must be at least 1 at /generation");
    CHECK(readSlotTextError(dir, slotWith("\"daw.autosave\"", "1", "-1", "0", projectField)) ==
          "AutoSave: generation must be at least 1 at /generation");
    CHECK(readSlotTextError(dir, slotWith("\"daw.autosave\"", "1", "-9223372036854775807", "0", projectField)) ==
          "AutoSave: generation must be at least 1 at /generation");
    CHECK(readSlotTextError(dir, slotWith("\"daw.autosave\"", "1", "1.5", "0", projectField)) ==
          "AutoSave: generation must be an integer at /generation");
    CHECK(readSlotTextError(dir, slotWith("\"daw.autosave\"", "1", "1.0", "0", projectField)) ==
          "AutoSave: generation must be an integer at /generation");
    // Above UINT64_MAX the parser stores a double, which is not an integer.
    CHECK(readSlotTextError(dir, slotWith("\"daw.autosave\"", "1", "18446744073709551616", "0", projectField)) ==
          "AutoSave: generation must be an integer at /generation");
    for (const std::string& value : {std::string("\"1\""), std::string("null"), std::string("true"),
                                     std::string("[]"), std::string("{}")}) {
        CHECK(readSlotTextError(dir, slotWith("\"daw.autosave\"", "1", value, "0", projectField)) ==
              "AutoSave: generation must be an integer at /generation");
    }

    // Accepted boundaries: 1, INT64_MAX and UINT64_MAX.
    const auto slot = dir / "ok.autosave";
    writeText(slot, slotWith("\"daw.autosave\"", "1", "1", "0", projectField));
    CHECK(AutoSave::read(slot).info.generation == 1U);
    writeText(slot, slotWith("\"daw.autosave\"", "1", "9223372036854775807", "0", projectField));
    CHECK(AutoSave::read(slot).info.generation == 9223372036854775807ULL);
    writeText(slot, slotWith("\"daw.autosave\"", "1", "18446744073709551615", "0", projectField));
    CHECK(AutoSave::read(slot).info.generation == std::numeric_limits<std::uint64_t>::max());
}

TEST_CASE(autosaveReadValidatesSavedAtEpochSeconds) {
    const auto dir = freshDirectory("daw_autosave_savedat");
    const std::string projectField = escapeForSlot(ProjectJson::serialize(makeProject()));

    CHECK(readSlotTextError(dir, slotWith("\"daw.autosave\"", "1", "1", "-1", projectField)) ==
          "AutoSave: savedAtEpochSeconds must not be negative at /savedAtEpochSeconds");
    CHECK(readSlotTextError(dir, slotWith("\"daw.autosave\"", "1", "1", "-9223372036854775807", projectField)) ==
          "AutoSave: savedAtEpochSeconds must not be negative at /savedAtEpochSeconds");
    // Above INT64_MAX the parser stores uint64; above UINT64_MAX it stores a double.
    CHECK(readSlotTextError(dir, slotWith("\"daw.autosave\"", "1", "1", "9223372036854775808", projectField)) ==
          "AutoSave: savedAtEpochSeconds is out of range at /savedAtEpochSeconds");
    CHECK(readSlotTextError(dir, slotWith("\"daw.autosave\"", "1", "1", "18446744073709551615", projectField)) ==
          "AutoSave: savedAtEpochSeconds is out of range at /savedAtEpochSeconds");
    CHECK(readSlotTextError(dir, slotWith("\"daw.autosave\"", "1", "1", "18446744073709551616", projectField)) ==
          "AutoSave: savedAtEpochSeconds must be an integer at /savedAtEpochSeconds");
    CHECK(readSlotTextError(dir, slotWith("\"daw.autosave\"", "1", "1", "1.5", projectField)) ==
          "AutoSave: savedAtEpochSeconds must be an integer at /savedAtEpochSeconds");
    CHECK(readSlotTextError(dir, slotWith("\"daw.autosave\"", "1", "1", "0.0", projectField)) ==
          "AutoSave: savedAtEpochSeconds must be an integer at /savedAtEpochSeconds");
    for (const std::string& value : {std::string("\"0\""), std::string("null"), std::string("true"),
                                     std::string("[]"), std::string("{}")}) {
        CHECK(readSlotTextError(dir, slotWith("\"daw.autosave\"", "1", "1", value, projectField)) ==
              "AutoSave: savedAtEpochSeconds must be an integer at /savedAtEpochSeconds");
    }

    // Accepted boundaries: 0 and INT64_MAX.
    const auto slot = dir / "ok.autosave";
    writeText(slot, slotWith("\"daw.autosave\"", "1", "1", "0", projectField));
    CHECK(AutoSave::read(slot).info.savedAtEpochSeconds == 0);
    writeText(slot, slotWith("\"daw.autosave\"", "1", "1", "9223372036854775807", projectField));
    CHECK(AutoSave::read(slot).info.savedAtEpochSeconds == std::numeric_limits<std::int64_t>::max());

    // Field order: a bad generation wins over a bad savedAtEpochSeconds.
    CHECK(readSlotTextError(dir, slotWith("\"daw.autosave\"", "1", "0", "-1", projectField)) ==
          "AutoSave: generation must be at least 1 at /generation");
    // A bad savedAtEpochSeconds wins over a non-string project.
    CHECK(readSlotTextError(dir, slotWith("\"daw.autosave\"", "1", "1", "-1", "123")) ==
          "AutoSave: savedAtEpochSeconds must not be negative at /savedAtEpochSeconds");
}

TEST_CASE(autosaveReadValidatesProject) {
    const auto dir = freshDirectory("daw_autosave_project");
    for (const std::string& value : {std::string("1"), std::string("null"), std::string("true"),
                                     std::string("[]"), std::string("{}"), std::string("1.5")}) {
        CHECK(readSlotTextError(dir, slotWith("\"daw.autosave\"", "1", "1", "0", value)) ==
              "AutoSave: project must be a string at /project");
    }

    // Invalid embedded project text keeps the full ProjectJsonError text (with its prefix).
    const std::string badJson = "not json";
    const std::string expectedBadJson =
        "AutoSave: invalid project: " + projectJsonError([&] { (void)ProjectJson::read(badJson); });
    CHECK(readSlotTextError(dir, slotWith("\"daw.autosave\"", "1", "1", "0", escapeForSlot(badJson))) ==
          expectedBadJson);

    CHECK(readSlotTextError(dir, slotWith("\"daw.autosave\"", "1", "1", "0", escapeForSlot("[]"))) ==
          "AutoSave: invalid project: Project JSON: root must be an object");
    CHECK(readSlotTextError(dir, slotWith("\"daw.autosave\"", "1", "1", "0", escapeForSlot(""))) ==
          "AutoSave: invalid project: Project JSON: invalid JSON: [json.exception.parse_error.101] "
          "parse error at line 1, column 1: syntax error while parsing value - unexpected end of input; "
          "expected '[', '{', or a literal");

    // A structurally valid project that fails validation: pan out of range.
    const std::string validText = ProjectJson::serialize(makeProject());
    const std::string panField = "\"pan\": 0.0";
    const auto panPos = validText.find(panField);
    CHECK(panPos != std::string::npos);
    std::string invalidText = validText;
    invalidText.replace(panPos, panField.size(), "\"pan\": 2.0");
    const std::string expectedInvalid =
        "AutoSave: invalid project: " + projectJsonError([&] { (void)ProjectJson::read(invalidText); });
    CHECK(expectedInvalid ==
          "AutoSave: invalid project: Project JSON: track pan out of range at /tracks/0/pan");
    CHECK(projectJsonError([&] { (void)ProjectJson::read(invalidText); }) ==
          "Project JSON: track pan out of range at /tracks/0/pan");
    CHECK(readSlotTextError(dir, slotWith("\"daw.autosave\"", "1", "1", "0", escapeForSlot(invalidText))) ==
          expectedInvalid);
}

TEST_CASE(autosaveWriteOverCorruptSlotStartsAtGenerationOne) {
    const auto dir = freshDirectory("daw_autosave_overwrite_corrupt");
    const auto slot = dir / "project.autosave";
    const Project project = makeProject();

    writeText(slot, "not json");
    CHECK(AutoSave::write(slot, project).generation == 1U);
    CHECK(AutoSave::read(slot).project == project);

    writeText(slot, slotWith("\"daw.autosave\"", "2"));
    CHECK(AutoSave::write(slot, project).generation == 1U);

    writeText(slot, "{\"format\":\"daw.autosave\",\"version\":1,\"generation\":7,"
                    "\"savedAtEpochSeconds\":0,\"project\":\"not json\"}");
    CHECK(AutoSave::write(slot, project).generation == 1U);

    writeText(slot, "");
    CHECK(AutoSave::write(slot, project).generation == 1U);
    CHECK(AutoSave::read(slot).info.generation == 1U);
}

TEST_CASE(autosaveWriteOverflowAtMaxGenerationLeavesSlotUnchanged) {
    const auto dir = freshDirectory("daw_autosave_overflow");
    const auto slot = dir / "project.autosave";
    const std::string projectField = escapeForSlot(ProjectJson::serialize(makeProject()));
    const std::string maxSlot = slotWith("\"daw.autosave\"", "1", "18446744073709551615", "42", projectField);
    writeText(slot, maxSlot);

    const Project project = makeProject();
    CHECK(autoSaveError([&] { (void)AutoSave::write(slot, project); }) ==
          "AutoSave: generation overflow");
    CHECK(readBytes(slot) == maxSlot);
    CHECK(AutoSave::read(slot).info.generation == std::numeric_limits<std::uint64_t>::max());
    CHECK(directoryEntries(dir).size() == 1U);
}

TEST_CASE(autosaveDirectorySlot) {
    const auto dir = freshDirectory("daw_autosave_directory");
    const auto slotDir = dir / "slot.autosave";
    std::filesystem::create_directories(slotDir);
    const Project project = makeProject();

    // Reading a directory reports the cannot-open message.
    CHECK(autoSaveError([&] { (void)AutoSave::read(slotDir); }) ==
          "AutoSave: cannot open file: " + slotDir.string());

    // Writing a directory fails before any temp file is created and keeps the directory.
    CHECK(autoSaveError([&] { (void)AutoSave::write(slotDir, project); }) ==
          "AutoSave: output path is a directory: " + slotDir.string());
    CHECK(std::filesystem::is_directory(slotDir));
    CHECK(std::filesystem::is_empty(slotDir));
    CHECK(!std::filesystem::exists(std::filesystem::path(slotDir.string() + ".1.tmp")));
    CHECK(directoryEntries(dir).size() == 1U);

    // An occupied directory target also stays untouched.
    writeText(slotDir / "keep.txt", "keep");
    CHECK(autoSaveError([&] { (void)AutoSave::write(slotDir, project); }) ==
          "AutoSave: output path is a directory: " + slotDir.string());
    CHECK(std::filesystem::is_directory(slotDir));
    CHECK(readBytes(slotDir / "keep.txt") == "keep");
    CHECK(directoryEntries(dir).size() == 1U);
}

TEST_CASE(autosaveAtomicWriteKeepsUserTmpFilesAndLeavesNoTemp) {
    const auto root = freshDirectory("daw_autosave_atomic");
    const auto dir = root / "success";
    std::filesystem::create_directories(dir);
    const auto slot = dir / "project.autosave";
    const Project project = makeProject();

    // Pre-existing <slot>.tmp and <slot>.1.tmp keep their content; the writer takes .2.tmp.
    writeText(std::filesystem::path(slot.string() + ".tmp"), "keep me");
    writeText(std::filesystem::path(slot.string() + ".1.tmp"), "keep me 1");
    const AutoSaveInfo info = AutoSave::write(slot, project);
    CHECK(info.generation == 1U);
    CHECK(readBytes(std::filesystem::path(slot.string() + ".tmp")) == "keep me");
    CHECK(readBytes(std::filesystem::path(slot.string() + ".1.tmp")) == "keep me 1");
    CHECK(!std::filesystem::exists(std::filesystem::path(slot.string() + ".2.tmp")));
    CHECK(directoryEntries(dir).size() == 3U);
    CHECK(AutoSave::read(slot).project == project);

    // A second write replaces the slot (generation 2) and still leaves no numbered temp.
    const AutoSaveInfo second = AutoSave::write(slot, project);
    CHECK(second.generation == 2U);
    CHECK(readBytes(std::filesystem::path(slot.string() + ".tmp")) == "keep me");
    CHECK(readBytes(std::filesystem::path(slot.string() + ".1.tmp")) == "keep me 1");
    CHECK(directoryEntries(dir).size() == 3U);

    // Missing parent directory: 32 exclusive opens fail; the message names the .32.tmp path.
    const auto missingParent = root / "missing_parent";
    const auto missingSlot = missingParent / "project.autosave";
    CHECK(autoSaveError([&] { (void)AutoSave::write(missingSlot, project); }) ==
          "AutoSave: cannot open output file: " + missingSlot.string() + ".32.tmp");
    CHECK(!std::filesystem::exists(missingParent));

    // All 32 temp names taken: the message names the last attempted path and nothing changes.
    const auto fullDir = root / "full";
    std::filesystem::create_directories(fullDir);
    const auto fullSlot = fullDir / "project.autosave";
    for (int n = 1; n <= 32; ++n) {
        writeText(std::filesystem::path(fullSlot.string() + "." + std::to_string(n) + ".tmp"), "taken");
    }
    CHECK(autoSaveError([&] { (void)AutoSave::write(fullSlot, project); }) ==
          "AutoSave: cannot open output file: " + fullSlot.string() + ".32.tmp");
    CHECK(!std::filesystem::exists(fullSlot));
    CHECK(directoryEntries(fullDir).size() == 32U);
}

TEST_CASE(autosaveWriteInvalidProjectLeavesSlotUntouched) {
    const auto dir = freshDirectory("daw_autosave_invalid_project");
    const auto slot = dir / "project.autosave";
    Project invalid = makeProject();
    invalid.tracks[0].pan = 2.0;

    // Existing valid slot stays byte-identical; invalid write throws ProjectJsonError.
    const AutoSaveInfo info = AutoSave::write(slot, makeProject());
    CHECK(info.generation == 1U);
    const std::string before = readBytes(slot);
    const std::string message = projectJsonError([&] { (void)AutoSave::write(slot, invalid); });
    CHECK(message.rfind("Project JSON: ", 0) == 0);
    CHECK(message.find("pan") != std::string::npos);
    CHECK(readBytes(slot) == before);
    CHECK(AutoSave::read(slot).info.generation == 1U);
    CHECK(directoryEntries(dir).size() == 1U);

    // Missing slot is not created.
    const auto missingSlot = dir / "missing.autosave";
    CHECK(projectJsonError([&] { (void)AutoSave::write(missingSlot, invalid); }).rfind("Project JSON: ", 0) == 0);
    CHECK(!std::filesystem::exists(missingSlot));
    CHECK(directoryEntries(dir).size() == 1U);
}

TEST_CASE(autosaveExistsAndRemove) {
    const auto dir = freshDirectory("daw_autosave_remove");
    const auto slot = dir / "project.autosave";
    CHECK(!AutoSave::exists(slot));

    // Remove on a missing slot is a no-op.
    AutoSave::remove(slot);
    CHECK(!AutoSave::exists(slot));

    AutoSave::write(slot, makeProject());
    CHECK(AutoSave::exists(slot));
    AutoSave::remove(slot);
    CHECK(!AutoSave::exists(slot));
    CHECK(!std::filesystem::exists(slot));
    // Idempotent: a second remove does not throw.
    AutoSave::remove(slot);
    CHECK(!AutoSave::exists(slot));

    // remove(dir) keeps the directory and does not throw.
    const auto slotDir = dir / "dir.autosave";
    std::filesystem::create_directories(slotDir);
    writeText(slotDir / "keep.txt", "keep");
    CHECK(AutoSave::exists(slotDir));
    AutoSave::remove(slotDir);
    CHECK(std::filesystem::is_directory(slotDir));
    CHECK(readBytes(slotDir / "keep.txt") == "keep");
    CHECK(directoryEntries(dir).size() == 1U);
}

TEST_CASE(autosaveRemoveFollowsSymlinks) {
    // Symlink creation needs a privilege on Windows; skip the assertions when unavailable.
    const auto dir = freshDirectory("daw_autosave_symlink");
    const auto target = dir / "target.autosave";
    const auto link = dir / "link.autosave";
    writeText(target, "target data");
    std::error_code ec;
    std::filesystem::create_symlink(target, link, ec);
    if (ec) return;

    // A symlink to a regular file is a regular file for is_regular_file: remove deletes the
    // link itself and leaves the target alone.
    CHECK(AutoSave::exists(link));
    AutoSave::remove(link);
    CHECK(!AutoSave::exists(link));
    CHECK(!std::filesystem::is_symlink(link));
    CHECK(std::filesystem::is_regular_file(target));
    CHECK(readBytes(target) == "target data");

    // A dangling symlink is not a regular file: it stays, and remove does not throw.
    std::filesystem::create_symlink(dir / "missing.autosave", link, ec);
    CHECK(!ec);
    CHECK(std::filesystem::is_symlink(link));
    AutoSave::remove(link);
    CHECK(std::filesystem::is_symlink(link));
    CHECK(!AutoSave::exists(link));

    // A symlink to a directory is not a regular file: the link and directory both stay.
    const auto linkDir = dir / "linkdir.autosave";
    const auto realDir = dir / "realdir";
    std::filesystem::create_directories(realDir);
    std::filesystem::create_symlink(realDir, linkDir, ec);
    if (!ec) {
        AutoSave::remove(linkDir);
        CHECK(std::filesystem::is_symlink(linkDir));
        CHECK(std::filesystem::is_directory(realDir));
    }
}

TEST_CASE(autosaveWriteToDirectoryKeepsPreExistingTempFiles) {
    // A directory target is detected before any temp file is created: pre-existing temp
    // files stay untouched and the directory keeps its contents (docs/data-models.md 17.1).
    const auto dir = freshDirectory("daw_autosave_replace_dir");
    const auto slotDir = dir / "slot.autosave";
    std::filesystem::create_directories(slotDir);
    const std::string templatePath = slotDir.string() + ".3.tmp";
    // Pre-existing temp file with the name the call would pick stays untouched by the check:
    // directory is detected before any temp file is created.
    writeText(templatePath, "keep");
    CHECK(autoSaveError([&] { (void)AutoSave::write(slotDir, makeProject()); }) ==
          "AutoSave: output path is a directory: " + slotDir.string());
    CHECK(std::filesystem::is_directory(slotDir));
    CHECK(readBytes(templatePath) == "keep");
    CHECK(directoryEntries(dir).size() == 2U);
}

TEST_CASE(autosaveWriteToNonAsciiPath) {
    const auto dir = freshDirectory("daw_autosave_non_ascii");
    const auto slot = dir / std::filesystem::path(std::u8string(u8"鸟之诗.autosave"));
    const Project project = makeProject();
    CHECK(AutoSave::write(slot, project).generation == 1U);
    CHECK(AutoSave::read(slot).project == project);
    AutoSave::remove(slot);
    CHECK(!AutoSave::exists(slot));
}

TEST_CASE(autosaveRecoveredProjectCanBeEditedAndSavedAgain) {
    const auto dir = freshDirectory("daw_autosave_recover_edit");
    const auto slot = dir / "project.autosave";
    const Project project = makeProject();
    CHECK(AutoSave::write(slot, project).generation == 1U);

    const AutoSaveLoad loaded = AutoSave::read(slot);
    CHECK(loaded.info.generation == 1U);
    Editor editor(loaded.project);
    CHECK(editor.version() == 0U);

    const std::vector<EditCommand> commands{
        SetTrackNameCommand{"t1", "Recovered"},
        AddTrackCommand{"Second"},
    };
    const CommandResult result = editor.executeBatch(commands, editor.version());
    CHECK(editor.version() == 1U);
    CHECK(result.affectedTracks == 2U);
    CHECK(editor.project().tracks.size() == 2U);
    CHECK(editor.project().tracks[0].name == "Recovered");
    CHECK(editor.project().tracks[1].name == "Second");
    CHECK(editor.project().tracks[1].id == "t4");

    const std::string text = ProjectJson::serialize(editor.project());
    CHECK(text.find("Recovered") != std::string::npos);
    const Project reread = ProjectJson::fromBytes(ProjectJson::toBytes(editor.project()));
    CHECK(reread == editor.project());

    // Saving the edited project to the same slot bumps the generation to 2.
    const AutoSaveInfo next = AutoSave::write(slot, editor.project());
    CHECK(next.generation == 2U);
    const AutoSaveLoad loadedAgain = AutoSave::read(slot);
    CHECK(loadedAgain.info.generation == 2U);
    CHECK(loadedAgain.project == editor.project());

    // Clearing the recovered slot matches the documented recovery flow.
    AutoSave::remove(slot);
    CHECK(!AutoSave::exists(slot));
}
