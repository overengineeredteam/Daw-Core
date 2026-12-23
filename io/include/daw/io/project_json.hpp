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

struct LoadResult {
    core::Project project;
    // True when the input was a version 1 document that was migrated to v2
    // (docs/data-models.md 8.5); lives outside Project so it never affects equality.
    bool migratedFromV1 = false;
};

class ProjectJson {
public:
    static constexpr std::string_view kFormat = "daw.project";
    static constexpr int kVersion = 2;

    // Always writes version 2; there is no version 1 output switch.
    static std::string serialize(const core::Project& project);

    static LoadResult read(std::string_view json);
    static core::Project deserialize(std::string_view json);

    static void save(const core::Project& project, const std::filesystem::path& path);
    static LoadResult loadFile(const std::filesystem::path& path);
    static core::Project load(const std::filesystem::path& path);
};

}  // namespace daw::io
