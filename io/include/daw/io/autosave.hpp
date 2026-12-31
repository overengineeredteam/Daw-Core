#pragma once

#include "daw/core/document.hpp"

#include <cstdint>
#include <filesystem>
#include <stdexcept>

namespace daw::io {

// Errors from the autosave slot always start with "AutoSave: " (docs/data-models.md 18.3).
class AutoSaveError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

struct AutoSaveInfo {
    std::uint64_t generation = 0;
    std::int64_t savedAtEpochSeconds = 0;
    bool operator==(const AutoSaveInfo&) const = default;
};

struct AutoSaveLoad {
    AutoSaveInfo info;
    core::Project project;
};

// Single-file autosave slot (docs/data-models.md 18.3): a JSON envelope holding the
// generation, a wall-clock timestamp and the complete daw.project text. Writes replace the
// slot atomically (17.1 rules implemented locally); reads only accept a complete, valid slot.
class AutoSave {
public:
    static constexpr int kVersion = 1;

    // Serializes and validates the project first (ProjectJsonError, slot untouched), then
    // replaces the slot atomically. Generation is previous + 1 when the old slot reads
    // successfully (UINT64_MAX overflows), otherwise 1.
    static AutoSaveInfo write(const std::filesystem::path& slotPath, const core::Project& project);

    static AutoSaveLoad read(const std::filesystem::path& slotPath);

    static bool exists(const std::filesystem::path& slotPath) noexcept;

    // Removes the slot only when it is a regular file (symlinks are followed, so a symlink to
    // a regular file removes the link itself; directories and dangling links stay). No-throw,
    // idempotent.
    static void remove(const std::filesystem::path& slotPath) noexcept;
};

}  // namespace daw::io
