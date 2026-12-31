#pragma once

#include "daw/core/commands.hpp"
#include "daw/core/document.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <span>
#include <vector>

namespace daw::core {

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
    // Stack depths for the session status line (docs/data-models.md 11.5).
    std::size_t undoDepth() const { return undo_.size(); }
    std::size_t redoDepth() const { return redo_.size(); }

    // Lowers the cap as well as raising it: when the undo stack is deeper than limit, the
    // oldest snapshots are dropped until it fits (limit 0 empties it). redo_, project_ and
    // version_ are left untouched, and this never throws (docs/data-models.md 13.6).
    void setUndoLimit(std::size_t limit);

    // Runs commands as one transaction. baseVersion must equal version(), otherwise
    // CommandError is thrown before anything runs. Any command failure (CommandError or
    // another exception from a command, both propagate unchanged) leaves project, version
    // and both stacks untouched; redo history is cleared only after the whole batch succeeds.
    // A failure to allocate history storage (std::bad_alloc) also leaves all four untouched
    // (docs/data-models.md 17.4).
    CommandResult executeBatch(std::span<const EditCommand> commands, std::uint64_t baseVersion);

    // Return false when there is nothing to undo/redo.
    bool undo();
    bool redo();

private:
    Project project_;
    std::uint64_t version_ = 0;
    std::size_t undoLimit_ = kDefaultUndoLimit;
    std::deque<Project> undo_;
    std::vector<Project> redo_;
};

}  // namespace daw::core
