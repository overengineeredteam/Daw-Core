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

class ProjectJson {
public:
    static constexpr std::string_view kFormat = "daw.project";
    static constexpr int kVersion = 1;

    static std::string serialize(const core::Project& project);
    static core::Project deserialize(std::string_view json);

    static void save(const core::Project& project, const std::filesystem::path& path);
    static core::Project load(const std::filesystem::path& path);
};

}  // namespace daw::io
