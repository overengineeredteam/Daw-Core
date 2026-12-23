#pragma once

#include "daw/core/document.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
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

// Command structs below mirror the FR-3 `args` table field for field
// (docs/requirements.md v0.2.0 FR-3): optional fields are those marked `?` there.
// Presence checks (required vs optional) belong to the JSON layer; the C++ structs only
// distinguish "omitted" from "provided" via std::optional.

struct AddTrackCommand {
    std::string name;
    std::optional<int> channel = std::nullopt;
    std::optional<double> gain = std::nullopt;
    std::optional<double> pan = std::nullopt;
    std::optional<bool> mute = std::nullopt;
    std::optional<bool> solo = std::nullopt;
    std::optional<Instrument> instrument = std::nullopt;
};

struct RemoveTrackCommand {
    std::string trackId;
};

struct SetTrackNameCommand {
    std::string trackId;
    std::string name;
};

struct SetTrackChannelCommand {
    std::string trackId;
    int channel = 0;
};

struct NewNote {
    int pitch = 60;
    int velocity = 100;
    std::optional<int> channel;
    Tick startTick = 0;
    Tick durationTicks = 0;
};

struct AddNotesCommand {
    std::string clipId;
    std::vector<NewNote> notes;
};

struct RemoveNotesCommand {
    std::string clipId;
    std::vector<std::string> noteIds;
};

struct MoveNotesCommand {
    std::string clipId;
    std::vector<std::string> noteIds;
    Tick deltaTicks = 0;
};

struct SetNoteVelocityCommand {
    std::string clipId;
    std::vector<std::string> noteIds;
    int value = 100;
};

struct SetNoteDurationCommand {
    std::string clipId;
    std::vector<std::string> noteIds;
    Tick durationTicks = 0;
};

struct NewControlEvent {
    Tick tick = 0;
    ControlEventType type = ControlEventType::ControlChange;
    int channel = 0;
    std::optional<int> number;
    std::optional<int> value;
    std::optional<int> program;
};

struct AddControlEventsCommand {
    std::string clipId;
    std::vector<NewControlEvent> events;
};

struct RemoveControlEventsCommand {
    std::string clipId;
    std::vector<std::string> eventIds;
};

struct SetControlEventCommand {
    std::string clipId;
    std::string eventId;
    std::optional<Tick> tick = std::nullopt;
    std::optional<ControlEventType> type = std::nullopt;
    std::optional<int> channel = std::nullopt;
    std::optional<int> number = std::nullopt;
    std::optional<int> value = std::nullopt;
    std::optional<int> program = std::nullopt;
};

// Commands that remove by ID list (noteIds, eventIds) treat duplicate IDs as one
// occurrence and count each distinct affected object once in CommandResult.

struct SetTempoCommand {
    Tick tick = 0;
    int microsecondsPerQuarter = 500000;
};

struct RemoveTempoCommand {
    Tick tick = 0;
};

struct SetTimeSignatureCommand {
    Tick tick = 0;
    int numerator = 4;
    int denominator = 4;
};

struct RemoveTimeSignatureCommand {
    Tick tick = 0;
};

struct SetKeySignatureCommand {
    Tick tick = 0;
    int sharpsFlats = 0;
    bool minor = false;
};

struct RemoveKeySignatureCommand {
    Tick tick = 0;
};

// Each command validates its arguments, then mutates the project or throws CommandError.
// It may assume the project is in a valid state on entry; Editor restores the pre-batch
// snapshot if any command throws, so a command never has to undo its own mutations.
// Every apply sorts the containers it touched into canonical order before returning
// (docs/requirements.md v0.2.0 FR-3), so the project is canonical after each command.
void apply(const TestCommand& command, Project& project, CommandResult& result);
void apply(const AddTrackCommand& command, Project& project, CommandResult& result);
void apply(const RemoveTrackCommand& command, Project& project, CommandResult& result);
void apply(const SetTrackNameCommand& command, Project& project, CommandResult& result);
void apply(const SetTrackChannelCommand& command, Project& project, CommandResult& result);
void apply(const AddNotesCommand& command, Project& project, CommandResult& result);
void apply(const RemoveNotesCommand& command, Project& project, CommandResult& result);
void apply(const MoveNotesCommand& command, Project& project, CommandResult& result);
void apply(const SetNoteVelocityCommand& command, Project& project, CommandResult& result);
void apply(const SetNoteDurationCommand& command, Project& project, CommandResult& result);
void apply(const AddControlEventsCommand& command, Project& project, CommandResult& result);
void apply(const RemoveControlEventsCommand& command, Project& project, CommandResult& result);
void apply(const SetControlEventCommand& command, Project& project, CommandResult& result);
void apply(const SetTempoCommand& command, Project& project, CommandResult& result);
void apply(const RemoveTempoCommand& command, Project& project, CommandResult& result);
void apply(const SetTimeSignatureCommand& command, Project& project, CommandResult& result);
void apply(const RemoveTimeSignatureCommand& command, Project& project, CommandResult& result);
void apply(const SetKeySignatureCommand& command, Project& project, CommandResult& result);
void apply(const RemoveKeySignatureCommand& command, Project& project, CommandResult& result);

using EditCommand = std::variant<
    TestCommand,
    AddTrackCommand,
    RemoveTrackCommand,
    SetTrackNameCommand,
    SetTrackChannelCommand,
    AddNotesCommand,
    RemoveNotesCommand,
    MoveNotesCommand,
    SetNoteVelocityCommand,
    SetNoteDurationCommand,
    AddControlEventsCommand,
    RemoveControlEventsCommand,
    SetControlEventCommand,
    SetTempoCommand,
    RemoveTempoCommand,
    SetTimeSignatureCommand,
    RemoveTimeSignatureCommand,
    SetKeySignatureCommand,
    RemoveKeySignatureCommand>;

}  // namespace daw::core
