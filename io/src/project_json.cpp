#include "daw/io/project_json.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace daw::io {
namespace {

using nlohmann::ordered_json;

[[noreturn]] void fail(const std::string& message) {
    throw ProjectJsonError("Project JSON: " + message);
}

std::string pathToUtf8(const std::filesystem::path& path) {
    const std::u8string utf8 = path.u8string();
    return std::string(reinterpret_cast<const char*>(utf8.data()), utf8.size());
}

// ---- serialization ----

std::string quoteString(std::string_view value) {
    std::string out;
    out.reserve(value.size() + 2);
    out.push_back('"');
    for (const char ch : value) {
        const unsigned char byte = static_cast<unsigned char>(ch);
        switch (ch) {
            case '"':
                out += "\\\"";
                break;
            case '\\':
                out += "\\\\";
                break;
            case '\b':
                out += "\\b";
                break;
            case '\f':
                out += "\\f";
                break;
            case '\n':
                out += "\\n";
                break;
            case '\r':
                out += "\\r";
                break;
            case '\t':
                out += "\\t";
                break;
            default:
                if (byte < 0x20) {
                    static const char* kHex = "0123456789abcdef";
                    out += "\\u00";
                    out.push_back(kHex[(byte >> 4) & 0xF]);
                    out.push_back(kHex[byte & 0xF]);
                } else {
                    out.push_back(ch);
                }
                break;
        }
    }
    out.push_back('"');
    return out;
}

// Shortest round-trip form (nlohmann uses to_chars), so doubles survive serialize/parse exactly.
std::string formatNumber(double value) {
    return ordered_json(value).dump();
}

void writeNote(std::ostringstream& out, const core::Note& note) {
    out << "{ \"id\": " << quoteString(note.id)
        << ", \"pitch\": " << note.pitch
        << ", \"velocity\": " << note.velocity
        << ", \"channel\": " << note.channel
        << ", \"startTick\": " << note.startTick
        << ", \"durationTicks\": " << note.durationTicks << " }";
}

void writeControlEvent(std::ostringstream& out, const core::ControlEvent& event) {
    out << "{ \"id\": " << quoteString(event.id)
        << ", \"tick\": " << event.tick
        << ", \"type\": " << quoteString(core::controlEventTypeName(event.type))
        << ", \"channel\": " << event.channel;
    switch (event.type) {
        case core::ControlEventType::ControlChange:
        case core::ControlEventType::PolyPressure:
            out << ", \"number\": " << event.number
                << ", \"value\": " << event.value;
            break;
        case core::ControlEventType::ProgramChange:
            out << ", \"program\": " << event.program;
            break;
        case core::ControlEventType::PitchBend:
        case core::ControlEventType::ChannelPressure:
            out << ", \"value\": " << event.value;
            break;
    }
    out << " }";
}

void writeTimeline(std::ostringstream& out, const core::Project& project) {
    out << "  \"tempoMap\": [";
    for (std::size_t i = 0; i < project.tempoMap.size(); ++i) {
        const auto& tempo = project.tempoMap[i];
        out << (i == 0 ? "\n" : ",\n")
            << "    { \"tick\": " << tempo.tick
            << ", \"microsecondsPerQuarter\": " << tempo.microsecondsPerQuarter << " }";
    }
    out << "\n  ],\n";

    out << "  \"timeSignatures\": [";
    for (std::size_t i = 0; i < project.timeSignatures.size(); ++i) {
        const auto& signature = project.timeSignatures[i];
        out << (i == 0 ? "\n" : ",\n")
            << "    { \"tick\": " << signature.tick
            << ", \"numerator\": " << signature.numerator
            << ", \"denominator\": " << signature.denominator << " }";
    }
    out << "\n  ],\n";

    out << "  \"keySignatures\": [";
    for (std::size_t i = 0; i < project.keySignatures.size(); ++i) {
        const auto& key = project.keySignatures[i];
        out << (i == 0 ? "\n" : ",\n")
            << "    { \"tick\": " << key.tick
            << ", \"sharpsFlats\": " << key.sharpsFlats
            << ", \"minor\": " << (key.minor ? "true" : "false") << " }";
    }
    out << "\n  ],\n";
}

void writeMarker(std::ostringstream& out, const core::Marker& marker) {
    out << "{ \"id\": " << quoteString(marker.id)
        << ", \"tick\": " << marker.tick
        << ", \"name\": " << quoteString(marker.name) << " }";
}

void writeMarkers(std::ostringstream& out, const std::vector<core::Marker>& markers) {
    out << "  \"markers\": [";
    for (std::size_t i = 0; i < markers.size(); ++i) {
        out << (i == 0 ? "\n" : ",\n") << "    ";
        writeMarker(out, markers[i]);
    }
    out << "\n  ],\n";
}

void writeAudioSource(std::ostringstream& out, const core::AudioSource& source) {
    out << "{ \"id\": " << quoteString(source.id)
        << ", \"path\": " << quoteString(source.path)
        << ", \"sampleRate\": " << source.sampleRate
        << ", \"channels\": " << source.channels
        << ", \"frameCount\": " << source.frameCount << " }";
}

void writeAudioSources(std::ostringstream& out, const std::vector<core::AudioSource>& sources) {
    out << "  \"audioSources\": [";
    for (std::size_t i = 0; i < sources.size(); ++i) {
        out << (i == 0 ? "\n" : ",\n") << "    ";
        writeAudioSource(out, sources[i]);
    }
    out << "\n  ],\n";
}

void writeClip(std::ostringstream& out, const core::Clip& clip) {
    out << "        {\n";
    out << "          \"id\": " << quoteString(clip.id) << ",\n";
    out << "          \"startTick\": " << clip.startTick << ",\n";
    out << "          \"lengthTicks\": " << clip.lengthTicks << ",\n";
    if (clip.notes.empty()) {
        out << "          \"notes\": [],\n";
    } else {
        out << "          \"notes\": [";
        for (std::size_t ni = 0; ni < clip.notes.size(); ++ni) {
            out << (ni == 0 ? "\n" : ",\n") << "            ";
            writeNote(out, clip.notes[ni]);
        }
        out << "\n          ],\n";
    }
    if (clip.controlEvents.empty()) {
        out << "          \"controlEvents\": [],\n";
    } else {
        out << "          \"controlEvents\": [";
        for (std::size_t ei = 0; ei < clip.controlEvents.size(); ++ei) {
            out << (ei == 0 ? "\n" : ",\n") << "            ";
            writeControlEvent(out, clip.controlEvents[ei]);
        }
        out << "\n          ],\n";
    }
    out << "          \"kind\": " << quoteString(core::clipKindName(clip.kind)) << ",\n";
    out << "          \"sourceId\": " << quoteString(clip.sourceId) << ",\n";
    out << "          \"sourceOffsetTicks\": " << clip.sourceOffsetTicks << ",\n";
    out << "          \"gain\": " << formatNumber(clip.gain) << ",\n";
    out << "          \"fadeInTicks\": " << clip.fadeInTicks << ",\n";
    out << "          \"fadeOutTicks\": " << clip.fadeOutTicks << ",\n";
    out << "          \"loopEnabled\": " << (clip.loopEnabled ? "true" : "false") << ",\n";
    out << "          \"loopTicks\": " << clip.loopTicks << "\n";
    out << "        }";
}

void writeAutomationLane(std::ostringstream& out, const core::AutomationLane& lane) {
    out << "        {\n";
    out << "          \"id\": " << quoteString(lane.id) << ",\n";
    out << "          \"parameter\": " << quoteString(lane.parameter) << ",\n";
    if (lane.points.empty()) {
        out << "          \"points\": []\n";
    } else {
        out << "          \"points\": [";
        for (std::size_t pi = 0; pi < lane.points.size(); ++pi) {
            out << (pi == 0 ? "\n" : ",\n")
                << "            { \"tick\": " << lane.points[pi].tick
                << ", \"value\": " << formatNumber(lane.points[pi].value) << " }";
        }
        out << "\n          ]\n";
    }
    out << "        }";
}

void writeEffect(std::ostringstream& out, const core::Effect& effect) {
    out << "        {\n";
    out << "          \"id\": " << quoteString(effect.id) << ",\n";
    out << "          \"kind\": " << quoteString(core::effectKindName(effect.kind)) << ",\n";
    out << "          \"enabled\": " << (effect.enabled ? "true" : "false") << ",\n";
    if (effect.parameters.empty()) {
        out << "          \"parameters\": []\n";
    } else {
        out << "          \"parameters\": [";
        for (std::size_t pi = 0; pi < effect.parameters.size(); ++pi) {
            out << (pi == 0 ? "\n" : ",\n")
                << "            { \"name\": " << quoteString(effect.parameters[pi].name)
                << ", \"value\": " << formatNumber(effect.parameters[pi].value) << " }";
        }
        out << "\n          ]\n";
    }
    out << "        }";
}

void writeTrack(std::ostringstream& out, const core::Track& track) {
    out << "    {\n";
    out << "      \"id\": " << quoteString(track.id) << ",\n";
    out << "      \"name\": " << quoteString(track.name) << ",\n";
    out << "      \"channel\": " << track.channel << ",\n";
    out << "      \"gain\": " << formatNumber(track.gain) << ",\n";
    out << "      \"pan\": " << formatNumber(track.pan) << ",\n";
    out << "      \"mute\": " << (track.mute ? "true" : "false") << ",\n";
    out << "      \"solo\": " << (track.solo ? "true" : "false") << ",\n";
    out << "      \"route\": " << quoteString(track.route) << ",\n";
    out << "      \"instrument\": { \"id\": " << quoteString(track.instrument.id)
        << ", \"preset\": " << quoteString(track.instrument.preset) << " },\n";
    // Always written, in chain order (never sorted): the array order is the insert order.
    if (track.effects.empty()) {
        out << "      \"effects\": [],\n";
    } else {
        out << "      \"effects\": [";
        for (std::size_t ei = 0; ei < track.effects.size(); ++ei) {
            out << (ei == 0 ? "\n" : ",\n");
            writeEffect(out, track.effects[ei]);
        }
        out << "\n      ],\n";
    }
    if (track.clips.empty()) {
        out << "      \"clips\": [],\n";
    } else {
        out << "      \"clips\": [";
        for (std::size_t ci = 0; ci < track.clips.size(); ++ci) {
            out << (ci == 0 ? "\n" : ",\n");
            writeClip(out, track.clips[ci]);
        }
        out << "\n      ],\n";
    }
    if (track.automation.empty()) {
        out << "      \"automation\": []\n";
    } else {
        out << "      \"automation\": [";
        for (std::size_t ai = 0; ai < track.automation.size(); ++ai) {
            out << (ai == 0 ? "\n" : ",\n");
            writeAutomationLane(out, track.automation[ai]);
        }
        out << "\n      ]\n";
    }
    out << "    }";
}

std::string formatProject(const core::Project& project) {
    std::ostringstream out;
    out << "{\n";
    out << "  \"format\": " << quoteString(ProjectJson::kFormat) << ",\n";
    out << "  \"version\": " << ProjectJson::kVersion << ",\n";
    out << "  \"ppq\": " << project.ppq << ",\n";
    out << "  \"nextId\": " << project.nextId << ",\n";
    writeTimeline(out, project);
    writeMarkers(out, project.markers);
    writeAudioSources(out, project.audioSources);

    if (project.tracks.empty()) {
        out << "  \"tracks\": []\n";
    } else {
        out << "  \"tracks\": [";
        for (std::size_t ti = 0; ti < project.tracks.size(); ++ti) {
            out << (ti == 0 ? "\n" : ",\n");
            writeTrack(out, project.tracks[ti]);
        }
        out << "\n  ]\n";
    }
    out << "}\n";
    return out.str();
}

// ---- shared parse helpers ----

int requireInt(const ordered_json& parent, const char* key, const std::string& context) {
    const auto it = parent.find(key);
    if (it == parent.end() || !it->is_number_integer()) {
        fail(context + "." + key + " must be an integer");
    }
    if (it->is_number_unsigned()) {
        const auto raw = it->get<std::uint64_t>();
        if (raw > static_cast<std::uint64_t>(std::numeric_limits<int>::max())) {
            fail(context + "." + key + " is out of range");
        }
        return static_cast<int>(raw);
    }
    const auto raw = it->get<std::int64_t>();
    if (raw < std::numeric_limits<int>::min() || raw > std::numeric_limits<int>::max()) {
        fail(context + "." + key + " is out of range");
    }
    return static_cast<int>(raw);
}

std::uint64_t requireUnsigned(const ordered_json& parent, const char* key, const std::string& context) {
    const auto it = parent.find(key);
    if (it == parent.end() || !it->is_number_integer()) {
        fail(context + "." + key + " must be an integer");
    }
    if (it->is_number_unsigned()) return it->get<std::uint64_t>();
    const auto raw = it->get<std::int64_t>();
    if (raw < 0) fail(context + "." + key + " must not be negative");
    return static_cast<std::uint64_t>(raw);
}

core::Tick requireTick(const ordered_json& parent, const char* key, const std::string& context) {
    const auto it = parent.find(key);
    if (it == parent.end() || !it->is_number_integer()) {
        fail(context + "." + key + " must be an integer tick");
    }
    if (it->is_number_unsigned()) {
        const auto raw = it->get<std::uint64_t>();
        if (raw > static_cast<std::uint64_t>(core::kMaxTick)) {
            fail(context + "." + key + " is out of range");
        }
        return static_cast<core::Tick>(raw);
    }
    const auto raw = it->get<std::int64_t>();
    if (raw < 0 || raw > core::kMaxTick) fail(context + "." + key + " is out of range");
    return static_cast<core::Tick>(raw);
}

double requireFiniteNumber(const ordered_json& parent, const char* key, const std::string& context) {
    const auto it = parent.find(key);
    if (it == parent.end() || !it->is_number()) {
        fail(context + "." + key + " must be a number");
    }
    const double value = it->get<double>();
    if (!std::isfinite(value)) fail(context + "." + key + " must be a finite number");
    return value;
}

std::string requireString(const ordered_json& parent, const char* key, const std::string& context) {
    const auto it = parent.find(key);
    if (it == parent.end() || !it->is_string()) {
        fail(context + "." + key + " must be a string");
    }
    return it->get<std::string>();
}

bool requireBool(const ordered_json& parent, const char* key, const std::string& context) {
    const auto it = parent.find(key);
    if (it == parent.end() || !it->is_boolean()) {
        fail(context + "." + key + " must be a boolean");
    }
    return it->get<bool>();
}

const ordered_json& requireArray(
    const ordered_json& parent,
    const char* key,
    const std::string& context) {
    const auto it = parent.find(key);
    if (it == parent.end() || !it->is_array()) {
        fail(context + "." + key + " must be an array");
    }
    return *it;
}

void parseTimeline(const ordered_json& root, core::Project& project) {
    const std::string context = "project";
    const auto& tempos = requireArray(root, "tempoMap", context);
    if (tempos.empty()) fail("tempoMap must not be empty");
    for (std::size_t i = 0; i < tempos.size(); ++i) {
        const std::string itemContext = "tempoMap[" + std::to_string(i) + "]";
        if (!tempos[i].is_object()) fail(itemContext + " must be an object");
        core::TempoEvent tempo;
        tempo.tick = requireTick(tempos[i], "tick", itemContext);
        tempo.microsecondsPerQuarter = requireInt(tempos[i], "microsecondsPerQuarter", itemContext);
        project.tempoMap.push_back(tempo);
    }

    const auto& signatures = requireArray(root, "timeSignatures", context);
    if (signatures.empty()) fail("timeSignatures must not be empty");
    for (std::size_t i = 0; i < signatures.size(); ++i) {
        const std::string itemContext = "timeSignatures[" + std::to_string(i) + "]";
        if (!signatures[i].is_object()) fail(itemContext + " must be an object");
        core::TimeSignatureEvent signature;
        signature.tick = requireTick(signatures[i], "tick", itemContext);
        signature.numerator = requireInt(signatures[i], "numerator", itemContext);
        signature.denominator = requireInt(signatures[i], "denominator", itemContext);
        project.timeSignatures.push_back(signature);
    }

    const auto keyIt = root.find("keySignatures");
    if (keyIt != root.end()) {
        if (!keyIt->is_array()) fail("project.keySignatures must be an array");
        for (std::size_t i = 0; i < keyIt->size(); ++i) {
            const std::string itemContext = "keySignatures[" + std::to_string(i) + "]";
            const auto& item = (*keyIt)[i];
            if (!item.is_object()) fail(itemContext + " must be an object");
            core::KeySignatureEvent key;
            key.tick = requireTick(item, "tick", itemContext);
            key.sharpsFlats = requireInt(item, "sharpsFlats", itemContext);
            key.minor = requireBool(item, "minor", itemContext);
            project.keySignatures.push_back(key);
        }
    }
}

// ---- v2 parsing ----

core::Note parseV2Note(const ordered_json& json, const std::string& context) {
    if (!json.is_object()) fail(context + " must be an object");
    core::Note note;
    note.id = requireString(json, "id", context);
    note.pitch = requireInt(json, "pitch", context);
    note.velocity = requireInt(json, "velocity", context);
    note.channel = requireInt(json, "channel", context);
    note.startTick = requireTick(json, "startTick", context);
    note.durationTicks = requireTick(json, "durationTicks", context);
    return note;
}

core::ControlEvent parseV2ControlEvent(const ordered_json& json, const std::string& context) {
    if (!json.is_object()) fail(context + " must be an object");
    core::ControlEvent event;
    event.id = requireString(json, "id", context);
    event.tick = requireTick(json, "tick", context);
    const std::string type = requireString(json, "type", context);
    const auto parsedType = core::parseControlEventType(type);
    if (!parsedType) fail(context + ".type is not a known event type: " + type);
    event.type = *parsedType;
    event.channel = requireInt(json, "channel", context);

    switch (event.type) {
        case core::ControlEventType::ControlChange:
            event.number = requireInt(json, "number", context);
            event.value = requireInt(json, "value", context);
            break;
        case core::ControlEventType::ProgramChange:
            event.program = requireInt(json, "program", context);
            break;
        case core::ControlEventType::PitchBend:
            event.value = requireInt(json, "value", context);
            break;
        case core::ControlEventType::PolyPressure:
            event.number = requireInt(json, "number", context);
            event.value = requireInt(json, "value", context);
            break;
        case core::ControlEventType::ChannelPressure:
            event.value = requireInt(json, "value", context);
            break;
    }
    return event;
}

// v2/v3 rules read only the five original keys; v4 additionally reads the audio fields
// (docs/data-models.md 14.2). New fields are optional and default to the midi clip defaults.
core::Clip parseClip(const ordered_json& json, const std::string& context, bool v4Fields) {
    if (!json.is_object()) fail(context + " must be an object");
    core::Clip clip;
    clip.id = requireString(json, "id", context);
    clip.startTick = requireTick(json, "startTick", context);
    clip.lengthTicks = requireTick(json, "lengthTicks", context);
    const auto& notes = requireArray(json, "notes", context);
    for (std::size_t i = 0; i < notes.size(); ++i) {
        clip.notes.push_back(parseV2Note(notes[i], context + ".notes[" + std::to_string(i) + "]"));
    }
    const auto& controls = requireArray(json, "controlEvents", context);
    for (std::size_t i = 0; i < controls.size(); ++i) {
        clip.controlEvents.push_back(
            parseV2ControlEvent(controls[i], context + ".controlEvents[" + std::to_string(i) + "]"));
    }
    if (!v4Fields) return clip;

    const auto kindIt = json.find("kind");
    if (kindIt != json.end()) {
        const auto parsedKind = kindIt->is_string()
                                    ? core::parseClipKind(kindIt->get<std::string>())
                                    : std::nullopt;
        if (!parsedKind) fail(context + ".kind must be \"midi\" or \"audio\"");
        clip.kind = *parsedKind;
    }
    if (json.contains("sourceId")) clip.sourceId = requireString(json, "sourceId", context);
    if (json.contains("sourceOffsetTicks")) {
        clip.sourceOffsetTicks = requireTick(json, "sourceOffsetTicks", context);
    }
    if (json.contains("gain")) clip.gain = requireFiniteNumber(json, "gain", context);
    if (json.contains("fadeInTicks")) clip.fadeInTicks = requireTick(json, "fadeInTicks", context);
    if (json.contains("fadeOutTicks")) clip.fadeOutTicks = requireTick(json, "fadeOutTicks", context);
    if (json.contains("loopEnabled")) clip.loopEnabled = requireBool(json, "loopEnabled", context);
    if (json.contains("loopTicks")) clip.loopTicks = requireTick(json, "loopTicks", context);
    return clip;
}

core::AutomationLane parseV2AutomationLane(const ordered_json& json, const std::string& context) {
    if (!json.is_object()) fail(context + " must be an object");
    core::AutomationLane lane;
    lane.id = requireString(json, "id", context);
    lane.parameter = requireString(json, "parameter", context);
    const auto& points = requireArray(json, "points", context);
    for (std::size_t i = 0; i < points.size(); ++i) {
        const std::string pointContext = context + ".points[" + std::to_string(i) + "]";
        if (!points[i].is_object()) fail(pointContext + " must be an object");
        core::AutomationPoint point;
        point.tick = requireTick(points[i], "tick", pointContext);
        point.value = requireFiniteNumber(points[i], "value", pointContext);
        lane.points.push_back(point);
    }
    return lane;
}

// v5 only (docs/data-models.md 15.4): the field set is fixed, unknown fields are ignored and
// ID/parameter-set rules are left to the single validateProject call after parsing.
core::Effect parseV5Effect(const ordered_json& json, const std::string& context) {
    if (!json.is_object()) fail(context + " must be an object");
    core::Effect effect;
    effect.id = requireString(json, "id", context);
    const std::string kind = requireString(json, "kind", context);
    const auto parsedKind = core::parseEffectKind(kind);
    if (!parsedKind) fail(context + ".kind is not a known effect kind: " + kind);
    effect.kind = *parsedKind;
    effect.enabled = requireBool(json, "enabled", context);
    const auto& parameters = requireArray(json, "parameters", context);
    for (std::size_t pi = 0; pi < parameters.size(); ++pi) {
        const std::string parameterContext = context + ".parameters[" + std::to_string(pi) + "]";
        const auto& item = parameters[pi];
        if (!item.is_object()) fail(parameterContext + " must be an object");
        core::EffectParameter parameter;
        parameter.name = requireString(item, "name", parameterContext);
        parameter.value = requireFiniteNumber(item, "value", parameterContext);
        effect.parameters.push_back(std::move(parameter));
    }
    return effect;
}

core::Track parseV2Track(const ordered_json& json, const std::string& context, bool v4Fields,
                         bool v5Fields) {
    if (!json.is_object()) fail(context + " must be an object");
    core::Track track;
    track.id = requireString(json, "id", context);
    track.name = requireString(json, "name", context);
    track.channel = requireInt(json, "channel", context);
    track.gain = requireFiniteNumber(json, "gain", context);
    track.pan = requireFiniteNumber(json, "pan", context);
    track.mute = requireBool(json, "mute", context);
    track.solo = requireBool(json, "solo", context);
    track.route = requireString(json, "route", context);
    const auto instrumentIt = json.find("instrument");
    if (instrumentIt == json.end() || !instrumentIt->is_object()) {
        fail(context + ".instrument must be an object");
    }
    track.instrument.id = requireString(*instrumentIt, "id", context + ".instrument");
    track.instrument.preset = requireString(*instrumentIt, "preset", context + ".instrument");

    // v1-v4 documents never read effects; a stray field there is dropped as unknown.
    if (v5Fields) {
        const auto effectsIt = json.find("effects");
        if (effectsIt != json.end()) {
            if (!effectsIt->is_array()) fail(context + ".effects must be an array");
            for (std::size_t ei = 0; ei < effectsIt->size(); ++ei) {
                track.effects.push_back(parseV5Effect(
                    (*effectsIt)[ei], context + ".effects[" + std::to_string(ei) + "]"));
            }
        }
    }

    const auto& clips = requireArray(json, "clips", context);
    for (std::size_t i = 0; i < clips.size(); ++i) {
        track.clips.push_back(
            parseClip(clips[i], context + ".clips[" + std::to_string(i) + "]", v4Fields));
    }
    const auto& automation = requireArray(json, "automation", context);
    for (std::size_t i = 0; i < automation.size(); ++i) {
        track.automation.push_back(parseV2AutomationLane(
            automation[i], context + ".automation[" + std::to_string(i) + "]"));
    }
    return track;
}

// v2 rules only (docs/data-models.md 8.4): `markers` is not a v2 field, so when present it
// is ignored like any other unknown field and the returned project has no markers.
// Validation is deferred to the caller so v4 can read `audioSources` before validating.
core::Project parseCurrentV2(const ordered_json& root, bool v4Fields, bool v5Fields) {
    const std::string context = "project";
    core::Project project;
    const int ppq = requireInt(root, "ppq", context);
    if (ppq != core::kProjectPpq) fail("unsupported ppq " + std::to_string(ppq));
    project.ppq = ppq;
    // Sequences are bounded by kMaxIdSequence so every allocated ID stays parsable.
    const std::uint64_t nextId = requireUnsigned(root, "nextId", context);
    if (nextId < 1 || nextId > core::kMaxIdSequence) fail("nextId is out of range");
    project.nextId = nextId;

    parseTimeline(root, project);

    const auto& tracks = requireArray(root, "tracks", context);
    for (std::size_t i = 0; i < tracks.size(); ++i) {
        project.tracks.push_back(
            parseV2Track(tracks[i], "tracks[" + std::to_string(i) + "]", v4Fields, v5Fields));
    }
    return project;
}

// Markers are parsed after tracks so track errors are reported first.
void parseMarkers(const ordered_json& root, core::Project& project) {
    const auto markersIt = root.find("markers");
    if (markersIt == root.end()) return;
    if (!markersIt->is_array()) fail("project.markers must be an array");
    for (std::size_t i = 0; i < markersIt->size(); ++i) {
        const std::string itemContext = "markers[" + std::to_string(i) + "]";
        const auto& item = (*markersIt)[i];
        if (!item.is_object()) fail(itemContext + " must be an object");
        core::Marker marker;
        marker.id = requireString(item, "id", itemContext);
        marker.tick = requireTick(item, "tick", itemContext);
        marker.name = requireString(item, "name", itemContext);
        project.markers.push_back(std::move(marker));
    }
}

void parseAudioSources(const ordered_json& root, core::Project& project) {
    const auto sourcesIt = root.find("audioSources");
    if (sourcesIt == root.end()) return;
    if (!sourcesIt->is_array()) fail("project.audioSources must be an array");
    for (std::size_t i = 0; i < sourcesIt->size(); ++i) {
        const std::string itemContext = "audioSources[" + std::to_string(i) + "]";
        const auto& item = (*sourcesIt)[i];
        if (!item.is_object()) fail(itemContext + " must be an object");
        core::AudioSource source;
        source.id = requireString(item, "id", itemContext);
        source.path = requireString(item, "path", itemContext);
        source.sampleRate = requireInt(item, "sampleRate", itemContext);
        source.channels = requireInt(item, "channels", itemContext);
        source.frameCount = requireUnsigned(item, "frameCount", itemContext);
        project.audioSources.push_back(std::move(source));
    }
}

void validateOrFail(const core::Project& project) {
    const auto issues = core::validateProject(project);
    if (!issues.empty()) fail(issues.front());
}

core::Project parseV2(const ordered_json& root) {
    core::Project project = parseCurrentV2(root, false, false);
    validateOrFail(project);
    return project;
}

// v3 is v2 plus the optional `markers` array (docs/data-models.md 13.2).
core::Project parseV3(const ordered_json& root) {
    core::Project project = parseCurrentV2(root, false, false);
    parseMarkers(root, project);
    validateOrFail(project);
    return project;
}

// v4 is v3 plus the optional `audioSources` array and the clip audio fields
// (docs/data-models.md 14.2). Everything is parsed before the single validation, so an audio
// clip's source reference is resolved against the fully read source table.
core::Project parseV4(const ordered_json& root) {
    core::Project project = parseCurrentV2(root, true, false);
    parseMarkers(root, project);
    parseAudioSources(root, project);
    validateOrFail(project);
    return project;
}

// v5 is v4 plus per-track `effects` (docs/data-models.md 15.4); the single validation runs
// after everything is parsed so effect references and IDs are checked against the whole file.
core::Project parseV5(const ordered_json& root) {
    core::Project project = parseCurrentV2(root, true, true);
    parseMarkers(root, project);
    parseAudioSources(root, project);
    validateOrFail(project);
    return project;
}

// ---- v1 parsing and migration ----

core::Note parseV1Note(const ordered_json& json, const std::string& context) {
    if (!json.is_object()) fail(context + " must be an object");
    core::Note note;
    note.pitch = requireInt(json, "pitch", context);
    note.velocity = requireInt(json, "velocity", context);
    note.channel = requireInt(json, "channel", context);
    note.startTick = requireTick(json, "startTick", context);
    note.durationTicks = requireTick(json, "durationTicks", context);
    if (note.pitch < 0 || note.pitch > 127) fail(context + ".pitch is out of range");
    if (note.velocity < 1 || note.velocity > 127) fail(context + ".velocity is out of range");
    if (note.channel < 0 || note.channel > 15) fail(context + ".channel is out of range");
    if (note.durationTicks > core::kMaxTick - note.startTick) fail(context + " end tick is out of range");
    return note;
}

core::ControlEvent parseV1ControlEvent(const ordered_json& json, const std::string& context) {
    if (!json.is_object()) fail(context + " must be an object");
    core::ControlEvent event;
    event.tick = requireTick(json, "tick", context);
    const std::string type = requireString(json, "type", context);
    const auto parsedType = core::parseControlEventType(type);
    if (!parsedType) fail(context + ".type is not a known event type: " + type);
    event.type = *parsedType;
    event.channel = requireInt(json, "channel", context);
    if (event.channel < 0 || event.channel > 15) fail(context + ".channel is out of range");
    switch (event.type) {
        case core::ControlEventType::ControlChange:
            event.number = requireInt(json, "number", context);
            event.value = requireInt(json, "value", context);
            if (event.number < 0 || event.number > 127) fail(context + ".number is out of range");
            if (event.value < 0 || event.value > 127) fail(context + ".value is out of range");
            break;
        case core::ControlEventType::ProgramChange:
            event.program = requireInt(json, "program", context);
            if (event.program < 0 || event.program > 127) fail(context + ".program is out of range");
            break;
        case core::ControlEventType::PitchBend:
            event.value = requireInt(json, "value", context);
            if (event.value < 0 || event.value > 16383) fail(context + ".value is out of range");
            break;
        case core::ControlEventType::PolyPressure:
            event.number = requireInt(json, "number", context);
            event.value = requireInt(json, "value", context);
            if (event.number < 0 || event.number > 127) fail(context + ".number is out of range");
            if (event.value < 0 || event.value > 127) fail(context + ".value is out of range");
            break;
        case core::ControlEventType::ChannelPressure:
            event.value = requireInt(json, "value", context);
            if (event.value < 0 || event.value > 127) fail(context + ".value is out of range");
            break;
    }
    return event;
}

// v1 events sit on the absolute timeline; the migrated clip starts at the earliest one.
core::Project migrateV1(const ordered_json& root) {
    const std::string context = "project";
    core::Project project;
    const int ppq = requireInt(root, "ppq", context);
    if (ppq != core::kProjectPpq) fail("unsupported ppq " + std::to_string(ppq));
    project.ppq = ppq;

    parseTimeline(root, project);

    const auto& tracks = requireArray(root, "tracks", context);
    for (std::size_t ti = 0; ti < tracks.size(); ++ti) {
        const std::string trackContext = "tracks[" + std::to_string(ti) + "]";
        const auto& trackJson = tracks[ti];
        if (!trackJson.is_object()) fail(trackContext + " must be an object");

        core::Track track;
        track.name = requireString(trackJson, "name", trackContext);
        if (track.name.empty()) fail(trackContext + ".name must not be empty");

        std::vector<core::Note> notes;
        const auto& noteJson = requireArray(trackJson, "notes", trackContext);
        for (std::size_t ni = 0; ni < noteJson.size(); ++ni) {
            notes.push_back(parseV1Note(noteJson[ni], trackContext + ".notes[" + std::to_string(ni) + "]"));
        }
        std::vector<core::ControlEvent> controls;
        const auto& controlJson = requireArray(trackJson, "controlEvents", trackContext);
        for (std::size_t ei = 0; ei < controlJson.size(); ++ei) {
            controls.push_back(parseV1ControlEvent(
                controlJson[ei], trackContext + ".controlEvents[" + std::to_string(ei) + "]"));
        }
        if (notes.empty() && controls.empty()) {
            fail(trackContext + " must contain at least one note or control event");
        }
        core::sortNotes(notes);
        core::sortControlEvents(controls);

        std::int64_t clipStart = core::kMaxTick;
        std::int64_t contentEnd = 0;
        for (const auto& note : notes) {
            clipStart = std::min(clipStart, note.startTick);
            contentEnd = std::max(contentEnd, note.startTick + note.durationTicks);
        }
        for (const auto& control : controls) {
            clipStart = std::min(clipStart, control.tick);
            // Each control event occupies [tick, tick + 1) so it stays inside the half-open clip window.
            contentEnd = std::max(contentEnd, control.tick + 1);
        }
        std::int64_t lengthTicks = contentEnd - clipStart;
        if (lengthTicks == 0) lengthTicks = 1;
        lengthTicks = std::min(lengthTicks, core::kMaxTick - clipStart);

        track.id = core::allocateId(project, core::IdKind::Track);
        core::Clip clip;
        clip.id = core::allocateId(project, core::IdKind::Clip);
        clip.startTick = clipStart;
        clip.lengthTicks = lengthTicks;
        for (auto& note : notes) {
            note.id = core::allocateId(project, core::IdKind::Note);
            note.startTick -= clipStart;
            clip.notes.push_back(std::move(note));
        }
        for (auto& control : controls) {
            control.id = core::allocateId(project, core::IdKind::ControlEvent);
            control.tick -= clipStart;
            clip.controlEvents.push_back(std::move(control));
        }
        track.clips.push_back(std::move(clip));
        project.tracks.push_back(std::move(track));
    }

    core::sortProject(project);
    validateOrFail(project);
    return project;
}

}  // namespace

