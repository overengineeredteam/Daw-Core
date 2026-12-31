#include "daw/io/autosave.hpp"

#include "daw/io/project_json.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace daw::io {
namespace {

using nlohmann::ordered_json;

[[noreturn]] void fail(const std::string& message) {
    throw AutoSaveError("AutoSave: " + message);
}

std::string pathToUtf8(const std::filesystem::path& path) {
    const std::u8string utf8 = path.u8string();
    return std::string(reinterpret_cast<const char*>(utf8.data()), utf8.size());
}

// Same escaping as ProjectJson's serializer so the embedded project text survives unchanged.
std::string quoteString(std::string_view value) {
    std::string out;
    out.reserve(value.size() + 2);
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

// Fixed top-level key order (docs/data-models.md 18.3) with the 2-space layout of
// daw.project text.
std::string formatSlot(const std::string& projectText, std::uint64_t generation, std::int64_t savedAtEpochSeconds) {
    std::string out;
    out += "{\n";
    out += "  \"format\": \"daw.autosave\",\n";
    out += "  \"version\": " + std::to_string(AutoSave::kVersion) + ",\n";
    out += "  \"generation\": " + std::to_string(generation) + ",\n";
    out += "  \"savedAtEpochSeconds\": " + std::to_string(savedAtEpochSeconds) + ",\n";
    out += "  \"project\": " + quoteString(projectText) + "\n";
    out += "}\n";
    return out;
}

// docs/data-models.md 17.1, implemented locally (no shared helper with ProjectJson::save).
void writeAtomically(const std::filesystem::path& path, const std::string& text) {
    std::error_code ec;
    if (std::filesystem::is_directory(path, ec)) {
        fail("output path is a directory: " + pathToUtf8(path));
    }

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
    if (file == nullptr) fail("cannot open output file: " + pathToUtf8(tempPath));

    bool wrote = std::fwrite(text.data(), 1, text.size(), file) == text.size();
    if (wrote && std::fflush(file) != 0) wrote = false;
    if (std::fclose(file) != 0) wrote = false;
    if (!wrote) {
        std::error_code ignored;
        std::filesystem::remove(tempPath, ignored);
        fail("failed to write output file: " + pathToUtf8(tempPath));
    }

    std::error_code error;
    std::filesystem::rename(tempPath, path, error);
    if (error) {
        // Remove only this call's temp file; the previous slot stays in place.
        std::error_code ignored;
        std::filesystem::remove(tempPath, ignored);
        std::error_code typeError;
        if (std::filesystem::is_directory(path, typeError)) {
            fail("output path is a directory: " + pathToUtf8(path));
        }
        fail("failed to replace output file: " + pathToUtf8(path));
    }
}

std::string readTextFile(const std::filesystem::path& path) {
    std::error_code ec;
    if (std::filesystem::is_directory(path, ec)) {
        fail("cannot open file: " + pathToUtf8(path));
    }
    std::ifstream input(path, std::ios::binary);
    if (!input) fail("cannot open file: " + pathToUtf8(path));
    return std::string(
        (std::istreambuf_iterator<char>(input)),
        std::istreambuf_iterator<char>());
}

[[noreturn]] void failField(const std::string& key, const char* expected) {
    fail(key + " must be " + expected + " at /" + key);
}

const ordered_json& requireSlotKey(const ordered_json& root, const char* key) {
    const auto it = root.find(key);
    if (it == root.end()) fail(std::string(key) + " is required at /" + key);
    return *it;
}

std::uint64_t readGeneration(const ordered_json& root) {
    const ordered_json& value = requireSlotKey(root, "generation");
    // nlohmann stores JSON integers as int64/uint64; 1.5 and integers above UINT64_MAX
    // (stored as double) fail is_number_integer().
    if (!value.is_number_integer()) failField("generation", "an integer");
    if (value.is_number_unsigned()) {
        const std::uint64_t raw = value.get<std::uint64_t>();
        if (raw < 1) fail("generation must be at least 1 at /generation");
        return raw;
    }
    const std::int64_t raw = value.get<std::int64_t>();
    if (raw < 1) fail("generation must be at least 1 at /generation");
    return static_cast<std::uint64_t>(raw);
}

std::int64_t readSavedAt(const ordered_json& root) {
    const ordered_json& value = requireSlotKey(root, "savedAtEpochSeconds");
    if (!value.is_number_integer()) failField("savedAtEpochSeconds", "an integer");
    if (value.is_number_unsigned()) {
        const std::uint64_t raw = value.get<std::uint64_t>();
        if (raw > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
            fail("savedAtEpochSeconds is out of range at /savedAtEpochSeconds");
        }
        return static_cast<std::int64_t>(raw);
    }
    const std::int64_t raw = value.get<std::int64_t>();
    if (raw < 0) fail("savedAtEpochSeconds must not be negative at /savedAtEpochSeconds");
    return raw;
}

void readFormat(const ordered_json& root) {
    const ordered_json& value = requireSlotKey(root, "format");
    if (!value.is_string()) failField("format", "a string");
    if (value.get<std::string>() != "daw.autosave") fail("unsupported format");
}

void readVersion(const ordered_json& root) {
    const ordered_json& value = requireSlotKey(root, "version");
    if (!value.is_number_integer()) failField("version", "an integer");
    if (value.is_number_unsigned()) {
        const std::uint64_t raw = value.get<std::uint64_t>();
        if (raw != static_cast<std::uint64_t>(AutoSave::kVersion)) {
            fail("unsupported version " + std::to_string(raw));
        }
        return;
    }
    const std::int64_t raw = value.get<std::int64_t>();
    if (raw != AutoSave::kVersion) fail("unsupported version " + std::to_string(raw));
}

std::string readProjectText(const ordered_json& root) {
    const ordered_json& value = requireSlotKey(root, "project");
    if (!value.is_string()) failField("project", "a string");
    return value.get<std::string>();
}

}  // namespace

AutoSaveInfo AutoSave::write(const std::filesystem::path& slotPath, const core::Project& project) {
    // Validate and serialize before touching the slot: an invalid project throws
    // ProjectJsonError and leaves any existing slot untouched.
    const std::string projectText = ProjectJson::serialize(project);

    std::uint64_t generation = 1;
    bool hasPrevious = false;
    AutoSaveLoad previous;
    try {
        previous = read(slotPath);
        hasPrevious = true;
    } catch (const AutoSaveError&) {
        // Missing, non-file, corrupt or unreadable slot is replaced with generation 1.
        hasPrevious = false;
    }
    if (hasPrevious) {
        if (previous.info.generation == std::numeric_limits<std::uint64_t>::max()) {
            fail("generation overflow");
        }
        generation = previous.info.generation + 1;
    }

    const std::int64_t seconds = std::chrono::floor<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    const std::int64_t savedAtEpochSeconds = seconds < 0 ? 0 : seconds;

    writeAtomically(slotPath, formatSlot(projectText, generation, savedAtEpochSeconds));
    return AutoSaveInfo{generation, savedAtEpochSeconds};
}

AutoSaveLoad AutoSave::read(const std::filesystem::path& slotPath) {
    const std::string text = readTextFile(slotPath);
    // Same rule as ProjectJson::read: a raw 0x00 is rejected before the parser runs
    // (docs/data-models.md 17.6); an escaped \u0000 sequence is valid JSON text.
    if (text.find('\0') != std::string::npos) {
        fail("invalid JSON: raw NUL byte in input");
    }

    ordered_json root;
    try {
        root = ordered_json::parse(text.begin(), text.end());
    } catch (const nlohmann::json::exception& error) {
        fail(std::string("invalid JSON: ") + error.what());
    }
    if (!root.is_object()) fail("root must be an object");

    // Fixed key order (docs/data-models.md 18.3): the first failing check decides the error;
    // unknown extra top-level keys are ignored.
    readFormat(root);
    readVersion(root);
    AutoSaveInfo info;
    info.generation = readGeneration(root);
    info.savedAtEpochSeconds = readSavedAt(root);
    const std::string projectText = readProjectText(root);

    core::Project project;
    try {
        project = ProjectJson::read(projectText).project;
    } catch (const ProjectJsonError& error) {
        fail(std::string("invalid project: ") + error.what());
    }
    return AutoSaveLoad{info, std::move(project)};
}

bool AutoSave::exists(const std::filesystem::path& slotPath) noexcept {
    std::error_code ec;
    return std::filesystem::exists(slotPath, ec);
}

void AutoSave::remove(const std::filesystem::path& slotPath) noexcept {
    std::error_code ec;
    if (std::filesystem::is_regular_file(slotPath, ec)) {
        std::filesystem::remove(slotPath, ec);
    }
}

}  // namespace daw::io
