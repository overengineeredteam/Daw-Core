#include "daw/core/editor.hpp"

#include <algorithm>
#include <utility>

namespace daw::core {

void apply(const TestCommand& command, Project& project, CommandResult& result) {
    switch (command.kind) {
        case TestCommand::Kind::FailBeforeEdit:
            throw CommandError("test command failed before editing");
        case TestCommand::Kind::AddTrack:
        case TestCommand::Kind::FailAfterEdit: {
            if (command.name.empty()) {
                throw CommandError("track name must not be empty");
            }
            Track track;
            track.id = allocateId(project, IdKind::Track);
            track.name = command.name;
            project.tracks.push_back(std::move(track));
            ++result.affectedTracks;
            result.createdIds.push_back(project.tracks.back().id);
            if (command.kind == TestCommand::Kind::FailAfterEdit) {
                throw CommandError("test command failed after editing");
            }
            break;
        }
    }
}

Editor::Editor(Project project, std::size_t undoLimit)
    : project_(std::move(project)), undoLimit_(undoLimit) {}

CommandResult Editor::executeBatch(std::span<const EditCommand> commands, std::uint64_t baseVersion) {
    if (baseVersion != version_) {
        throw CommandError("baseVersion " + std::to_string(baseVersion) +
                           " does not match current version " + std::to_string(version_));
    }

    Project snapshot = project_;
    CommandResult result;
    try {
        for (const EditCommand& command : commands) {
            std::visit([&](const auto& concrete) { apply(concrete, project_, result); }, command);
        }
    } catch (...) {
        project_ = std::move(snapshot);
        throw;
    }

    ++version_;
    pushUndo(std::move(snapshot));
    redo_.clear();
    return result;
}

bool Editor::undo() {
    if (undo_.empty()) return false;
    Project current = std::move(project_);
    project_ = std::move(undo_.back());
    undo_.pop_back();
    // IDs allocated after the snapshot stay taken even though the snapshot predates them
    // (docs/decisions/0001-model-v2-decisions.md decision 2).
    project_.nextId = std::max(project_.nextId, current.nextId);
    redo_.push_back(std::move(current));
    ++version_;
    return true;
}

bool Editor::redo() {
    if (redo_.empty()) return false;
    Project current = std::move(project_);
    project_ = std::move(redo_.back());
    redo_.pop_back();
    project_.nextId = std::max(project_.nextId, current.nextId);
    pushUndo(std::move(current));
    ++version_;
    return true;
}

void Editor::pushUndo(Project snapshot) {
    if (undoLimit_ == 0) return;
    undo_.push_back(std::move(snapshot));
    if (undo_.size() > undoLimit_) {
        undo_.pop_front();
    }
}

}  // namespace daw::core