std::string ProjectJson::serialize(const core::Project& project) {
    const auto issues = core::validateProject(project);
    if (!issues.empty()) fail(issues.front());
    return formatProject(project);
}

std::vector<std::uint8_t> ProjectJson::toBytes(const core::Project& project) {
    const std::string text = serialize(project);
    return std::vector<std::uint8_t>(text.begin(), text.end());
}

LoadResult ProjectJson::read(std::string_view json) {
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

    if (requireString(root, "format", "project") != kFormat) fail("unsupported format");
    const int version = requireInt(root, "version", "project");
    if (version == 1) {
        LoadResult result;
        result.project = migrateV1(root);
        result.sourceVersion = 1;
        return result;
    }
    if (version == 2) {
        LoadResult result;
        result.project = parseV2(root);
        result.sourceVersion = 2;
        return result;
    }
    if (version == 3) {
        LoadResult result;
        result.project = parseV3(root);
        result.sourceVersion = 3;
        return result;
    }
    if (version == 4) {
        LoadResult result;
        result.project = parseV4(root);
        // Explicit: kVersion is 5, so defaulting to it would misreport v4 inputs.
        result.sourceVersion = 4;
        return result;
    }
    if (version == 5) {
        LoadResult result;
        result.project = parseV5(root);
        result.sourceVersion = kVersion;
        return result;
    }
    fail("unsupported version " + std::to_string(version));
}

