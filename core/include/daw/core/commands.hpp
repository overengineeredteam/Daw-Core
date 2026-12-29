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
// Timeline commands allocate no IDs and add nothing to these counts.
struct CommandResult {
    std::size_t affectedTracks = 0;
    std::size_t affectedClips = 0;
    std::size_t affectedNotes = 0;
    std::size_t affectedControlEvents = 0;
    std::size_t affectedAutomationLanes = 0;
    std::size_t affectedAutomationPoints = 0;
    std::size_t affectedMarkers = 0;
    std::size_t affectedAudioSources = 0;
    std::size_t affectedEffects = 0;
    std::vector<std::string> createdIds;
};

// Test-only command used by Editor transaction/undo tests; Editor's transaction logic
// depends on command structs and apply overloads, not on any specific command type.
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

// Commands that take an ID list (noteIds, eventIds) treat duplicate IDs as one
// occurrence and count each distinct affected object once in CommandResult.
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

struct AddClipCommand {
    std::string trackId;
    Tick startTick = 0;
    Tick lengthTicks = 0;
};

struct RemoveClipCommand {
    std::string clipId;
};

struct MoveClipCommand {
    std::string clipId;
    Tick startTick = 0;
};

struct ResizeClipCommand {
    std::string clipId;
    Tick lengthTicks = 0;
};

struct SetTrackGainCommand {
    std::string trackId;
    double value = 0.0;
};

struct SetTrackPanCommand {
    std::string trackId;
    double value = 0.0;
};

struct SetTrackMuteCommand {
    std::string trackId;
    bool value = false;
};

struct SetTrackSoloCommand {
    std::string trackId;
    bool value = false;
};

struct SetTrackInstrumentCommand {
    std::string trackId;
    Instrument instrument;
};

struct NewAutomationPoint {
    Tick tick = 0;
    double value = 0.0;
};

// Points are upserted by tick; within one command later entries overwrite earlier ones at
// the same tick and each distinct tick written counts once in CommandResult.
struct AddAutomationPointsCommand {
    std::string trackId;
    std::string parameter;
    std::vector<NewAutomationPoint> points;
};

struct SetAutomationPointCommand {
    std::string trackId;
    std::string parameter;
    Tick tick = 0;
    double value = 0.0;
};

// Duplicate ticks are tolerated and counted once, like the other ID/ticks lists.
struct RemoveAutomationPointsCommand {
    std::string trackId;
    std::string parameter;
    std::vector<Tick> ticks;
};

struct RemoveAutomationLaneCommand {
    std::string trackId;
    std::string parameter;
};

// Markers are project-level single-point markers (docs/data-models.md 13.1); they never
// enter the engine. set_marker updates only the fields that are provided.
struct AddMarkerCommand {
    Tick tick = 0;
    std::string name;
};

struct RemoveMarkerCommand {
    std::string markerId;
};

struct SetMarkerCommand {
    std::string markerId;
    std::optional<Tick> tick = std::nullopt;
    std::optional<std::string> name = std::nullopt;
};

// Quantize grid is aligned to absolute tick 0 (docs/data-models.md 13.4): half-grid
// positions round up to the larger multiple. Only Note.startTick changes; no IDs are
// allocated. Omitting noteIds selects every note of the clip.
struct QuantizeNotesCommand {
    std::string clipId;
    Tick gridTicks = 0;
    std::optional<std::vector<std::string>> noteIds = std::nullopt;
};

// split_clip keeps the original clip as the left half and adds a new clip on the same
// track for the right half (docs/data-models.md 13.5). Notes crossing the cut are split
// into a truncated left note (original ID) and a new right note at relative tick 0;
// notes and control events at or after the cut move right with their IDs intact.
struct SplitClipCommand {
    std::string clipId;
    Tick tick = 0;
};

// merge_clips joins two adjacent clips on the same track; first must come before second.
// The second clip's events shift right by second.startTick - first.startTick; no IDs are
// allocated (docs/data-models.md 13.5).
struct MergeClipsCommand {
    std::string firstClipId;
    std::string secondClipId;
};

// Audio sources and audio clips (docs/requirements.md v0.8.0 FR-2; docs/data-models.md 14.1).
// add_audio_clip optionals omit to defaults 0, 1.0, 0, 0, false, 0;
// set_audio_clip updates only the fields that are provided.
struct AddAudioSourceCommand {
    std::string path;
    int sampleRate = 48000;
    int channels = 2;
    std::uint64_t frameCount = 0;
};

struct RemoveAudioSourceCommand {
    std::string sourceId;
};

struct AddAudioClipCommand {
    std::string trackId;
    Tick startTick = 0;
    Tick lengthTicks = 0;
    std::string sourceId;
    std::optional<Tick> sourceOffsetTicks = std::nullopt;
    std::optional<double> gain = std::nullopt;
    std::optional<Tick> fadeInTicks = std::nullopt;
    std::optional<Tick> fadeOutTicks = std::nullopt;
    std::optional<bool> loopEnabled = std::nullopt;
    std::optional<Tick> loopTicks = std::nullopt;
};

