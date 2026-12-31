#pragma once

#include "daw/core/document.hpp"

#include <cstdint>
#include <filesystem>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace daw::io {

class ProjectJsonError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

// Declared before LoadResult so its default sourceVersion can use the current schema version;
// ProjectJson::kVersion aliases it.
inline constexpr int kProjectVersion = 5;

struct LoadResult {
    core::Project project;
    // The `version` field read from the document: 1, 2, 3, 4 or 5. Equals the current version
    // when no migration happened; lives outside Project so it never affects equality.
    int sourceVersion = kProjectVersion;
};

class ProjectJson {
public:
    static constexpr std::string_view kFormat = "daw.project";
    static constexpr int kVersion = kProjectVersion;

    // Always writes version 5; v1-v4 inputs are migrated on read.
    static std::string serialize(const core::Project& project);
    // UTF-8 bytes of serialize(project): identical byte for byte (no BOM, trailing newline).
    static std::vector<std::uint8_t> toBytes(const core::Project& project);

    static LoadResult read(std::string_view json);
    static core::Project deserialize(std::string_view json);
    // Same implementation and errors as read(std::string_view) over the byte span (18.4).
    static core::Project fromBytes(std::span<const std::uint8_t> bytes);

    static void save(const core::Project& project, const std::filesystem::path& path);
    static LoadResult loadFile(const std::filesystem::path& path);
    static core::Project load(const std::filesystem::path& path);
};

}  // namespace daw::io