core::Project ProjectJson::deserialize(std::string_view json) {
    return read(json).project;
}

core::Project ProjectJson::fromBytes(std::span<const std::uint8_t> bytes) {
    // One view path into read() so validation, raw-NUL and error messages stay identical.
    const std::string_view view = bytes.empty()
        ? std::string_view{}
        : std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    return read(view).project;
}

void ProjectJson::save(const core::Project& project, const std::filesystem::path& path) {
    const std::string text = serialize(project);

    // Check the target before creating a temp file: a directory target must stay untouched,
    // and the replace step must never delete the old target.
    std::error_code ec;
    if (std::filesystem::is_directory(path, ec)) {
        fail("output path is a directory: " + pathToUtf8(path));
    }

    // Exclusive-create a unique sibling temp file so a user's own <target>.tmp is never
    // truncated and concurrent writers do not share a name (docs/data-models.md 17.1).
    std::filesystem::path tempPath;
    std::FILE* file = nullptr;
    for (int attempt = 1; attempt <= 32; ++attempt) {
        std::filesystem::path tempName = path.filename();
        tempName += ".";
        tempName += std::to_string(attempt);
        tempName += ".tmp";
        tempPath = path.parent_path() / tempName;
#ifdef _WIN32
        file = _wfopen(tempPath.c_str(), L"wbx");
#else
        file = std::fopen(tempPath.c_str(), "wbx");
#endif
        if (file != nullptr) break;
    }
    if (file == nullptr) fail("cannot open output file: " + pathToUtf8(tempPath));

    bool wrote = std::fwrite(text.data(), 1, text.size(), file) == text.size();
    if (wrote && std::fflush(file) != 0) wrote = false;
    if (std::fclose(file) != 0) wrote = false;
    if (!wrote) {
        std::error_code ignored;
        std::filesystem::remove(tempPath, ignored);
        fail("failed to write output file: " + pathToUtf8(tempPath));
    }

    std::error_code error;
    std::filesystem::rename(tempPath, path, error);
    if (error) {
        // Remove only this call's temp file; the previous target stays in place.
        std::error_code ignored;
        std::filesystem::remove(tempPath, ignored);
        std::error_code typeError;
        if (std::filesystem::is_directory(path, typeError)) {
            fail("output path is a directory: " + pathToUtf8(path));
        }
        fail("failed to replace output file: " + pathToUtf8(path));
    }
}

LoadResult ProjectJson::loadFile(const std::filesystem::path& path) {
    // Linux ifstream opens a directory and reads empty content; report it like a missing file.
    std::error_code ec;
    if (std::filesystem::is_directory(path, ec)) {
        throw ProjectJsonError("Project JSON: cannot open file: " + pathToUtf8(path));
    }
    std::ifstream input(path, std::ios::binary);
    if (!input) throw ProjectJsonError("Project JSON: cannot open file: " + pathToUtf8(path));
    std::string text(
        (std::istreambuf_iterator<char>(input)),
        std::istreambuf_iterator<char>());
    return read(text);
}

core::Project ProjectJson::load(const std::filesystem::path& path) {
    return loadFile(path).project;
}

}  // namespace daw::io
