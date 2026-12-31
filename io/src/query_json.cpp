#include "daw/io/query_json.hpp"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace daw::io {
namespace {

using nlohmann::ordered_json;

[[noreturn]] void fail(const std::string& message) {
    throw QueryJsonError("Query JSON: " + message);
}

// nlohmann emits doubles in shortest round-trip form, so values survive a re-parse.
ordered_json noteJson(const core::Note& note) {
    ordered_json json = ordered_json::object();
    json["id"] = note.id;
    json["pitch"] = note.pitch;
    json["velocity"] = note.velocity;
    json["channel"] = note.channel;
    json["startTick"] = note.startTick;
    json["durationTicks"] = note.durationTicks;
    return json;
}

ordered_json controlEventJson(const core::ControlEvent& event) {
    ordered_json json = ordered_json::object();
    json["id"] = event.id;
    json["tick"] = event.tick;
    json["type"] = core::controlEventTypeName(event.type);
    json["channel"] = event.channel;
    switch (event.type) {
        case core::ControlEventType::ControlChange:
        case core::ControlEventType::PolyPressure:
            json["number"] = event.number;
            json["value"] = event.value;
            break;
        case core::ControlEventType::ProgramChange:
            json["program"] = event.program;
            break;
        case core::ControlEventType::PitchBend:
        case core::ControlEventType::ChannelPressure:
            json["value"] = event.value;
            break;
    }
    return json;
}

ordered_json automationPointJson(const core::AutomationPoint& point) {
    ordered_json json = ordered_json::object();
    json["tick"] = point.tick;
    json["value"] = point.value;
    return json;
}

ordered_json automationLaneJson(const core::AutomationLane& lane) {
    ordered_json json = ordered_json::object();
    json["id"] = lane.id;
    json["parameter"] = lane.parameter;
    ordered_json points = ordered_json::array();
    for (const core::AutomationPoint& point : lane.points) points.push_back(automationPointJson(point));
    json["points"] = std::move(points);
    return json;
}

ordered_json clipJson(const core::Clip& clip) {
    ordered_json json = ordered_json::object();
    json["id"] = clip.id;
    json["startTick"] = clip.startTick;
    json["lengthTicks"] = clip.lengthTicks;
    ordered_json notes = ordered_json::array();
    for (const core::Note& note : clip.notes) notes.push_back(noteJson(note));
    json["notes"] = std::move(notes);
    ordered_json controls = ordered_json::array();
    for (const core::ControlEvent& event : clip.controlEvents) controls.push_back(controlEventJson(event));
    json["controlEvents"] = std::move(controls);
    json["kind"] = core::clipKindName(clip.kind);
    json["sourceId"] = clip.sourceId;
    json["sourceOffsetTicks"] = clip.sourceOffsetTicks;
    json["gain"] = clip.gain;
    json["fadeInTicks"] = clip.fadeInTicks;
    json["fadeOutTicks"] = clip.fadeOutTicks;
    json["loopEnabled"] = clip.loopEnabled;
    json["loopTicks"] = clip.loopTicks;
    return json;
}

ordered_json effectParameterJson(const core::EffectParameter& parameter) {
    ordered_json json = ordered_json::object();
    json["name"] = parameter.name;
    json["value"] = parameter.value;
    return json;
}

ordered_json effectJson(const core::Effect& effect) {
    ordered_json json = ordered_json::object();
    json["id"] = effect.id;
    json["kind"] = core::effectKindName(effect.kind);
    json["enabled"] = effect.enabled;
    ordered_json parameters = ordered_json::array();
    for (const core::EffectParameter& parameter : effect.parameters) {
        parameters.push_back(effectParameterJson(parameter));
    }
    json["parameters"] = std::move(parameters);
    return json;
}

ordered_json trackJson(const core::Track& track) {
    ordered_json json = ordered_json::object();
    json["id"] = track.id;
    json["name"] = track.name;
    json["channel"] = track.channel;
    json["gain"] = track.gain;
    json["pan"] = track.pan;
    json["mute"] = track.mute;
    json["solo"] = track.solo;
    json["route"] = track.route;
    ordered_json instrument = ordered_json::object();
    instrument["id"] = track.instrument.id;
    instrument["preset"] = track.instrument.preset;
    json["instrument"] = std::move(instrument);
    ordered_json effects = ordered_json::array();
    for (const core::Effect& effect : track.effects) effects.push_back(effectJson(effect));
    json["effects"] = std::move(effects);
    ordered_json clips = ordered_json::array();
    for (const core::Clip& clip : track.clips) clips.push_back(clipJson(clip));
    json["clips"] = std::move(clips);
    ordered_json automation = ordered_json::array();
    for (const core::AutomationLane& lane : track.automation) automation.push_back(automationLaneJson(lane));
    json["automation"] = std::move(automation);
    return json;
}

ordered_json markerJson(const core::Marker& marker) {
    ordered_json json = ordered_json::object();
    json["id"] = marker.id;
    json["tick"] = marker.tick;
    json["name"] = marker.name;
    return json;
}

ordered_json audioSourceJson(const core::AudioSource& source) {
    ordered_json json = ordered_json::object();
    json["id"] = source.id;
    json["path"] = source.path;
    json["sampleRate"] = source.sampleRate;
    json["channels"] = source.channels;
    json["frameCount"] = source.frameCount;
    return json;
}

ordered_json summaryJson(const core::ProjectSummary& summary) {
    ordered_json json = ordered_json::object();
    json["ppq"] = summary.ppq;
    json["tracks"] = summary.tracks;
    json["clips"] = summary.clips;
    json["notes"] = summary.notes;
    json["controlEvents"] = summary.controlEvents;
    return json;
}

ordered_json notesJson(const std::vector<core::Note>& notes) {
    ordered_json json = ordered_json::array();
    for (const core::Note& note : notes) json.push_back(noteJson(note));
    return json;
}

ordered_json controlEventsJson(const std::vector<core::ControlEvent>& events) {
    ordered_json json = ordered_json::array();
    for (const core::ControlEvent& event : events) json.push_back(controlEventJson(event));
    return json;
}

ordered_json automationJson(const std::vector<core::AutomationLane>& lanes) {
    ordered_json json = ordered_json::array();
    for (const core::AutomationLane& lane : lanes) json.push_back(automationLaneJson(lane));
    return json;
}

ordered_json tracksJson(const std::vector<core::Track>& tracks) {
    ordered_json json = ordered_json::array();
    for (const core::Track& track : tracks) json.push_back(trackJson(track));
    return json;
}

ordered_json markersJson(const std::vector<core::Marker>& items) {
    ordered_json json = ordered_json::array();
    for (const core::Marker& marker : items) json.push_back(markerJson(marker));
    return json;
}

ordered_json audioSourcesJson(const std::vector<core::AudioSource>& items) {
    ordered_json json = ordered_json::array();
    for (const core::AudioSource& source : items) json.push_back(audioSourceJson(source));
    return json;
}

ordered_json timelineJson(const core::TimelineView& timeline) {
    ordered_json json = ordered_json::object();
    ordered_json tempoMap = ordered_json::array();
    for (const core::TempoEvent& tempo : timeline.tempoMap) {
        ordered_json item = ordered_json::object();
        item["tick"] = tempo.tick;
        item["microsecondsPerQuarter"] = tempo.microsecondsPerQuarter;
        tempoMap.push_back(std::move(item));
    }
    json["tempoMap"] = std::move(tempoMap);
    ordered_json timeSignatures = ordered_json::array();
    for (const core::TimeSignatureEvent& signature : timeline.timeSignatures) {
        ordered_json item = ordered_json::object();
        item["tick"] = signature.tick;
        item["numerator"] = signature.numerator;
        item["denominator"] = signature.denominator;
        timeSignatures.push_back(std::move(item));
    }
    json["timeSignatures"] = std::move(timeSignatures);
    ordered_json keySignatures = ordered_json::array();
    for (const core::KeySignatureEvent& key : timeline.keySignatures) {
        ordered_json item = ordered_json::object();
        item["tick"] = key.tick;
        item["sharpsFlats"] = key.sharpsFlats;
        item["minor"] = key.minor;
        keySignatures.push_back(std::move(item));
    }
    json["keySignatures"] = std::move(keySignatures);
    return json;
}

// ---- daw.query parsing helpers (docs/data-models.md 11.1-11.3) ----

bool isKnownQueryOp(std::string_view op) {
    static constexpr std::string_view kOps[] = {
        "get_project_summary", "list_tracks", "get_track",
        "get_clip", "get_clip_notes", "get_clip_control_events",
        "get_track_automation", "get_timeline", "list_markers", "list_audio_sources",
    };
    for (const std::string_view known : kOps) {
        if (known == op) return true;
    }
    return false;
}

std::string requireString(const ordered_json& parent, const char* key,
                          const std::string& context) {
    if (!parent.contains(key)) fail(context + "." + key + " is required");
    const auto& value = parent.at(key);
    if (!value.is_string()) fail(context + "." + key + " must be a string");
    return value.get<std::string>();
}

std::string_view requireStringView(const ordered_json& parent, const char* key,
                                   const std::string& context) {
    if (!parent.contains(key)) fail(context + "." + key + " is required");
    const auto& value = parent.at(key);
    if (!value.is_string()) fail(context + "." + key + " must be a string");
    return value.get_ref<const std::string&>();
}

ordered_json runQuery(const core::Project& project, const ordered_json& query,
                      const std::string& context) {
    if (!query.is_object()) fail(context + " must be an object");
    const std::string op(requireStringView(query, "op", context));
    // Unknown op is reported before args are inspected, so a misspelled query is
    // diagnosed as such even when its args are also invalid.
    if (!isKnownQueryOp(op)) fail(context + ".op is an unknown query op: " + op);

    // Omitted args and {} are equivalent; present non-object args (including null) fail.
    ordered_json emptyArgs = ordered_json::object();
    if (query.contains("args") && !query.at("args").is_object()) {
        fail(context + ".args must be an object");
    }
    const ordered_json& args = query.contains("args") ? query.at("args") : emptyArgs;
    const std::string argContext = context + ".args";

    if (op == "get_project_summary") {
        return summaryJson(core::summarizeProject(project));
    }
    if (op == "list_tracks") {
        return tracksJson(core::listTracks(project));
    }
    if (op == "list_markers") {
        return markersJson(core::listMarkers(project));
    }
    if (op == "list_audio_sources") {
        return audioSourcesJson(core::listAudioSources(project));
    }
    if (op == "get_track") {
        const std::string trackId = requireString(args, "trackId", argContext);
        const auto track = core::findTrack(project, trackId);
        if (!track) fail("track '" + trackId + "' does not exist");
        return trackJson(*track);
    }
    if (op == "get_clip") {
        const std::string clipId = requireString(args, "clipId", argContext);
        const auto clip = core::findClip(project, clipId);
        if (!clip) fail("clip '" + clipId + "' does not exist");
        return clipJson(*clip);
    }
    if (op == "get_clip_notes") {
        const std::string clipId = requireString(args, "clipId", argContext);
        const auto notes = core::notesOfClip(project, clipId);
        if (!notes) fail("clip '" + clipId + "' does not exist");
        return notesJson(*notes);
    }
    if (op == "get_clip_control_events") {
        const std::string clipId = requireString(args, "clipId", argContext);
        const auto events = core::controlEventsOfClip(project, clipId);
        if (!events) fail("clip '" + clipId + "' does not exist");
        return controlEventsJson(*events);
    }
    if (op == "get_track_automation") {
        const std::string trackId = requireString(args, "trackId", argContext);
        const auto lanes = core::automationOfTrack(project, trackId);
        if (!lanes) fail("track '" + trackId + "' does not exist");
        return automationJson(*lanes);
    }
    // get_timeline
    return timelineJson(core::timelineOf(project));
}

}  // namespace

