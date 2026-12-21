#include "daw/io/project_json.hpp"

namespace daw::io {

std::string ProjectJson::serialize(const core::Project&) {
    throw ProjectJsonError("Project JSON not implemented");
}

core::Project ProjectJson::deserialize(std::string_view) {
    throw ProjectJsonError("Project JSON not implemented");
}

void ProjectJson::save(const core::Project&, const std::filesystem::path&) {
    throw ProjectJsonError("Project JSON not implemented");
}

core::Project ProjectJson::load(const std::filesystem::path&) {
    throw ProjectJsonError("Project JSON not implemented");
}

}  // namespace daw::io
