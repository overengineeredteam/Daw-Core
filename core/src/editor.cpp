#include "daw/core/editor.hpp"

#include <algorithm>
#include <utility>

namespace daw::core {

Editor::Editor(Project project, std::size_t undoLimit)
    : project_(std::move(project)), undoLimit_(undoLimit) {}

CommandResult Editor::executeBatch(std::span<const EditCommand> commands, std::uint64_t baseVersion) {
    if (baseVersion != version_) {
        throw CommandError("baseVersion " + std::to_string(baseVersion) +
                           " does not match current version " + std::to_string(version_));
    }

    // Commands run on a local copy so a command failure discards it without touching project_.
    Project result = project_;
    CommandResult commandResult;
    for (const EditCommand& command : commands) {
        std::visit([&](const auto& concrete) { apply(concrete, result, commandResult); }, command);
    }

    // Complete the only possibly-throwing step (copying the pre-transaction project into the
    // undo stack) before committing anything; a throw here leaves project, version and both
    // stacks untouched (docs/data-models.md 17.4). The commit section below is all
    // non-throwing: moves, scalar updates, clear() and pop_front().
    if (undoLimit_ > 0) {
        undo_.push_back(project_);
    }
    project_ = std::move(result);
    ++version_;
    redo_.clear();
    while (undo_.size() > undoLimit_) {
        undo_.pop_front();
    }
    return commandResult;
}

bool Editor::undo() {
    if (undo_.empty()) return false;
    // Copy into redo_ first (may throw std::bad_alloc); on throw nothing has changed
    // (docs/data-models.md 17.4).
    redo_.push_back(project_);
    // IDs allocated after the snapshot stay taken even though the snapshot predates them
    // (docs/decisions/0001-model-v2-decisions.md decision 2).
    const std::uint64_t nextId = std::max(undo_.back().nextId, project_.nextId);
    project_ = std::move(undo_.back());
    undo_.pop_back();
    project_.nextId = nextId;
    ++version_;
    return true;
}

bool Editor::redo() {
    if (redo_.empty()) return false;
    const std::uint64_t nextId = std::max(project_.nextId, redo_.back().nextId);
    // Copy into undo_ first unless the cap is zero (may throw std::bad_alloc); on throw
    // nothing has changed (docs/data-models.md 17.4). Trimming keeps the same cap
    // behaviour as the former pushUndo helper: the replaced state is the newest snapshot.
    if (undoLimit_ > 0) {
        undo_.push_back(project_);
        while (undo_.size() > undoLimit_) {
            undo_.pop_front();
        }
    }
    project_ = std::move(redo_.back());
    redo_.pop_back();
    project_.nextId = nextId;
    ++version_;
    return true;
}

void Editor::setUndoLimit(std::size_t limit) {
    undoLimit_ = limit;
    while (undo_.size() > limit) {
        undo_.pop_front();
    }
}

}  // namespace daw::core
