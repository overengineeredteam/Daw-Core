#pragma once

#include "daw/core/document.hpp"

#include <filesystem>
#include <stdexcept>
#include <string>
#include <string_view>

namespace daw::io {

class ProjectJsonError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

// Declared before LoadResult so its default sourceVersion can use the current schema version;
// ProjectJson::kVersion aliases it.
inline constexpr int kProjectVersion = 4;

struct LoadResult {
    core::Project project;
    // The `version` field read from the document: 1, 2, 3 or 4. Equals the current version when
    // no migration happened; lives outside Project so it never affects equality.
    int sourceVersion = kProjectVersion;
};

class ProjectJson {
public:
    static constexpr std::string_view kFormat = "daw.project";
    static constexpr int kVersion = kProjectVersion;

    // Always writes version 4; v1/v2/v3 inputs are migrated on read.
    static std::string serialize(const core::Project& project);

    static LoadResult read(std::string_view json);
    static core::Project deserialize(std::string_view json);

    static void save(const core::Project& project, const std::filesystem::path& path);
    static LoadResult loadFile(const std::filesystem::path& path);
    static core::Project load(const std::filesystem::path& path);
};

}  // namespace daw::io
