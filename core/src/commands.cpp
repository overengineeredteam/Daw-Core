#include "daw/core/commands.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <iterator>
#include <set>
#include <utility>

namespace daw::core {
namespace {

bool fitsInClip(Tick clipStart, Tick relStart, Tick durationTicks) {
    if (clipStart < 0 || clipStart > kMaxTick) return false;
    if (relStart < 0 || relStart > kMaxTick - clipStart) return false;
    return durationTicks >= 0 && durationTicks <= kMaxTick - clipStart - relStart;
}

void validateChannel(int channel) {
    if (channel < 0 || channel > 15) {
        throw CommandError("channel out of range 0..15");
    }
}

void validateName(const std::string& name) {
    if (name.empty()) {
        throw CommandError("name must not be empty");
    }
}

Track& findTrack(Project& project, const std::string& trackId) {
    for (Track& track : project.tracks) {
        if (track.id == trackId) return track;
    }
    throw CommandError("track '" + trackId + "' does not exist");
}

struct ClipLocation {
    Track& track;
    Clip& clip;
};

ClipLocation findClip(Project& project, const std::string& clipId) {
    for (Track& track : project.tracks) {
        for (Clip& clip : track.clips) {
            if (clip.id == clipId) return ClipLocation{track, clip};
        }
    }
    throw CommandError("clip '" + clipId + "' does not exist");
}

// Every ID must belong to the clip; duplicates are tolerated and counted once.
std::vector<std::string> resolveClipMemberIds(const std::vector<std::string>& ids,
                                              const auto& container,
                                              const std::string& clipId,
                                              const char* kind) {
    std::set<std::string> unique(ids.begin(), ids.end());
    for (const std::string& id : unique) {
        const bool found = std::any_of(container.begin(), container.end(),
                                       [&](const auto& item) { return item.id == id; });
        if (!found) {
            throw CommandError(std::string(kind) + " '" + id + "' does not belong to clip '" +
                               clipId + "'");
        }
    }
    return std::vector<std::string>(unique.begin(), unique.end());
}

void eraseIds(auto& container, const std::vector<std::string>& ids) {
    std::erase_if(container, [&](const auto& item) {
        return std::find(ids.begin(), ids.end(), item.id) != ids.end();
    });
}

void validateNoteForClip(const Note& note, Tick clipStart) {
    if (note.pitch < 0 || note.pitch > 127) {
        throw CommandError("note pitch out of range 0..127");
    }
    if (note.velocity < 1 || note.velocity > 127) {
        throw CommandError("note velocity out of range 1..127");
    }
    validateChannel(note.channel);
    if (!fitsInClip(clipStart, note.startTick, note.durationTicks)) {
        throw CommandError("note startTick/durationTicks out of range for clip");
    }
}

bool requiresNumber(ControlEventType type) {
    return type == ControlEventType::ControlChange || type == ControlEventType::PolyPressure;
}

bool requiresValue(ControlEventType type) {
    return type != ControlEventType::ProgramChange;
}

bool requiresProgram(ControlEventType type) {
    return type == ControlEventType::ProgramChange;
}

// Audio clips carry no notes or control events, so note/control-event commands and
// split/merge reject them with this message (docs/requirements.md v0.8.0 FR-2).
void requireMidiClip(const Clip& clip) {
    if (clip.kind != ClipKind::Midi) {
        throw CommandError("clip '" + clip.id + "' is not a midi clip");
    }
}

bool hasAudioSource(const Project& project, const std::string& sourceId) {
    return std::any_of(project.audioSources.begin(), project.audioSources.end(),
                       [&](const AudioSource& source) { return source.id == sourceId; });
}

// The sampler's preset names an AudioSource ID (docs/decisions/0007-audio-capability-decisions.md
// decision 5); other instruments are checked by the snapshot builder instead.
void validateSamplerSource(const Project& project, const Instrument& instrument) {
    if (instrument.id == "builtin.sampler" && !hasAudioSource(project, instrument.preset)) {
        throw CommandError("sampler source '" + instrument.preset + "' does not exist");
    }
}

void validateAudioClipSource(const Project& project, const std::string& sourceId) {
    if (!hasAudioSource(project, sourceId)) {
        throw CommandError("audio clip source '" + sourceId + "' does not exist");
    }
}

void validateAudioClipGain(double gain) {
    if (!std::isfinite(gain)) throw CommandError("audio clip gain must be finite");
    if (gain < 0.0) throw CommandError("audio clip gain must not be negative");
}

void validateAudioClipField(Tick value, const char* field) {
    if (value < 0 || value > kMaxTick) {
        throw CommandError(std::string(field) + " out of range 0..0x0FFFFFFF");
    }
}

void validateClipLoop(bool loopEnabled, Tick loopTicks) {
    if (loopTicks < 0 || loopTicks > kMaxTick) {
        throw CommandError("clip loopTicks out of range 0..0x0FFFFFFF");
    }
    if (loopEnabled && loopTicks == 0) {
        throw CommandError("clip loopTicks must be positive when loop is enabled");
    }
    if (!loopEnabled && loopTicks != 0) {
        throw CommandError("clip loopTicks must be 0 when loop is disabled");
    }
}

// Type-specific fields not listed for the type stay 0 in ControlEvent
// (core/include/daw/core/document.hpp field comments); callers zero them before this check.
void validateControlEventForClip(const ControlEvent& event, Tick clipStart) {
    if (event.tick < 0 || !fitsInClip(clipStart, event.tick, 0)) {
        throw CommandError("control event tick out of range for clip");
    }
    validateChannel(event.channel);
    switch (event.type) {
        case ControlEventType::ControlChange:
            if (event.number < 0 || event.number > 127) {
                throw CommandError("control_change number out of range 0..127");
            }
            if (event.value < 0 || event.value > 127) {
                throw CommandError("control_change value out of range 0..127");
            }
            break;
        case ControlEventType::ProgramChange:
            if (event.program < 0 || event.program > 127) {
                throw CommandError("program_change program out of range 0..127");
            }
            break;
        case ControlEventType::PitchBend:
            if (event.value < 0 || event.value > 16383) {
                throw CommandError("pitch_bend value out of range 0..16383");
            }
            break;
        case ControlEventType::PolyPressure:
            if (event.number < 0 || event.number > 127) {
                throw CommandError("poly_pressure number out of range 0..127");
            }
            if (event.value < 0 || event.value > 127) {
                throw CommandError("poly_pressure value out of range 0..127");
            }
            break;
        case ControlEventType::ChannelPressure:
            if (event.value < 0 || event.value > 127) {
                throw CommandError("channel_pressure value out of range 0..127");
            }
            break;
    }
}

void clearNonApplicableFields(ControlEvent& event) {
    if (!requiresNumber(event.type)) event.number = 0;
    if (!requiresValue(event.type)) event.value = 0;
    if (!requiresProgram(event.type)) event.program = 0;
}

void validateTimelineTick(Tick tick) {
    if (tick < 0 || tick > kMaxTick) {
        throw CommandError("tick out of range 0..0x0FFFFFFF");
    }
}

template <typename Event, typename Update>
void upsertTimelineEvent(std::vector<Event>& events, Tick tick, Update&& update) {
    for (Event& event : events) {
        if (event.tick == tick) {
            update(event);
            return;
        }
    }
    Event created{};
    created.tick = tick;
    update(created);
    events.push_back(created);
    std::stable_sort(events.begin(), events.end(),
                     [](const Event& left, const Event& right) { return left.tick < right.tick; });
}

// A timeline must keep a tick-0 entry once it has any entry (docs/data-models.md 8.4);
// commands must not turn a valid project into one validateProject rejects.
void requireTickZeroEntry(const auto& events, const char* name) {
    if (!events.empty() && events.front().tick != 0) {
        throw CommandError(std::string(name) + " must keep an entry at tick 0");
    }
}

template <typename Event>
void removeTimelineEvent(std::vector<Event>& events, Tick tick, bool protectTickZero,
                         const char* name) {
    validateTimelineTick(tick);
    if (protectTickZero && tick == 0) {
        throw CommandError(std::string(name) + " entry at tick 0 cannot be removed");
    }
    const auto it = std::find_if(events.begin(), events.end(),
                                 [&](const Event& event) { return event.tick == tick; });
    if (it == events.end()) {
        throw CommandError(std::string(name) + " entry at tick " + std::to_string(tick) +
                           " does not exist");
    }
    events.erase(it);
}

struct EffectLocation {
    Track& track;
    Effect& effect;
    std::size_t index;
};

// Effects are looked up in track order then chain order; chain order is semantic and
// is never sorted (docs/data-models.md 15.1).
EffectLocation findEffect(Project& project, const std::string& effectId) {
    for (Track& track : project.tracks) {
        for (std::size_t i = 0; i < track.effects.size(); ++i) {
            if (track.effects[i].id == effectId) {
                return EffectLocation{track, track.effects[i], i};
            }
        }
    }
    throw CommandError("effect '" + effectId + "' does not exist");
}

const EffectParameterSpec* findEffectParameterSpec(EffectKind kind, std::string_view name) {
    for (const EffectParameterSpec& spec : effectParameterSpecs(kind)) {
        if (spec.name == name) return &spec;
    }
    return nullptr;
}

// Same name-then-value checks and wording as validateProject (docs/data-models.md 15.1).
void validateEffectParameterValue(const std::string& name, const EffectParameterSpec& spec,
                                  double value) {
    if (!std::isfinite(value)) {
        throw CommandError("effect parameter '" + name + "' must be finite");
    }
    if (value < spec.minValue || value > spec.maxValue) {
        throw CommandError("effect parameter '" + name + "' out of range " +
                           formatEffectNumber(spec.minValue) + ".." +
                           formatEffectNumber(spec.maxValue));
    }
}

}  // namespace

void apply(const TestCommand& command, Project& project, CommandResult& result) {
    switch (command.kind) {
        case TestCommand::Kind::FailBeforeEdit:
            throw CommandError("test command failed before editing");
        case TestCommand::Kind::AddTrack:
        case TestCommand::Kind::FailAfterEdit: {
            validateName(command.name);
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

void apply(const AddTrackCommand& command, Project& project, CommandResult& result) {
    validateName(command.name);
    Track track;
    if (command.channel) {
        validateChannel(*command.channel);
        track.channel = *command.channel;
    }
    if (command.gain) {
        if (!std::isfinite(*command.gain)) throw CommandError("track gain must be finite");
        track.gain = *command.gain;
    }
    if (command.pan) {
        if (!(*command.pan >= -1.0 && *command.pan <= 1.0)) {
            throw CommandError("track pan out of range -1..1");
        }
        track.pan = *command.pan;
    }
    if (command.mute) track.mute = *command.mute;
    if (command.solo) track.solo = *command.solo;
    if (command.instrument) {
        if (command.instrument->id.empty()) {
            throw CommandError("instrument id must not be empty");
        }
        if (command.instrument->preset.empty()) {
            throw CommandError("instrument preset must not be empty");
        }
        validateSamplerSource(project, *command.instrument);
        track.instrument = *command.instrument;
    }
    track.id = allocateId(project, IdKind::Track);
    track.name = command.name;
    result.createdIds.push_back(track.id);
    ++result.affectedTracks;
    project.tracks.push_back(std::move(track));
}

void apply(const RemoveTrackCommand& command, Project& project, CommandResult& result) {
    const auto it = std::find_if(project.tracks.begin(), project.tracks.end(),
                                 [&](const Track& track) { return track.id == command.trackId; });
    if (it == project.tracks.end()) {
        throw CommandError("track '" + command.trackId + "' does not exist");
    }
    ++result.affectedTracks;
    result.affectedClips += it->clips.size();
    for (const Clip& clip : it->clips) {
        result.affectedNotes += clip.notes.size();
        result.affectedControlEvents += clip.controlEvents.size();
    }
    result.affectedAutomationLanes += it->automation.size();
    for (const AutomationLane& lane : it->automation) {
        result.affectedAutomationPoints += lane.points.size();
    }
    result.affectedEffects += it->effects.size();
    project.tracks.erase(it);
}

void apply(const SetTrackNameCommand& command, Project& project, CommandResult& result) {
    Track& track = findTrack(project, command.trackId);
    validateName(command.name);
    track.name = command.name;
    ++result.affectedTracks;
}

void apply(const SetTrackChannelCommand& command, Project& project, CommandResult& result) {
    Track& track = findTrack(project, command.trackId);
    validateChannel(command.channel);
    // Track.channel only seeds new events; existing notes keep their channels
    // (docs/data-models.md 8.3).
    track.channel = command.channel;
    ++result.affectedTracks;
}

void apply(const AddNotesCommand& command, Project& project, CommandResult& result) {
    ClipLocation location = findClip(project, command.clipId);
    Clip& clip = location.clip;
    requireMidiClip(clip);
    std::vector<Note> created;
    created.reserve(command.notes.size());
    for (const NewNote& input : command.notes) {
        Note note;
        note.pitch = input.pitch;
        note.velocity = input.velocity;
        note.channel = input.channel.value_or(location.track.channel);
        note.startTick = input.startTick;
        note.durationTicks = input.durationTicks;
        validateNoteForClip(note, clip.startTick);
        created.push_back(std::move(note));
    }
    for (Note& note : created) {
        note.id = allocateId(project, IdKind::Note);
        result.createdIds.push_back(note.id);
        clip.notes.push_back(std::move(note));
    }
    result.affectedNotes += created.size();
    sortNotes(clip.notes);
}

void apply(const RemoveNotesCommand& command, Project& project, CommandResult& result) {
    ClipLocation location = findClip(project, command.clipId);
    Clip& clip = location.clip;
    requireMidiClip(clip);
    const std::vector<std::string> ids =
        resolveClipMemberIds(command.noteIds, clip.notes, clip.id, "note");
    eraseIds(clip.notes, ids);
    result.affectedNotes += ids.size();
}

void apply(const MoveNotesCommand& command, Project& project, CommandResult& result) {
    ClipLocation location = findClip(project, command.clipId);
    Clip& clip = location.clip;
    requireMidiClip(clip);
    const std::vector<std::string> ids =
        resolveClipMemberIds(command.noteIds, clip.notes, clip.id, "note");
    // Bounds the sum below so the int64 addition cannot overflow; anything larger could
    // not land inside the clip anyway.
    if (command.deltaTicks < -kMaxTick || command.deltaTicks > kMaxTick) {
        throw CommandError("deltaTicks out of range");
    }
    for (const std::string& id : ids) {
        const auto it = std::find_if(clip.notes.begin(), clip.notes.end(),
                                     [&](const Note& note) { return note.id == id; });
        const Tick newStart = it->startTick + command.deltaTicks;
        if (!fitsInClip(clip.startTick, newStart, it->durationTicks)) {
            throw CommandError("note '" + id + "' would fall outside clip tick range after move");
        }
    }
    for (const std::string& id : ids) {
        auto it = std::find_if(clip.notes.begin(), clip.notes.end(),
                               [&](const Note& note) { return note.id == id; });
        it->startTick += command.deltaTicks;
    }
    result.affectedNotes += ids.size();
    sortNotes(clip.notes);
}

void apply(const SetNoteVelocityCommand& command, Project& project, CommandResult& result) {
    ClipLocation location = findClip(project, command.clipId);
    Clip& clip = location.clip;
    requireMidiClip(clip);
    const std::vector<std::string> ids =
        resolveClipMemberIds(command.noteIds, clip.notes, clip.id, "note");
    if (command.value < 1 || command.value > 127) {
        throw CommandError("note velocity out of range 1..127");
    }
    for (Note& note : clip.notes) {
        if (std::find(ids.begin(), ids.end(), note.id) != ids.end()) {
            note.velocity = command.value;
        }
    }
    result.affectedNotes += ids.size();
    sortNotes(clip.notes);
}

void apply(const SetNoteDurationCommand& command, Project& project, CommandResult& result) {
    ClipLocation location = findClip(project, command.clipId);
    Clip& clip = location.clip;
    requireMidiClip(clip);
    const std::vector<std::string> ids =
        resolveClipMemberIds(command.noteIds, clip.notes, clip.id, "note");
    for (const std::string& id : ids) {
        const auto it = std::find_if(clip.notes.begin(), clip.notes.end(),
                                     [&](const Note& note) { return note.id == id; });
        if (!fitsInClip(clip.startTick, it->startTick, command.durationTicks)) {
            throw CommandError("note '" + id + "' duration out of range for clip");
        }
    }
    for (Note& note : clip.notes) {
        if (std::find(ids.begin(), ids.end(), note.id) != ids.end()) {
            note.durationTicks = command.durationTicks;
        }
    }
    result.affectedNotes += ids.size();
    sortNotes(clip.notes);
}

void apply(const AddControlEventsCommand& command, Project& project, CommandResult& result) {
    ClipLocation location = findClip(project, command.clipId);
    Clip& clip = location.clip;
    requireMidiClip(clip);
    std::vector<ControlEvent> created;
    created.reserve(command.events.size());
    for (const NewControlEvent& input : command.events) {
        ControlEvent event;
        event.tick = input.tick;
        event.type = input.type;
        event.channel = input.channel;
        if (requiresNumber(event.type)) {
            if (!input.number) throw CommandError("control event number is required for its type");
            event.number = *input.number;
        }
        if (requiresValue(event.type)) {
            if (!input.value) throw CommandError("control event value is required for its type");
            event.value = *input.value;
        }
        if (requiresProgram(event.type)) {
            if (!input.program) throw CommandError("control event program is required for its type");
            event.program = *input.program;
        }
        clearNonApplicableFields(event);
        validateControlEventForClip(event, clip.startTick);
        created.push_back(event);
    }
    for (ControlEvent& event : created) {
        event.id = allocateId(project, IdKind::ControlEvent);
        result.createdIds.push_back(event.id);
        clip.controlEvents.push_back(std::move(event));
    }
    result.affectedControlEvents += created.size();
    sortControlEvents(clip.controlEvents);
}

void apply(const RemoveControlEventsCommand& command, Project& project, CommandResult& result) {
    ClipLocation location = findClip(project, command.clipId);
    Clip& clip = location.clip;
    requireMidiClip(clip);
    const std::vector<std::string> ids =
        resolveClipMemberIds(command.eventIds, clip.controlEvents, clip.id, "control event");
    eraseIds(clip.controlEvents, ids);
    result.affectedControlEvents += ids.size();
}

void apply(const SetControlEventCommand& command, Project& project, CommandResult& result) {
    ClipLocation location = findClip(project, command.clipId);
    Clip& clip = location.clip;
    requireMidiClip(clip);
    const auto it = std::find_if(clip.controlEvents.begin(), clip.controlEvents.end(),
                                 [&](const ControlEvent& event) { return event.id == command.eventId; });
    if (it == clip.controlEvents.end()) {
        throw CommandError("control event '" + command.eventId + "' does not belong to clip '" +
                           clip.id + "'");
    }
    ControlEvent updated = *it;
    const bool typeChanged = command.type && *command.type != updated.type;
    if (command.type) updated.type = *command.type;
    if (typeChanged) {
        // Fields specific to the old type are dropped; the new type's required fields must
        // come from this command's args (docs/requirements.md v0.2.0 FR-3).
        updated.number = 0;
        updated.value = 0;
        updated.program = 0;
        if (requiresNumber(updated.type) && !command.number) {
            throw CommandError("control event number is required when changing to this type");
        }
        if (requiresValue(updated.type) && !command.value) {
            throw CommandError("control event value is required when changing to this type");
        }
        if (requiresProgram(updated.type) && !command.program) {
            throw CommandError("control event program is required when changing to this type");
        }
    }
    if (command.tick) updated.tick = *command.tick;
    if (command.channel) updated.channel = *command.channel;
    if (command.number) updated.number = *command.number;
    if (command.value) updated.value = *command.value;
    if (command.program) updated.program = *command.program;
    clearNonApplicableFields(updated);
    validateControlEventForClip(updated, clip.startTick);
    *it = updated;
    result.affectedControlEvents += 1;
    sortControlEvents(clip.controlEvents);
}

void apply(const SetTempoCommand& command, Project& project, CommandResult& result) {
    (void)result;
    validateTimelineTick(command.tick);
    if (command.microsecondsPerQuarter < 1 || command.microsecondsPerQuarter > 0xFFFFFF) {
        throw CommandError("microsecondsPerQuarter out of range 1..0xFFFFFF");
    }
    upsertTimelineEvent(project.tempoMap, command.tick,
                        [&](TempoEvent& event) { event.microsecondsPerQuarter = command.microsecondsPerQuarter; });
    requireTickZeroEntry(project.tempoMap, "tempoMap");
}

void apply(const RemoveTempoCommand& command, Project& project, CommandResult& result) {
    (void)result;
    removeTimelineEvent(project.tempoMap, command.tick, true, "tempoMap");
}

void apply(const SetTimeSignatureCommand& command, Project& project, CommandResult& result) {
    (void)result;
    validateTimelineTick(command.tick);
    if (command.numerator < 1 || command.numerator > 255) {
        throw CommandError("time signature numerator out of range 1..255");
    }
    if (command.denominator < 1 || command.denominator > 32768 ||
        (command.denominator & (command.denominator - 1)) != 0) {
        throw CommandError("time signature denominator must be a power of two in 1..32768");
    }
    upsertTimelineEvent(project.timeSignatures, command.tick, [&](TimeSignatureEvent& event) {
        event.numerator = command.numerator;
        event.denominator = command.denominator;
    });
    requireTickZeroEntry(project.timeSignatures, "timeSignatures");
}

void apply(const RemoveTimeSignatureCommand& command, Project& project, CommandResult& result) {
    (void)result;
    removeTimelineEvent(project.timeSignatures, command.tick, true, "timeSignatures");
}

void apply(const SetKeySignatureCommand& command, Project& project, CommandResult& result) {
    (void)result;
    validateTimelineTick(command.tick);
    if (command.sharpsFlats < -7 || command.sharpsFlats > 7) {
        throw CommandError("key signature sharpsFlats out of range -7..7");
    }
    upsertTimelineEvent(project.keySignatures, command.tick, [&](KeySignatureEvent& event) {
        event.sharpsFlats = command.sharpsFlats;
        event.minor = command.minor;
    });
}

void apply(const RemoveKeySignatureCommand& command, Project& project, CommandResult& result) {
    (void)result;
    removeTimelineEvent(project.keySignatures, command.tick, false, "keySignatures");
}

void apply(const AddClipCommand& command, Project& project, CommandResult& result) {
    Track& track = findTrack(project, command.trackId);
    if (command.startTick < 0) throw CommandError("clip startTick must not be negative");
    if (command.startTick > kMaxTick) throw CommandError("clip startTick out of range");
    if (command.lengthTicks < 0) throw CommandError("clip lengthTicks must not be negative");
    if (command.lengthTicks > kMaxTick - command.startTick) {
        throw CommandError("clip startTick + lengthTicks exceeds 0x0FFFFFFF");
    }
    Clip clip;
    clip.startTick = command.startTick;
    clip.lengthTicks = command.lengthTicks;
    clip.id = allocateId(project, IdKind::Clip);
    result.createdIds.push_back(clip.id);
    result.affectedClips += 1;
    track.clips.push_back(std::move(clip));
    sortClips(track.clips);
}

void apply(const RemoveClipCommand& command, Project& project, CommandResult& result) {
    for (Track& track : project.tracks) {
        const auto it = std::find_if(track.clips.begin(), track.clips.end(),
                                     [&](const Clip& clip) { return clip.id == command.clipId; });
        if (it == track.clips.end()) continue;
        result.affectedClips += 1;
        result.affectedNotes += it->notes.size();
        result.affectedControlEvents += it->controlEvents.size();
        track.clips.erase(it);
        return;
    }
    throw CommandError("clip '" + command.clipId + "' does not exist");
}

void apply(const MoveClipCommand& command, Project& project, CommandResult& result) {
    ClipLocation location = findClip(project, command.clipId);
    Clip& clip = location.clip;
    if (command.startTick < 0) throw CommandError("clip startTick must not be negative");
    if (command.startTick > kMaxTick) throw CommandError("clip startTick out of range");
    if (clip.lengthTicks > kMaxTick - command.startTick) {
        throw CommandError("clip startTick + lengthTicks exceeds 0x0FFFFFFF");
    }
    // Event ticks are relative to Clip.startTick, so they move with the clip unchanged
    // (docs/data-models.md 8.2); the new absolute positions must still stay within
    // kMaxTick (docs/data-models.md 8.4).
    for (const Note& note : clip.notes) {
        if (!fitsInClip(command.startTick, note.startTick, note.durationTicks)) {
            throw CommandError("clip move pushes note out of range");
        }
    }
    for (const ControlEvent& event : clip.controlEvents) {
        if (event.tick > kMaxTick - command.startTick) {
            throw CommandError("clip move pushes control event out of range");
        }
    }
    clip.startTick = command.startTick;
    result.affectedClips += 1;
    sortClips(location.track.clips);
}

void apply(const ResizeClipCommand& command, Project& project, CommandResult& result) {
    ClipLocation location = findClip(project, command.clipId);
    Clip& clip = location.clip;
    if (command.lengthTicks < 0) throw CommandError("clip lengthTicks must not be negative");
    if (command.lengthTicks > kMaxTick - clip.startTick) {
        throw CommandError("clip startTick + lengthTicks exceeds 0x0FFFFFFF");
    }
    // Events still carry clip-relative ticks (docs/data-models.md 8.2), so resizing only
    // moves the play boundary and leaves out-of-window events intact in the model.
    clip.lengthTicks = command.lengthTicks;
    result.affectedClips += 1;
}

void apply(const SetTrackGainCommand& command, Project& project, CommandResult& result) {
    Track& track = findTrack(project, command.trackId);
    if (!std::isfinite(command.value)) throw CommandError("track gain must be finite");
    track.gain = command.value;
    ++result.affectedTracks;
}

void apply(const SetTrackPanCommand& command, Project& project, CommandResult& result) {
    Track& track = findTrack(project, command.trackId);
    if (!(command.value >= -1.0 && command.value <= 1.0)) {
        throw CommandError("track pan out of range -1..1");
    }
    track.pan = command.value;
    ++result.affectedTracks;
}

void apply(const SetTrackMuteCommand& command, Project& project, CommandResult& result) {
    Track& track = findTrack(project, command.trackId);
    track.mute = command.value;
    ++result.affectedTracks;
}

void apply(const SetTrackSoloCommand& command, Project& project, CommandResult& result) {
    Track& track = findTrack(project, command.trackId);
    track.solo = command.value;
    ++result.affectedTracks;
}

void apply(const SetTrackInstrumentCommand& command, Project& project, CommandResult& result) {
    Track& track = findTrack(project, command.trackId);
    if (command.instrument.id.empty()) throw CommandError("instrument id must not be empty");
    if (command.instrument.preset.empty()) throw CommandError("instrument preset must not be empty");
    validateSamplerSource(project, command.instrument);
    track.instrument = command.instrument;
    ++result.affectedTracks;
}

void apply(const AddAutomationPointsCommand& command, Project& project, CommandResult& result) {
    Track& track = findTrack(project, command.trackId);
    if (!isAutomationParameter(command.parameter)) {
        throw CommandError("automation parameter must be \"gain\" or \"pan\"");
    }
    for (const NewAutomationPoint& point : command.points) {
        if (point.tick < 0 || point.tick > kMaxTick) {
            throw CommandError("automation point tick out of range 0..0x0FFFFFFF");
        }
        if (!std::isfinite(point.value)) {
            throw CommandError("automation point value must be finite");
        }
    }

    auto laneIt = std::find_if(track.automation.begin(), track.automation.end(),
                               [&](const AutomationLane& lane) {
                                   return lane.parameter == command.parameter;
                               });
    if (laneIt == track.automation.end()) {
        AutomationLane lane;
        lane.id = allocateId(project, IdKind::AutomationLane);
        lane.parameter = command.parameter;
        result.createdIds.push_back(lane.id);
        result.affectedAutomationLanes += 1;
        track.automation.push_back(std::move(lane));
        laneIt = std::prev(track.automation.end());
    }

    // Upserting in input order means a later point at the same tick overwrites an earlier one.
    std::vector<Tick> writtenTicks;
    for (const NewAutomationPoint& point : command.points) {
        auto existing = std::find_if(laneIt->points.begin(), laneIt->points.end(),
                                     [&](const AutomationPoint& p) { return p.tick == point.tick; });
        if (existing != laneIt->points.end()) {
            existing->value = point.value;
        } else {
            laneIt->points.push_back(AutomationPoint{point.tick, point.value});
        }
        if (std::find(writtenTicks.begin(), writtenTicks.end(), point.tick) == writtenTicks.end()) {
            writtenTicks.push_back(point.tick);
        }
    }
    result.affectedAutomationPoints += writtenTicks.size();
    sortAutomationPoints(laneIt->points);
    sortAutomation(track.automation);
}

void apply(const SetAutomationPointCommand& command, Project& project, CommandResult& result) {
    AddAutomationPointsCommand add{command.trackId, command.parameter,
                                   {NewAutomationPoint{command.tick, command.value}}};
    apply(add, project, result);
}

void apply(const RemoveAutomationPointsCommand& command, Project& project, CommandResult& result) {
    Track& track = findTrack(project, command.trackId);
    if (!isAutomationParameter(command.parameter)) {
        throw CommandError("automation parameter must be \"gain\" or \"pan\"");
    }
    auto laneIt = std::find_if(track.automation.begin(), track.automation.end(),
                               [&](const AutomationLane& lane) {
                                   return lane.parameter == command.parameter;
                               });
    if (laneIt == track.automation.end()) {
        throw CommandError("automation lane '" + command.parameter + "' does not exist");
    }
    std::set<Tick> uniqueTicks(command.ticks.begin(), command.ticks.end());
    for (Tick tick : uniqueTicks) {
        const auto it = std::find_if(laneIt->points.begin(), laneIt->points.end(),
                                     [&](const AutomationPoint& point) { return point.tick == tick; });
        if (it == laneIt->points.end()) {
            throw CommandError("automation point at tick " + std::to_string(tick) +
                               " does not exist");
        }
    }
    std::erase_if(laneIt->points, [&](const AutomationPoint& point) {
        return uniqueTicks.count(point.tick) != 0;
    });
    result.affectedAutomationPoints += uniqueTicks.size();
}

void apply(const RemoveAutomationLaneCommand& command, Project& project, CommandResult& result) {
    Track& track = findTrack(project, command.trackId);
    if (!isAutomationParameter(command.parameter)) {
        throw CommandError("automation parameter must be \"gain\" or \"pan\"");
    }
    const auto laneIt = std::find_if(track.automation.begin(), track.automation.end(),
                                     [&](const AutomationLane& lane) {
                                         return lane.parameter == command.parameter;
                                     });
    if (laneIt == track.automation.end()) {
        throw CommandError("automation lane '" + command.parameter + "' does not exist");
    }
    result.affectedAutomationLanes += 1;
    result.affectedAutomationPoints += laneIt->points.size();
    track.automation.erase(laneIt);
}

namespace {

Marker& findMarker(Project& project, const std::string& markerId) {
    for (Marker& marker : project.markers) {
        if (marker.id == markerId) return marker;
    }
    throw CommandError("marker '" + markerId + "' does not exist");
}

}  // namespace

void apply(const AddMarkerCommand& command, Project& project, CommandResult& result) {
    validateTimelineTick(command.tick);
    validateName(command.name);
    Marker marker;
    marker.id = allocateId(project, IdKind::Marker);
    marker.tick = command.tick;
    marker.name = command.name;
    project.markers.push_back(std::move(marker));
    result.createdIds.push_back(project.markers.back().id);
    result.affectedMarkers += 1;
    sortMarkers(project.markers);
}

void apply(const RemoveMarkerCommand& command, Project& project, CommandResult& result) {
    const auto it = std::find_if(project.markers.begin(), project.markers.end(),
                                 [&](const Marker& marker) { return marker.id == command.markerId; });
    if (it == project.markers.end()) {
        throw CommandError("marker '" + command.markerId + "' does not exist");
    }
    project.markers.erase(it);
    result.affectedMarkers += 1;
}

void apply(const SetMarkerCommand& command, Project& project, CommandResult& result) {
    Marker& marker = findMarker(project, command.markerId);
    if (command.tick) validateTimelineTick(*command.tick);
    if (command.name) validateName(*command.name);
    if (command.tick) marker.tick = *command.tick;
    if (command.name) marker.name = *command.name;
    sortMarkers(project.markers);
    result.affectedMarkers += 1;
}

void apply(const QuantizeNotesCommand& command, Project& project, CommandResult& result) {
    ClipLocation location = findClip(project, command.clipId);
    Clip& clip = location.clip;
    requireMidiClip(clip);
    if (command.gridTicks < 1 || command.gridTicks > kMaxTick) {
        throw CommandError("gridTicks out of range 1..0x0FFFFFFF");
    }
    std::vector<std::string> ids;
    if (command.noteIds) {
        ids = resolveClipMemberIds(*command.noteIds, clip.notes, clip.id, "note");
    } else {
        for (const Note& note : clip.notes) ids.push_back(note.id);
    }
    std::vector<Tick> snapped(ids.size(), 0);
    for (std::size_t i = 0; i < ids.size(); ++i) {
        const auto it = std::find_if(clip.notes.begin(), clip.notes.end(),
                                     [&](const Note& note) { return note.id == ids[i]; });
        const Tick abs = clip.startTick + it->startTick;
        const Tick r = abs % command.gridTicks;
        // abs and gridTicks are at most kMaxTick, so 2 * r and abs - r + gridTicks stay
        // well inside int64 (docs/data-models.md 13.4); no saturation check is needed.
        const Tick snappedAbs = 2 * r >= command.gridTicks ? abs - r + command.gridTicks : abs - r;
        const Tick newRel = snappedAbs - clip.startTick;
        if (!fitsInClip(clip.startTick, newRel, it->durationTicks)) {
            throw CommandError("note '" + ids[i] +
                               "' would fall outside clip tick range after quantize");
        }
        snapped[i] = newRel;
    }
    for (std::size_t i = 0; i < ids.size(); ++i) {
        auto it = std::find_if(clip.notes.begin(), clip.notes.end(),
                               [&](const Note& note) { return note.id == ids[i]; });
        it->startTick = snapped[i];
    }
    result.affectedNotes += ids.size();
    sortNotes(clip.notes);
}

void apply(const SplitClipCommand& command, Project& project, CommandResult& result) {
    ClipLocation location = findClip(project, command.clipId);
    Clip& clip = location.clip;
    requireMidiClip(clip);
    validateTimelineTick(command.tick);
    const Tick tick = command.tick;
    // The project is valid, so clip.startTick and the clip end are within 0..kMaxTick.
    if (!(clip.startTick < tick && tick < clip.startTick + clip.lengthTicks)) {
        throw CommandError("split tick must be strictly inside clip '" + command.clipId + "'");
    }
    // Sorting first makes the new right-half note IDs independent of the stored array order
    // (docs/data-models.md 13.5).
    sortNotes(clip.notes);

    Clip right;
    right.id = allocateId(project, IdKind::Clip);
    right.startTick = tick;
    right.lengthTicks = clip.startTick + clip.lengthTicks - tick;
    result.createdIds.push_back(right.id);

    std::vector<Note> leftNotes;
    leftNotes.reserve(clip.notes.size());
    std::size_t truncatedNotes = 0;
    for (Note& note : clip.notes) {
        const Tick absStart = clip.startTick + note.startTick;
        const Tick absEnd = absStart + note.durationTicks;
        // Check absStart first so zero-duration notes belong by their start tick.
        if (absStart >= tick) {
            note.startTick = absStart - tick;
            right.notes.push_back(std::move(note));
        } else if (absEnd <= tick) {
            leftNotes.push_back(std::move(note));
        } else {
            Note rightHalf;
            rightHalf.id = allocateId(project, IdKind::Note);
            rightHalf.pitch = note.pitch;
            rightHalf.velocity = note.velocity;
            rightHalf.channel = note.channel;
            rightHalf.startTick = 0;
            rightHalf.durationTicks = absEnd - tick;
            result.createdIds.push_back(rightHalf.id);
            right.notes.push_back(std::move(rightHalf));
            note.durationTicks = tick - absStart;
            leftNotes.push_back(std::move(note));
            ++truncatedNotes;
        }
    }
    clip.notes = std::move(leftNotes);

    std::vector<ControlEvent> leftEvents;
    leftEvents.reserve(clip.controlEvents.size());
    for (ControlEvent& event : clip.controlEvents) {
        const Tick abs = clip.startTick + event.tick;
        if (abs < tick) {
            leftEvents.push_back(std::move(event));
        } else {
            event.tick = abs - tick;
            right.controlEvents.push_back(std::move(event));
        }
    }
    clip.controlEvents = std::move(leftEvents);

    clip.lengthTicks = tick - clip.startTick;
    sortNotes(clip.notes);
    sortControlEvents(clip.controlEvents);
    sortNotes(right.notes);
    sortControlEvents(right.controlEvents);
    result.affectedClips += 2;
    // Crossing notes count twice: the truncated left note and the new right note.
    result.affectedNotes += truncatedNotes + right.notes.size();
    result.affectedControlEvents += right.controlEvents.size();
    location.track.clips.push_back(std::move(right));
    sortClips(location.track.clips);
}

void apply(const MergeClipsCommand& command, Project& project, CommandResult& result) {
    ClipLocation firstLocation = findClip(project, command.firstClipId);
    ClipLocation secondLocation = findClip(project, command.secondClipId);
    // Report whichever clip is not midi first, in first-then-second order (FR-2).
    requireMidiClip(firstLocation.clip);
    requireMidiClip(secondLocation.clip);
    if (command.firstClipId == command.secondClipId) {
        throw CommandError("clip '" + command.firstClipId + "' cannot be merged with itself");
    }
    if (&firstLocation.track != &secondLocation.track) {
        throw CommandError("clip '" + command.secondClipId + "' is not on the same track as '" +
                           command.firstClipId + "'");
    }
    Clip& first = firstLocation.clip;
    Clip& second = secondLocation.clip;
    // Adjacency also implies first is before second and delta is non-negative.
    if (first.startTick + first.lengthTicks != second.startTick) {
        throw CommandError("clip '" + command.secondClipId +
                           "' must start at the end of clip '" + command.firstClipId + "'");
    }

    const Tick delta = second.startTick - first.startTick;
    const std::size_t secondNotes = second.notes.size();
    const std::size_t secondEvents = second.controlEvents.size();
    first.lengthTicks = first.lengthTicks + second.lengthTicks;
    for (Note& note : second.notes) {
        note.startTick += delta;
        first.notes.push_back(std::move(note));
    }
    for (ControlEvent& event : second.controlEvents) {
        event.tick += delta;
        first.controlEvents.push_back(std::move(event));
    }
    result.affectedClips += 2;
    result.affectedNotes += secondNotes;
    result.affectedControlEvents += secondEvents;
    sortNotes(first.notes);
    sortControlEvents(first.controlEvents);

    std::vector<Clip>& clips = firstLocation.track.clips;
    std::erase_if(clips, [&](const Clip& clip) { return clip.id == command.secondClipId; });
}

void apply(const AddAudioSourceCommand& command, Project& project, CommandResult& result) {
    if (command.path.empty()) throw CommandError("path must not be empty");
    if (command.sampleRate < 1 || command.sampleRate > 0x7FFFFFFF) {
        throw CommandError("sampleRate out of range 1..0x7FFFFFFF");
    }
    if (command.channels != 2) throw CommandError("channels must be 2");
    AudioSource source;
    source.id = allocateId(project, IdKind::AudioSource);
    source.path = command.path;
    source.sampleRate = command.sampleRate;
    source.channels = command.channels;
    source.frameCount = command.frameCount;
    result.createdIds.push_back(source.id);
    result.affectedAudioSources += 1;
    project.audioSources.push_back(std::move(source));
}

void apply(const RemoveAudioSourceCommand& command, Project& project, CommandResult& result) {
    const auto it = std::find_if(project.audioSources.begin(), project.audioSources.end(),
                                 [&](const AudioSource& source) {
                                     return source.id == command.sourceId;
                                 });
    if (it == project.audioSources.end()) {
        throw CommandError("audio source '" + command.sourceId + "' does not exist");
    }
    // A source is still referenced by audio clips (sourceId) and sampler tracks (preset).
    for (const Track& track : project.tracks) {
        if (track.instrument.id == "builtin.sampler" && track.instrument.preset == command.sourceId) {
            throw CommandError("audio source '" + command.sourceId + "' is in use");
        }
        for (const Clip& clip : track.clips) {
            if (clip.sourceId == command.sourceId) {
                throw CommandError("audio source '" + command.sourceId + "' is in use");
            }
        }
    }
    project.audioSources.erase(it);
    result.affectedAudioSources += 1;
}

void apply(const AddAudioClipCommand& command, Project& project, CommandResult& result) {
    Track& track = findTrack(project, command.trackId);
    if (command.startTick < 0) throw CommandError("clip startTick must not be negative");
    if (command.startTick > kMaxTick) throw CommandError("clip startTick out of range");
    if (command.lengthTicks < 0) throw CommandError("clip lengthTicks must not be negative");
    if (command.lengthTicks > kMaxTick - command.startTick) {
        throw CommandError("clip startTick + lengthTicks exceeds 0x0FFFFFFF");
    }
    validateAudioClipSource(project, command.sourceId);
    const double gain = command.gain.value_or(1.0);
    const Tick sourceOffsetTicks = command.sourceOffsetTicks.value_or(0);
    const Tick fadeInTicks = command.fadeInTicks.value_or(0);
    const Tick fadeOutTicks = command.fadeOutTicks.value_or(0);
    const bool loopEnabled = command.loopEnabled.value_or(false);
    const Tick loopTicks = command.loopTicks.value_or(0);
    validateAudioClipGain(gain);
    validateAudioClipField(sourceOffsetTicks, "sourceOffsetTicks");
    validateAudioClipField(fadeInTicks, "fadeInTicks");
    validateAudioClipField(fadeOutTicks, "fadeOutTicks");
    validateClipLoop(loopEnabled, loopTicks);

    Clip clip;
    clip.startTick = command.startTick;
    clip.lengthTicks = command.lengthTicks;
    clip.kind = ClipKind::Audio;
    clip.sourceId = command.sourceId;
    clip.sourceOffsetTicks = sourceOffsetTicks;
    clip.gain = gain;
    clip.fadeInTicks = fadeInTicks;
    clip.fadeOutTicks = fadeOutTicks;
    clip.loopEnabled = loopEnabled;
    clip.loopTicks = loopTicks;
    clip.id = allocateId(project, IdKind::Clip);
    result.createdIds.push_back(clip.id);
    result.affectedClips += 1;
    track.clips.push_back(std::move(clip));
    sortClips(track.clips);
}

void apply(const SetAudioClipCommand& command, Project& project, CommandResult& result) {
    ClipLocation location = findClip(project, command.clipId);
    Clip& clip = location.clip;
    if (clip.kind != ClipKind::Audio) {
        throw CommandError("clip '" + command.clipId + "' is not an audio clip");
    }
    // Validate every provided field before touching the clip so a failing command leaves
    // a direct apply() caller's project unchanged.
    if (command.sourceId) validateAudioClipSource(project, *command.sourceId);
    if (command.gain) validateAudioClipGain(*command.gain);
    if (command.sourceOffsetTicks) validateAudioClipField(*command.sourceOffsetTicks, "sourceOffsetTicks");
    if (command.fadeInTicks) validateAudioClipField(*command.fadeInTicks, "fadeInTicks");
    if (command.fadeOutTicks) validateAudioClipField(*command.fadeOutTicks, "fadeOutTicks");

    if (command.sourceId) clip.sourceId = *command.sourceId;
    if (command.sourceOffsetTicks) clip.sourceOffsetTicks = *command.sourceOffsetTicks;
    if (command.gain) clip.gain = *command.gain;
    if (command.fadeInTicks) clip.fadeInTicks = *command.fadeInTicks;
    if (command.fadeOutTicks) clip.fadeOutTicks = *command.fadeOutTicks;
    result.affectedClips += 1;
}

void apply(const SetClipLoopCommand& command, Project& project, CommandResult& result) {
    ClipLocation location = findClip(project, command.clipId);
    Clip& clip = location.clip;
    validateClipLoop(command.loopEnabled, command.loopTicks);
    clip.loopEnabled = command.loopEnabled;
    clip.loopTicks = command.loopTicks;
    result.affectedClips += 1;
}

void apply(const AddEffectCommand& command, Project& project, CommandResult& result) {
    Track& track = findTrack(project, command.trackId);
    const std::optional<EffectKind> kind = parseEffectKind(command.kind);
    if (!kind) {
        throw CommandError("unknown effect kind '" + command.kind + "'");
    }
    const std::vector<EffectParameterSpec>& specs = effectParameterSpecs(*kind);
    Effect effect;
    effect.kind = *kind;
    effect.enabled = true;
    // The table is sorted by name, so seeding from it gives the canonical parameter order.
    effect.parameters.reserve(specs.size());
    for (const EffectParameterSpec& spec : specs) {
        effect.parameters.push_back(EffectParameter{std::string(spec.name), spec.defaultValue});
    }
    if (command.parameters) {
        // Validate every entry in input order before any change reaches the project, so a
        // bad entry fails the whole command even when a later entry would overwrite it.
        for (const EffectParameter& input : *command.parameters) {
            const EffectParameterSpec* spec = findEffectParameterSpec(*kind, input.name);
            if (!spec) {
                throw CommandError("effect parameter '" + input.name + "' is not valid for " +
                                   std::string(effectKindName(*kind)));
            }
            validateEffectParameterValue(input.name, *spec, input.value);
            for (EffectParameter& parameter : effect.parameters) {
                if (parameter.name == input.name) {
                    parameter.value = input.value;
                    break;
                }
            }
        }
    }
    effect.id = allocateId(project, IdKind::Effect);
    result.createdIds.push_back(effect.id);
    result.affectedEffects += 1;
    track.effects.push_back(std::move(effect));
}

void apply(const RemoveEffectCommand& command, Project& project, CommandResult& result) {
    EffectLocation location = findEffect(project, command.effectId);
    location.track.effects.erase(location.track.effects.begin() +
                                 static_cast<std::ptrdiff_t>(location.index));
    result.affectedEffects += 1;
}

void apply(const SetEffectEnabledCommand& command, Project& project, CommandResult& result) {
    EffectLocation location = findEffect(project, command.effectId);
    location.effect.enabled = command.enabled;
    result.affectedEffects += 1;
}

void apply(const SetEffectParamCommand& command, Project& project, CommandResult& result) {
    EffectLocation location = findEffect(project, command.effectId);
    Effect& effect = location.effect;
    const EffectParameterSpec* spec = findEffectParameterSpec(effect.kind, command.name);
    if (!spec) {
        throw CommandError("effect parameter '" + command.name + "' is not valid for " +
                           std::string(effectKindName(effect.kind)));
    }
    validateEffectParameterValue(command.name, *spec, command.value);
    for (EffectParameter& parameter : effect.parameters) {
        if (parameter.name == command.name) {
            parameter.value = command.value;
            break;
        }
    }
    result.affectedEffects += 1;
}

void apply(const MoveEffectCommand& command, Project& project, CommandResult& result) {
    EffectLocation location = findEffect(project, command.effectId);
    std::vector<Effect>& effects = location.track.effects;
    const std::size_t count = effects.size();
    if (command.index < 0 || static_cast<std::size_t>(command.index) >= count) {
        throw CommandError("effect index out of range 0.." + std::to_string(count - 1));
    }
    const std::size_t from = location.index;
    const auto to = static_cast<std::size_t>(command.index);
    // Remove first, then insert at the requested index (FR-2 move_effect semantics).
    if (from != to) {
        Effect moved = std::move(effects[from]);
        effects.erase(effects.begin() + static_cast<std::ptrdiff_t>(from));
        effects.insert(effects.begin() + static_cast<std::ptrdiff_t>(to), std::move(moved));
    }
    result.affectedEffects += 1;
}

}  // namespace daw::core
