#include "daw/io/query_json.hpp"

#include <nlohmann/json.hpp>

#include <sstream>
#include <string>
#include <vector>

namespace daw::io {
namespace {

using nlohmann::ordered_json;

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
    return json;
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

std::string QueryJson::notes(const std::vector<core::Note>& notes) {
    ordered_json json = ordered_json::array();
    for (const core::Note& note : notes) json.push_back(noteJson(note));
    return json.dump();
}

std::string QueryJson::controlEvents(const std::vector<core::ControlEvent>& events) {
    ordered_json json = ordered_json::array();
    for (const core::ControlEvent& event : events) json.push_back(controlEventJson(event));
    return json.dump();
}

std::string QueryJson::track(const core::Track& track) {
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
    ordered_json clips = ordered_json::array();
    for (const core::Clip& clip : track.clips) clips.push_back(clipJson(clip));
    json["clips"] = std::move(clips);
    ordered_json automation = ordered_json::array();
    for (const core::AutomationLane& lane : track.automation) automation.push_back(automationLaneJson(lane));
    json["automation"] = std::move(automation);
    return json.dump();
}

std::string QueryJson::clip(const core::Clip& clip) {
    return clipJson(clip).dump();
}

std::string QueryJson::timeline(const core::TimelineView& timeline) {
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
    return json.dump();
}

}  // namespace daw::io
