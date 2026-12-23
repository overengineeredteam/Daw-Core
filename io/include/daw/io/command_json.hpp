#pragma once

#include "daw/core/commands.hpp"

#include <cstdint>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace daw::io {

// Rejection of a command file before anything runs: bad JSON, unsupported schema,
// missing/invalid baseVersion, unknown op, or missing/wrong-typed args
// (docs/requirements.md v0.2.0 FR-5).
class CommandJsonError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

struct CommandBatch {
    std::uint64_t baseVersion = 0;
    std::vector<core::EditCommand> commands;
};

class CommandJson {
public:
    static constexpr int kSchema = 1;

    // Command file: { "schema": 1, "baseVersion": N,
    //                 "commands": [ { "op": "...", "args": { ... } }, ... ] }.
    // Every file is one transaction; baseVersion is compared with Editor::version() when
    // the batch is executed, not here. The 31 ops of FR-3 are mapped; field names follow
    // the FR-3 table exactly. Required fields must be present and typed correctly at this
    // layer; value ranges and project-dependent checks stay in core::apply (CommandError).
    // Unknown fields inside args are ignored, matching the v2 project loader (docs/requirements.md v0.1.0 FR-3 / docs/data-models.md 3.3: unknown fields are ignored).
    static CommandBatch parse(std::string_view json);
    static CommandBatch loadFile(const std::filesystem::path& path);
};

}  // namespace daw::io
