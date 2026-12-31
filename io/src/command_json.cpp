#include "daw/io/command_json.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace daw::io {
namespace {

using nlohmann::ordered_json;

[[noreturn]] void fail(const std::string& message) {
    throw CommandJsonError("Command JSON: " + message);
}

std::string pathToUtf8(const std::filesystem::path& path) {
    const std::u8string utf8 = path.u8string();
    return std::string(reinterpret_cast<const char*>(utf8.data()), utf8.size());
}

// ---- typed field readers ----
// Required readers reject a missing key or a wrong JSON type. Range checks stay in
// core::apply; only the baseVersion must be non-negative to fit the Editor's uint64_t.

bool hasKey(const ordered_json& object, const char* key, const std::string& context) {
    if (!object.contains(key)) {
        fail(context + "." + key + " is required");
    }
    return true;
}

const ordered_json& requireObject(const ordered_json& parent, const char* key,
                                  const std::string& context) {
    hasKey(parent, key, context);
    const auto& value = parent.at(key);
    if (!value.is_object()) fail(context + "." + key + " must be an object");
    return value;
}

const ordered_json& requireArray(const ordered_json& parent, const char* key,
                                 const std::string& context) {
    hasKey(parent, key, context);
    const auto& value = parent.at(key);
    if (!value.is_array()) fail(context + "." + key + " must be an array");
    return value;
}

std::string requireString(const ordered_json& parent, const char* key,
                          const std::string& context) {
    hasKey(parent, key, context);
    const auto& value = parent.at(key);
    if (!value.is_string()) fail(context + "." + key + " must be a string");
    return value.get<std::string>();
}

bool requireBool(const ordered_json& parent, const char* key, const std::string& context) {
    hasKey(parent, key, context);
    const auto& value = parent.at(key);
    if (!value.is_boolean()) fail(context + "." + key + " must be a boolean");
    return value.get<bool>();
}

std::int64_t requireInt64(const ordered_json& parent, const char* key,
                          const std::string& context) {
    hasKey(parent, key, context);
    const auto& value = parent.at(key);
    if (!value.is_number_integer()) fail(context + "." + key + " must be an integer");
    if (value.is_number_unsigned()) {
        const auto raw = value.get<std::uint64_t>();
        if (raw > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
            fail(context + "." + key + " is out of range");
        }
        return static_cast<std::int64_t>(raw);
    }
    return value.get<std::int64_t>();
}

int requireInt(const ordered_json& parent, const char* key, const std::string& context) {
    const std::int64_t raw = requireInt64(parent, key, context);
    if (raw < std::numeric_limits<int>::min() || raw > std::numeric_limits<int>::max()) {
        fail(context + "." + key + " is out of range");
    }
    return static_cast<int>(raw);
}

// A missing or non-integer value reports "must be an integer" (as project_json's
// requireUnsigned does); negative values report "must not be negative".
std::uint64_t requireUnsignedInt64(const ordered_json& parent, const char* key,
                                   const std::string& context) {
    const auto it = parent.find(key);
    if (it == parent.end() || !it->is_number_integer()) {
        fail(context + "." + key + " must be an integer");
    }
    if (it->is_number_unsigned()) return it->get<std::uint64_t>();
    const auto raw = it->get<std::int64_t>();
    if (raw < 0) fail(context + "." + key + " must not be negative");
    return static_cast<std::uint64_t>(raw);
}

double requireNumber(const ordered_json& parent, const char* key, const std::string& context) {
    hasKey(parent, key, context);
    const auto& value = parent.at(key);
    if (!value.is_number()) fail(context + "." + key + " must be a number");
    const double number = value.get<double>();
    if (!std::isfinite(number)) fail(context + "." + key + " must be a finite number");
    return number;
}

std::string_view requireStringView(const ordered_json& parent, const char* key,
                                   const std::string& context) {
    hasKey(parent, key, context);
    const auto& value = parent.at(key);
    if (!value.is_string()) fail(context + "." + key + " must be a string");
    return value.get_ref<const std::string&>();
}

std::vector<std::string> requireStringArray(const ordered_json& parent, const char* key,
                                            const std::string& context) {
    const auto& array = requireArray(parent, key, context);
    std::vector<std::string> result;
    result.reserve(array.size());
    for (std::size_t i = 0; i < array.size(); ++i) {
        const std::string itemContext = context + "." + key + "[" + std::to_string(i) + "]";
        if (!array[i].is_string()) fail(itemContext + " must be a string");
        result.push_back(array[i].get<std::string>());
    }
    return result;
}

std::vector<core::Tick> requireTickArray(const ordered_json& parent, const char* key,
                                         const std::string& context) {
    const auto& array = requireArray(parent, key, context);
    std::vector<core::Tick> result;
    result.reserve(array.size());
    for (std::size_t i = 0; i < array.size(); ++i) {
        const std::string itemContext = context + "." + key + "[" + std::to_string(i) + "]";
        if (!array[i].is_number_integer()) fail(itemContext + " must be an integer");
        std::int64_t value = 0;
        if (array[i].is_number_unsigned()) {
            const auto raw = array[i].get<std::uint64_t>();
            if (raw > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
                fail(itemContext + " is out of range");
            }
            value = static_cast<std::int64_t>(raw);
        } else {
            value = array[i].get<std::int64_t>();
        }
        result.push_back(value);
    }
    return result;
}

std::optional<int> optionalInt(const ordered_json& parent, const char* key,
                               const std::string& context) {
    if (!parent.contains(key)) return std::nullopt;
    return requireInt(parent, key, context);
}

std::optional<std::int64_t> optionalInt64(const ordered_json& parent, const char* key,
                                          const std::string& context) {
    if (!parent.contains(key)) return std::nullopt;
    return requireInt64(parent, key, context);
}

std::optional<std::string> optionalString(const ordered_json& parent, const char* key,
                                          const std::string& context) {
    if (!parent.contains(key)) return std::nullopt;
    return requireString(parent, key, context);
}

std::optional<double> optionalNumber(const ordered_json& parent, const char* key,
                                     const std::string& context) {
    if (!parent.contains(key)) return std::nullopt;
    return requireNumber(parent, key, context);
}

std::optional<bool> optionalBool(const ordered_json& parent, const char* key,
                                 const std::string& context) {
    if (!parent.contains(key)) return std::nullopt;
    return requireBool(parent, key, context);
}

core::Instrument parseInstrument(const ordered_json& json, const std::string& context) {
    if (!json.is_object()) fail(context + " must be an object");
    core::Instrument instrument;
    instrument.id = requireString(json, "id", context);
    instrument.preset = requireString(json, "preset", context);
    return instrument;
}

core::ControlEventType requireControlEventType(const ordered_json& parent, const char* key,
                                               const std::string& context) {
    const std::string type(requireStringView(parent, key, context));
    const auto parsed = core::parseControlEventType(type);
    if (!parsed) fail(context + "." + key + " is not a known event type: " + type);
    return *parsed;
}

std::vector<core::NewNote> parseNewNotes(const ordered_json& array, const std::string& context) {
    std::vector<core::NewNote> notes;
    notes.reserve(array.size());
    for (std::size_t i = 0; i < array.size(); ++i) {
        const std::string itemContext = context + "[" + std::to_string(i) + "]";
        if (!array[i].is_object()) fail(itemContext + " must be an object");
        core::NewNote note;
        note.pitch = requireInt(array[i], "pitch", itemContext);
        note.velocity = requireInt(array[i], "velocity", itemContext);
        note.channel = optionalInt(array[i], "channel", itemContext);
        note.startTick = requireInt64(array[i], "startTick", itemContext);
        note.durationTicks = requireInt64(array[i], "durationTicks", itemContext);
        notes.push_back(std::move(note));
    }
    return notes;
}

std::vector<core::NewControlEvent> parseNewControlEvents(const ordered_json& array,
                                                         const std::string& context) {
    std::vector<core::NewControlEvent> events;
    events.reserve(array.size());
    for (std::size_t i = 0; i < array.size(); ++i) {
        const std::string itemContext = context + "[" + std::to_string(i) + "]";
        if (!array[i].is_object()) fail(itemContext + " must be an object");
        core::NewControlEvent event;
        event.tick = requireInt64(array[i], "tick", itemContext);
        event.type = requireControlEventType(array[i], "type", itemContext);
        event.channel = requireInt(array[i], "channel", itemContext);
        event.number = optionalInt(array[i], "number", itemContext);
        event.value = optionalInt(array[i], "value", itemContext);
        event.program = optionalInt(array[i], "program", itemContext);
        // Required per type (docs/requirements.md v0.2.0 FR-3): CC and poly pressure need
        // number+value, program_change needs program, pitch_bend/channel_pressure need value.
        switch (event.type) {
            case core::ControlEventType::ControlChange:
            case core::ControlEventType::PolyPressure:
                if (!event.number) fail(itemContext + ".number is required for " +
                                        std::string(core::controlEventTypeName(event.type)));
                if (!event.value) fail(itemContext + ".value is required for " +
                                       std::string(core::controlEventTypeName(event.type)));
                break;
            case core::ControlEventType::ProgramChange:
                if (!event.program) fail(itemContext + ".program is required for program_change");
                break;
            case core::ControlEventType::PitchBend:
            case core::ControlEventType::ChannelPressure:
                if (!event.value) fail(itemContext + ".value is required for " +
                                       std::string(core::controlEventTypeName(event.type)));
                break;
        }
        events.push_back(event);
    }
    return events;
}

std::vector<core::NewAutomationPoint> parseNewAutomationPoints(const ordered_json& array,
                                                               const std::string& context) {
    std::vector<core::NewAutomationPoint> points;
    points.reserve(array.size());
    for (std::size_t i = 0; i < array.size(); ++i) {
        const std::string itemContext = context + "[" + std::to_string(i) + "]";
        if (!array[i].is_object()) fail(itemContext + " must be an object");
        core::NewAutomationPoint point;
        point.tick = requireInt64(array[i], "tick", itemContext);
        point.value = requireNumber(array[i], "value", itemContext);
        points.push_back(point);
    }
    return points;
}

std::vector<core::EffectParameter> parseEffectParameters(const ordered_json& array,
                                                         const std::string& context) {
    std::vector<core::EffectParameter> parameters;
    parameters.reserve(array.size());
    for (std::size_t i = 0; i < array.size(); ++i) {
        const std::string itemContext = context + "[" + std::to_string(i) + "]";
        if (!array[i].is_object()) fail(itemContext + " must be an object");
        core::EffectParameter parameter;
        parameter.name = requireString(array[i], "name", itemContext);
        parameter.value = requireNumber(array[i], "value", itemContext);
        parameters.push_back(std::move(parameter));
    }
    return parameters;
}

bool isKnownOp(std::string_view op) {
    static constexpr std::string_view kOps[] = {
        "add_track", "remove_track", "set_track_name", "set_track_channel",
        "set_track_instrument", "set_track_gain", "set_track_pan", "set_track_mute",
        "set_track_solo", "add_clip", "remove_clip", "move_clip", "resize_clip",
        "add_notes", "remove_notes", "move_notes", "set_note_velocity", "set_note_duration",
        "add_control_events", "remove_control_events", "set_control_event", "set_tempo",
        "remove_tempo", "set_time_signature", "remove_time_signature", "set_key_signature",
        "remove_key_signature", "add_automation_points", "set_automation_point",
        "remove_automation_points", "remove_automation_lane",
        "add_marker", "remove_marker", "set_marker", "quantize_notes",
        "split_clip", "merge_clips",
        "add_audio_source", "remove_audio_source", "add_audio_clip", "set_audio_clip",
        "set_clip_loop",
        "add_effect", "remove_effect", "set_effect_enabled", "set_effect_param", "move_effect",
    };
    return std::find(std::begin(kOps), std::end(kOps), op) != std::end(kOps);
}

core::EditCommand parseCommand(const ordered_json& json, const std::string& context) {
    if (!json.is_object()) fail(context + " must be an object");
    const std::string op(requireStringView(json, "op", context));
    // Report an unknown op before checking args so a misspelled command is diagnosed as
    // such even when its args are also incomplete.
    if (!isKnownOp(op)) fail(context + ".op is not a known command: " + op);
    const ordered_json& args = requireObject(json, "args", context);
    const std::string argContext = context + ".args";

    if (op == "add_track") {
        core::AddTrackCommand command;
        command.name = requireString(args, "name", argContext);
        command.channel = optionalInt(args, "channel", argContext);
        command.gain = optionalNumber(args, "gain", argContext);
        command.pan = optionalNumber(args, "pan", argContext);
        command.mute = optionalBool(args, "mute", argContext);
        command.solo = optionalBool(args, "solo", argContext);
        if (args.contains("instrument")) {
            command.instrument = parseInstrument(args.at("instrument"), argContext + ".instrument");
        }
        return command;
    }
    if (op == "remove_track") {
        return core::RemoveTrackCommand{requireString(args, "trackId", argContext)};
    }
    if (op == "set_track_name") {
        core::SetTrackNameCommand command;
        command.trackId = requireString(args, "trackId", argContext);
        command.name = requireString(args, "name", argContext);
        return command;
    }
    if (op == "set_track_channel") {
        core::SetTrackChannelCommand command;
        command.trackId = requireString(args, "trackId", argContext);
        command.channel = requireInt(args, "channel", argContext);
        return command;
    }
    if (op == "set_track_instrument") {
        core::SetTrackInstrumentCommand command;
        command.trackId = requireString(args, "trackId", argContext);
        command.instrument = parseInstrument(
            requireObject(args, "instrument", argContext), argContext + ".instrument");
        return command;
    }
    if (op == "set_track_gain") {
        core::SetTrackGainCommand command;
        command.trackId = requireString(args, "trackId", argContext);
        command.value = requireNumber(args, "value", argContext);
        return command;
    }
    if (op == "set_track_pan") {
        core::SetTrackPanCommand command;
        command.trackId = requireString(args, "trackId", argContext);
        command.value = requireNumber(args, "value", argContext);
        return command;
    }
    if (op == "set_track_mute") {
        core::SetTrackMuteCommand command;
        command.trackId = requireString(args, "trackId", argContext);
        command.value = requireBool(args, "value", argContext);
        return command;
    }
    if (op == "set_track_solo") {
        core::SetTrackSoloCommand command;
        command.trackId = requireString(args, "trackId", argContext);
        command.value = requireBool(args, "value", argContext);
        return command;
    }
    if (op == "add_clip") {
        core::AddClipCommand command;
        command.trackId = requireString(args, "trackId", argContext);
        command.startTick = requireInt64(args, "startTick", argContext);
        command.lengthTicks = requireInt64(args, "lengthTicks", argContext);
        return command;
    }
    if (op == "remove_clip") {
        return core::RemoveClipCommand{requireString(args, "clipId", argContext)};
    }
    if (op == "move_clip") {
        core::MoveClipCommand command;
        command.clipId = requireString(args, "clipId", argContext);
        command.startTick = requireInt64(args, "startTick", argContext);
        return command;
    }
    if (op == "resize_clip") {
        core::ResizeClipCommand command;
        command.clipId = requireString(args, "clipId", argContext);
        command.lengthTicks = requireInt64(args, "lengthTicks", argContext);
        return command;
    }
    if (op == "add_notes") {
        core::AddNotesCommand command;
        command.clipId = requireString(args, "clipId", argContext);
        const auto& notes = requireArray(args, "notes", argContext);
        command.notes = parseNewNotes(notes, argContext + ".notes");
        return command;
    }
    if (op == "remove_notes") {
        core::RemoveNotesCommand command;
        command.clipId = requireString(args, "clipId", argContext);
        command.noteIds = requireStringArray(args, "noteIds", argContext);
        return command;
    }
    if (op == "move_notes") {
        core::MoveNotesCommand command;
        command.clipId = requireString(args, "clipId", argContext);
        command.noteIds = requireStringArray(args, "noteIds", argContext);
        command.deltaTicks = requireInt64(args, "deltaTicks", argContext);
        return command;
    }
    if (op == "set_note_velocity") {
        core::SetNoteVelocityCommand command;
        command.clipId = requireString(args, "clipId", argContext);
        command.noteIds = requireStringArray(args, "noteIds", argContext);
        command.value = requireInt(args, "value", argContext);
        return command;
    }
    if (op == "set_note_duration") {
        core::SetNoteDurationCommand command;
        command.clipId = requireString(args, "clipId", argContext);
        command.noteIds = requireStringArray(args, "noteIds", argContext);
        command.durationTicks = requireInt64(args, "durationTicks", argContext);
        return command;
    }
    if (op == "add_control_events") {
        core::AddControlEventsCommand command;
        command.clipId = requireString(args, "clipId", argContext);
        const auto& events = requireArray(args, "events", argContext);
        command.events = parseNewControlEvents(events, argContext + ".events");
        return command;
    }
    if (op == "remove_control_events") {
        core::RemoveControlEventsCommand command;
        command.clipId = requireString(args, "clipId", argContext);
        command.eventIds = requireStringArray(args, "eventIds", argContext);
        return command;
    }
    if (op == "set_control_event") {
        core::SetControlEventCommand command;
        command.clipId = requireString(args, "clipId", argContext);
        command.eventId = requireString(args, "eventId", argContext);
        if (args.contains("tick")) command.tick = requireInt64(args, "tick", argContext);
        if (args.contains("type")) command.type = requireControlEventType(args, "type", argContext);
        command.channel = optionalInt(args, "channel", argContext);
        command.number = optionalInt(args, "number", argContext);
        command.value = optionalInt(args, "value", argContext);
        command.program = optionalInt(args, "program", argContext);
        return command;
    }
    if (op == "set_tempo") {
        core::SetTempoCommand command;
        command.tick = requireInt64(args, "tick", argContext);
        command.microsecondsPerQuarter = requireInt(args, "microsecondsPerQuarter", argContext);
        return command;
    }
    if (op == "remove_tempo") {
        return core::RemoveTempoCommand{requireInt64(args, "tick", argContext)};
    }
    if (op == "set_time_signature") {
        core::SetTimeSignatureCommand command;
        command.tick = requireInt64(args, "tick", argContext);
        command.numerator = requireInt(args, "numerator", argContext);
        command.denominator = requireInt(args, "denominator", argContext);
        return command;
    }
    if (op == "remove_time_signature") {
        return core::RemoveTimeSignatureCommand{requireInt64(args, "tick", argContext)};
    }
    if (op == "set_key_signature") {
        core::SetKeySignatureCommand command;
        command.tick = requireInt64(args, "tick", argContext);
        command.sharpsFlats = requireInt(args, "sharpsFlats", argContext);
        command.minor = requireBool(args, "minor", argContext);
        return command;
    }
    if (op == "remove_key_signature") {
        return core::RemoveKeySignatureCommand{requireInt64(args, "tick", argContext)};
    }
    if (op == "add_automation_points") {
        core::AddAutomationPointsCommand command;
        command.trackId = requireString(args, "trackId", argContext);
        command.parameter = requireString(args, "parameter", argContext);
        const auto& points = requireArray(args, "points", argContext);
        command.points = parseNewAutomationPoints(points, argContext + ".points");
        return command;
    }
    if (op == "set_automation_point") {
        core::SetAutomationPointCommand command;
        command.trackId = requireString(args, "trackId", argContext);
        command.parameter = requireString(args, "parameter", argContext);
        command.tick = requireInt64(args, "tick", argContext);
        command.value = requireNumber(args, "value", argContext);
        return command;
    }
    if (op == "remove_automation_points") {
        core::RemoveAutomationPointsCommand command;
        command.trackId = requireString(args, "trackId", argContext);
        command.parameter = requireString(args, "parameter", argContext);
        command.ticks = requireTickArray(args, "ticks", argContext);
        return command;
    }
    if (op == "remove_automation_lane") {
        core::RemoveAutomationLaneCommand command;
        command.trackId = requireString(args, "trackId", argContext);
        command.parameter = requireString(args, "parameter", argContext);
        return command;
    }
    if (op == "add_marker") {
        core::AddMarkerCommand command;
        command.tick = requireInt64(args, "tick", argContext);
        command.name = requireString(args, "name", argContext);
        return command;
    }
    if (op == "remove_marker") {
        return core::RemoveMarkerCommand{requireString(args, "markerId", argContext)};
    }
    if (op == "quantize_notes") {
        core::QuantizeNotesCommand command;
        command.clipId = requireString(args, "clipId", argContext);
        command.gridTicks = requireInt64(args, "gridTicks", argContext);
        if (args.contains("noteIds")) {
            command.noteIds = requireStringArray(args, "noteIds", argContext);
        }
        return command;
    }
    if (op == "split_clip") {
        core::SplitClipCommand command;
        command.clipId = requireString(args, "clipId", argContext);
        command.tick = requireInt64(args, "tick", argContext);
        return command;
    }
    if (op == "merge_clips") {
        core::MergeClipsCommand command;
        command.firstClipId = requireString(args, "firstClipId", argContext);
        command.secondClipId = requireString(args, "secondClipId", argContext);
        return command;
    }
    if (op == "add_audio_source") {
        core::AddAudioSourceCommand command;
        command.path = requireString(args, "path", argContext);
        command.sampleRate = requireInt(args, "sampleRate", argContext);
        command.channels = requireInt(args, "channels", argContext);
        command.frameCount = requireUnsignedInt64(args, "frameCount", argContext);
        return command;
    }
    if (op == "remove_audio_source") {
        return core::RemoveAudioSourceCommand{requireString(args, "sourceId", argContext)};
    }
    if (op == "add_audio_clip") {
        core::AddAudioClipCommand command;
        command.trackId = requireString(args, "trackId", argContext);
        command.startTick = requireInt64(args, "startTick", argContext);
        command.lengthTicks = requireInt64(args, "lengthTicks", argContext);
        command.sourceId = requireString(args, "sourceId", argContext);
        command.sourceOffsetTicks = optionalInt64(args, "sourceOffsetTicks", argContext);
        command.gain = optionalNumber(args, "gain", argContext);
        command.fadeInTicks = optionalInt64(args, "fadeInTicks", argContext);
        command.fadeOutTicks = optionalInt64(args, "fadeOutTicks", argContext);
        command.loopEnabled = optionalBool(args, "loopEnabled", argContext);
        command.loopTicks = optionalInt64(args, "loopTicks", argContext);
        return command;
    }
    if (op == "set_audio_clip") {
        core::SetAudioClipCommand command;
        command.clipId = requireString(args, "clipId", argContext);
        command.sourceId = optionalString(args, "sourceId", argContext);
        command.sourceOffsetTicks = optionalInt64(args, "sourceOffsetTicks", argContext);
        command.gain = optionalNumber(args, "gain", argContext);
        command.fadeInTicks = optionalInt64(args, "fadeInTicks", argContext);
        command.fadeOutTicks = optionalInt64(args, "fadeOutTicks", argContext);
        return command;
    }
    if (op == "set_clip_loop") {
        core::SetClipLoopCommand command;
        command.clipId = requireString(args, "clipId", argContext);
        command.loopEnabled = requireBool(args, "loopEnabled", argContext);
        command.loopTicks = requireInt64(args, "loopTicks", argContext);
        return command;
    }
    if (op == "add_effect") {
        core::AddEffectCommand command;
        command.trackId = requireString(args, "trackId", argContext);
        // kind stays a string here; unknown kinds are a value error reported by core::apply.
        command.kind = requireString(args, "kind", argContext);
        if (args.contains("parameters")) {
            const auto& parameters = requireArray(args, "parameters", argContext);
            command.parameters = parseEffectParameters(parameters, argContext + ".parameters");
        }
        return command;
    }
    if (op == "remove_effect") {
        return core::RemoveEffectCommand{requireString(args, "effectId", argContext)};
    }
    if (op == "set_effect_enabled") {
        core::SetEffectEnabledCommand command;
        command.effectId = requireString(args, "effectId", argContext);
        command.enabled = requireBool(args, "enabled", argContext);
        return command;
    }
    if (op == "set_effect_param") {
        core::SetEffectParamCommand command;
        command.effectId = requireString(args, "effectId", argContext);
        command.name = requireString(args, "name", argContext);
        command.value = requireNumber(args, "value", argContext);
        return command;
    }
    if (op == "move_effect") {
        core::MoveEffectCommand command;
        command.effectId = requireString(args, "effectId", argContext);
        command.index = requireInt(args, "index", argContext);
        return command;
    }
    // isKnownOp already rejected unknown ops, and every op except set_marker has returned
    // above (including the five effect ops), so this tail can only be set_marker.
    core::SetMarkerCommand command;
    command.markerId = requireString(args, "markerId", argContext);
    command.tick = optionalInt64(args, "tick", argContext);
    command.name = optionalString(args, "name", argContext);
    return command;
}

}  // namespace

