#pragma once

#include "daw/core/document.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <span>
#include <stdexcept>
#include <string>
#include <variant>
#include <vector>

namespace daw::core {

// Rejection of a whole batch by Editor::executeBatch: baseVersion does not match the
// current version, or a command failed validation (docs/requirements.md v0.2.0 FR-2, FR-3).
// A rejected batch has no side effects.
class CommandError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

// Objects affected by one transaction and IDs allocated during it
// (docs/requirements.md v0.2.0 FR-3). Counts accumulate over the commands of a batch.
// Timeline commands have no object kind in this set, so they only report createdIds.
struct CommandResult {
    std::size_t affectedTracks = 0;
    std::size_t affectedClips = 0;
    std::size_t affectedNotes = 0;
    std::size_t affectedControlEvents = 0;
    std::size_t affectedAutomationLanes = 0;
    std::size_t affectedAutomationPoints = 0;
    std::vector<std::string> createdIds;
};

// Stand-in command so the transaction/undo tests can run before the real command set
// exists. M-4/M-5 replace it by adding concrete command structs and apply overloads as
// further EditCommand alternatives; Editor's transaction logic does not change.
struct TestCommand {
    enum class Kind {
        AddTrack,
        FailBeforeEdit,
        // Adds a track and then fails so rollback has to discard partial edits.
        FailAfterEdit,
    };

    Kind kind = Kind::AddTrack;
    std::string name = "Track";
};

// Each command validates its arguments, then mutates the project or throws CommandError.
// It may assume the project is in a valid state on entry; Editor restores the pre-batch
// snapshot if any command throws, so a command never has to undo its own mutations.
void apply(const TestCommand& command, Project& project, CommandResult& result);

using EditCommand = std::variant<TestCommand>;

// Owns the authoritative Project; all edits go through its batch transactions
// (docs/requirements.md v0.2.0 FR-2; docs/decisions/0001-model-v2-decisions.md decision 3).
// One executeBatch call is one transaction and one undo step. Whole-Project snapshots back
// undo/redo, and Project::nextId is never rewound by undo or redo.
class Editor {
public:
    static constexpr std::size_t kDefaultUndoLimit = 100;

    // undoLimit is the number of transactions that can be undone; 0 keeps no history.
    explicit Editor(Project project = {}, std::size_t undoLimit = kDefaultUndoLimit);

    const Project& project() const { return project_; }
    std::uint64_t version() const { return version_; }
    bool canUndo() const { return !undo_.empty(); }
    bool canRedo() const { return !redo_.empty(); }
    std::size_t undoLimit() const { return undoLimit_; }

    // Runs commands as one transaction. baseVersion must equal version(), otherwise
    // CommandError is thrown before anything runs. Any command failure (CommandError or
    // another exception from a command, both propagate unchanged) leaves project, version
    // and both stacks untouched; redo history is cleared only after the whole batch succeeds.
    CommandResult executeBatch(std::span<const EditCommand> commands, std::uint64_t baseVersion);

    // Return false when there is nothing to undo/redo.
    bool undo();
    bool redo();

private:
    void pushUndo(Project snapshot);

    Project project_;
    std::uint64_t version_ = 0;
    std::size_t undoLimit_ = kDefaultUndoLimit;
    std::deque<Project> undo_;
    std::vector<Project> redo_;
};

}  // namespace daw::core