struct SetAudioClipCommand {
    std::string clipId;
    std::optional<std::string> sourceId = std::nullopt;
    std::optional<Tick> sourceOffsetTicks = std::nullopt;
    std::optional<double> gain = std::nullopt;
    std::optional<Tick> fadeInTicks = std::nullopt;
    std::optional<Tick> fadeOutTicks = std::nullopt;
};

// Loop settings apply to both midi and audio clips; loopTicks must be positive when
// loopEnabled and 0 otherwise.
struct SetClipLoopCommand {
    std::string clipId;
    bool loopEnabled = false;
    Tick loopTicks = 0;
};

// Track insert-chain effects (docs/requirements.md v0.9.0 FR-2; docs/data-models.md 15.1).
// kind stays a string here; apply rejects unknown kinds with CommandError. When parameters
// is omitted every parameter takes its table default; otherwise each entry overrides the
// default and a later entry with the same name wins (entries are validated in input order).
struct AddEffectCommand {
    std::string trackId;
    std::string kind = "eq";
    std::optional<std::vector<EffectParameter>> parameters = std::nullopt;
};

struct RemoveEffectCommand {
    std::string effectId;
};

struct SetEffectEnabledCommand {
    std::string effectId;
    bool enabled = false;
};

struct SetEffectParamCommand {
    std::string effectId;
    std::string name;
    double value = 0.0;
};

// n is the effect count before the move; index picks 0..n-1 in the resulting array after
// removing the effect from its old position.
struct MoveEffectCommand {
    std::string effectId;
    int index = 0;
};

// Each command validates its arguments, then mutates the project or throws CommandError
// (on a valid project, validation happens before any mutation). Editor restores the
// pre-batch snapshot if any command throws, so a command never has to undo its own
// mutations.
// Every apply sorts the containers it touched into canonical order before returning
// (docs/requirements.md v0.2.0 FR-3), so the project is canonical after each command.
// Track.effects is the exception: chain order is semantic and is never sorted.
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
void apply(const AddClipCommand& command, Project& project, CommandResult& result);
void apply(const RemoveClipCommand& command, Project& project, CommandResult& result);
void apply(const MoveClipCommand& command, Project& project, CommandResult& result);
void apply(const ResizeClipCommand& command, Project& project, CommandResult& result);
void apply(const SetTrackGainCommand& command, Project& project, CommandResult& result);
void apply(const SetTrackPanCommand& command, Project& project, CommandResult& result);
void apply(const SetTrackMuteCommand& command, Project& project, CommandResult& result);
void apply(const SetTrackSoloCommand& command, Project& project, CommandResult& result);
void apply(const SetTrackInstrumentCommand& command, Project& project, CommandResult& result);
void apply(const AddAutomationPointsCommand& command, Project& project, CommandResult& result);
void apply(const SetAutomationPointCommand& command, Project& project, CommandResult& result);
void apply(const RemoveAutomationPointsCommand& command, Project& project, CommandResult& result);
void apply(const RemoveAutomationLaneCommand& command, Project& project, CommandResult& result);
void apply(const AddMarkerCommand& command, Project& project, CommandResult& result);
void apply(const RemoveMarkerCommand& command, Project& project, CommandResult& result);
void apply(const SetMarkerCommand& command, Project& project, CommandResult& result);
void apply(const QuantizeNotesCommand& command, Project& project, CommandResult& result);
void apply(const SplitClipCommand& command, Project& project, CommandResult& result);
void apply(const MergeClipsCommand& command, Project& project, CommandResult& result);
void apply(const AddAudioSourceCommand& command, Project& project, CommandResult& result);
void apply(const RemoveAudioSourceCommand& command, Project& project, CommandResult& result);
void apply(const AddAudioClipCommand& command, Project& project, CommandResult& result);
void apply(const SetAudioClipCommand& command, Project& project, CommandResult& result);
void apply(const SetClipLoopCommand& command, Project& project, CommandResult& result);
void apply(const AddEffectCommand& command, Project& project, CommandResult& result);
void apply(const RemoveEffectCommand& command, Project& project, CommandResult& result);
void apply(const SetEffectEnabledCommand& command, Project& project, CommandResult& result);
void apply(const SetEffectParamCommand& command, Project& project, CommandResult& result);
void apply(const MoveEffectCommand& command, Project& project, CommandResult& result);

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
    RemoveKeySignatureCommand,
    AddClipCommand,
    RemoveClipCommand,
    MoveClipCommand,
    ResizeClipCommand,
    SetTrackGainCommand,
    SetTrackPanCommand,
    SetTrackMuteCommand,
    SetTrackSoloCommand,
    SetTrackInstrumentCommand,
    AddAutomationPointsCommand,
    SetAutomationPointCommand,
    RemoveAutomationPointsCommand,
    RemoveAutomationLaneCommand,
    AddMarkerCommand,
    RemoveMarkerCommand,
    SetMarkerCommand,
    QuantizeNotesCommand,
    SplitClipCommand,
    MergeClipsCommand,
    AddAudioSourceCommand,
    RemoveAudioSourceCommand,
    AddAudioClipCommand,
    SetAudioClipCommand,
    SetClipLoopCommand,
    AddEffectCommand,
    RemoveEffectCommand,
    SetEffectEnabledCommand,
    SetEffectParamCommand,
    MoveEffectCommand>;

}  // namespace daw::core