CommandBatch CommandJson::parse(std::string_view json) {
    // nlohmann treats a raw 0x00 as end of input; RFC 8259 forbids unescaped control
    // characters, so reject any raw NUL before the parser runs (docs/data-models.md 17.6).
    if (json.find('\0') != std::string_view::npos) {
        fail("invalid JSON: raw NUL byte in input");
    }
    ordered_json root;
    try {
        root = ordered_json::parse(json.begin(), json.end());
    } catch (const nlohmann::json::exception& error) {
        fail(std::string("invalid JSON: ") + error.what());
    }
    if (!root.is_object()) fail("root must be an object");

    // schema must be exactly the integer 1; a float such as 1.0 is not accepted.
    if (!root.contains("schema")) fail("schema is required");
    const auto& schema = root.at("schema");
    if (!schema.is_number_integer()) fail("schema must be the integer 1");
    if (schema.is_number_unsigned()) {
        const auto raw = schema.get<std::uint64_t>();
        if (raw != static_cast<std::uint64_t>(kSchema)) fail("unsupported schema " + std::to_string(raw));
    } else {
        const auto raw = schema.get<std::int64_t>();
        if (raw != kSchema) fail("unsupported schema " + std::to_string(raw));
    }

    if (!root.contains("baseVersion")) fail("baseVersion is required");
    const auto& baseVersion = root.at("baseVersion");
    if (!baseVersion.is_number_integer()) fail("baseVersion must be an integer");
    std::uint64_t parsedBaseVersion = 0;
    if (baseVersion.is_number_unsigned()) {
        parsedBaseVersion = baseVersion.get<std::uint64_t>();
    } else {
        const auto raw = baseVersion.get<std::int64_t>();
        if (raw < 0) fail("baseVersion must not be negative");
        parsedBaseVersion = static_cast<std::uint64_t>(raw);
    }

    const std::string rootContext = "command file";
    const auto& commands = requireArray(root, "commands", rootContext);
    CommandBatch batch;
    batch.baseVersion = parsedBaseVersion;
    batch.commands.reserve(commands.size());
    for (std::size_t i = 0; i < commands.size(); ++i) {
        batch.commands.push_back(parseCommand(commands[i], "commands[" + std::to_string(i) + "]"));
    }
    return batch;
}

CommandBatch CommandJson::loadFile(const std::filesystem::path& path) {
    // Linux ifstream opens a directory and reads empty content; report it like a missing file.
    std::error_code ec;
    if (std::filesystem::is_directory(path, ec)) {
        throw CommandJsonError("Command JSON: cannot open file: " + pathToUtf8(path));
    }
    std::ifstream input(path, std::ios::binary);
    if (!input) throw CommandJsonError("Command JSON: cannot open file: " + pathToUtf8(path));
    std::string text((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    return parse(text);
}

}  // namespace daw::io