std::string QueryJson::showLine(const core::ProjectSummary& summary) {
    std::ostringstream out;
    out << "ppq=" << summary.ppq
        << " tracks=" << summary.tracks
        << " clips=" << summary.clips
        << " notes=" << summary.notes
        << " controlEvents=" << summary.controlEvents;
    return out.str();
}

std::string QueryJson::summary(const core::ProjectSummary& summary) {
    return summaryJson(summary).dump();
}

std::string QueryJson::notes(const std::vector<core::Note>& notes) {
    return notesJson(notes).dump();
}

std::string QueryJson::controlEvents(const std::vector<core::ControlEvent>& events) {
    return controlEventsJson(events).dump();
}

std::string QueryJson::track(const core::Track& track) {
    return trackJson(track).dump();
}

std::string QueryJson::tracks(const std::vector<core::Track>& tracks) {
    return tracksJson(tracks).dump();
}

std::string QueryJson::automation(const std::vector<core::AutomationLane>& lanes) {
    return automationJson(lanes).dump();
}

std::string QueryJson::markers(const std::vector<core::Marker>& items) {
    return markersJson(items).dump();
}

std::string QueryJson::audioSources(const std::vector<core::AudioSource>& items) {
    return audioSourcesJson(items).dump();
}

std::string QueryJson::clip(const core::Clip& clip) {
    return clipJson(clip).dump();
}

std::string QueryJson::timeline(const core::TimelineView& timeline) {
    return timelineJson(timeline).dump();
}

std::string QueryJson::run(const core::Project& project, std::string_view queryJson) {
    // nlohmann treats a raw 0x00 as end of input; RFC 8259 forbids unescaped control
    // characters, so reject any raw NUL before the parser runs (docs/data-models.md 17.6).
    if (queryJson.find('\0') != std::string_view::npos) {
        fail("invalid JSON: raw NUL byte in input");
    }
    ordered_json root;
    try {
        root = ordered_json::parse(queryJson.begin(), queryJson.end());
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
        if (raw != 1U) fail("unsupported schema " + std::to_string(raw));
    } else {
        const auto raw = schema.get<std::int64_t>();
        if (raw != 1) fail("unsupported schema " + std::to_string(raw));
    }

    if (!root.contains("queries")) fail("queries is required");
    const auto& queries = root.at("queries");
    if (!queries.is_array()) fail("queries must be an array");

    ordered_json results = ordered_json::array();
    for (std::size_t i = 0; i < queries.size(); ++i) {
        results.push_back(runQuery(project, queries[i], "queries[" + std::to_string(i) + "]"));
    }
    return results.dump();
}

}  // namespace daw::io
