#include "daw/io/project_json.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iterator>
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

void validateTimeline(const core::Project& project) {
    if (project.ppq != core::kProjectPpq) {
        fail("ppq must be " + std::to_string(core::kProjectPpq));
    }
    if (project.tempoMap.empty()) fail("tempoMap must not be empty");
    if (project.timeSignatures.empty()) fail("timeSignatures must not be empty");

    core::Tick last = -1;
    for (const auto& tempo : project.tempoMap) {
        if (tempo.tick < 0 || tempo.tick > core::kMaxTick) fail("tempoMap tick out of range");
        if (tempo.tick <= last) fail("tempoMap must be strictly sorted by tick");
        if (tempo.microsecondsPerQuarter < 1 || tempo.microsecondsPerQuarter > 0xFFFFFF) {
            fail("tempoMap microsecondsPerQuarter out of range");
        }
        last = tempo.tick;
    }
    if (project.tempoMap.front().tick != 0) fail("tempoMap must start at tick 0");

    last = -1;
    for (const auto& signature : project.timeSignatures) {
        if (signature.tick < 0 || signature.tick > core::kMaxTick) {
            fail("timeSignatures tick out of range");
        }
        if (signature.tick <= last) fail("timeSignatures must be strictly sorted by tick");
        if (signature.numerator < 1 || signature.numerator > 255) {
            fail("timeSignatures numerator out of range");
        }
        if (signature.denominator < 1 || signature.denominator > 32768 ||
            (signature.denominator & (signature.denominator - 1)) != 0) {
            fail("timeSignatures denominator must be a power of two in 1..32768");
        }
        last = signature.tick;
    }
    if (project.timeSignatures.front().tick != 0) fail("timeSignatures must start at tick 0");

    last = -1;
    for (const auto& key : project.keySignatures) {
        if (key.tick < 0 || key.tick > core::kMaxTick) fail("keySignatures tick out of range");
        if (key.tick <= last) fail("keySignatures must be strictly sorted by tick");
        if (key.sharpsFlats < -7 || key.sharpsFlats > 7) fail("keySignatures sharpsFlats out of range");
        last = key.tick;
    }
}

void validateNote(const core::Note& note) {
    if (note.pitch < 0 || note.pitch > 127) fail("note pitch out of range");
    if (note.velocity < 1 || note.velocity > 127) fail("note velocity out of range");
    if (note.channel < 0 || note.channel > 15) fail("note channel out of range");
    if (note.startTick < 0 || note.startTick > core::kMaxTick) fail("note startTick out of range");
    if (note.durationTicks < 0) fail("note durationTicks must not be negative");
    if (note.durationTicks > core::kMaxTick - note.startTick) fail("note end tick out of range");
}

void validateControlEvent(const core::ControlEvent& event) {
    if (event.tick < 0 || event.tick > core::kMaxTick) fail("control event tick out of range");
    if (event.channel < 0 || event.channel > 15) fail("control event channel out of range");
    switch (event.type) {
        case core::ControlEventType::ControlChange:
            if (event.number < 0 || event.number > 127) fail("control_change number out of range");
            if (event.value < 0 || event.value > 127) fail("control_change value out of range");
            break;
        case core::ControlEventType::ProgramChange:
            if (event.program < 0 || event.program > 127) fail("program_change program out of range");
            break;
        case core::ControlEventType::PitchBend:
            if (event.value < 0 || event.value > 16383) fail("pitch_bend value out of range");
            break;
        case core::ControlEventType::PolyPressure:
            if (event.number < 0 || event.number > 127) fail("poly_pressure number out of range");
            if (event.value < 0 || event.value > 127) fail("poly_pressure value out of range");
            break;
        case core::ControlEventType::ChannelPressure:
            if (event.value < 0 || event.value > 127) fail("channel_pressure value out of range");
            break;
    }
}

void writeNote(std::ostringstream& out, const core::Note& note) {
    out << "{ \"pitch\": " << note.pitch
        << ", \"velocity\": " << note.velocity
        << ", \"channel\": " << note.channel
        << ", \"startTick\": " << note.startTick
        << ", \"durationTicks\": " << note.durationTicks << " }";
}

void writeControlEvent(std::ostringstream& out, const core::ControlEvent& event) {
    out << "{ \"tick\": " << event.tick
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

std::string formatProject(const core::Project& project) {
    std::ostringstream out;
    out << "{\n";
    out << "  \"format\": " << quoteString(ProjectJson::kFormat) << ",\n";
    out << "  \"version\": " << ProjectJson::kVersion << ",\n";
    out << "  \"ppq\": " << project.ppq << ",\n";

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

    if (project.keySignatures.empty()) {
        out << "  \"keySignatures\": [],\n";
    } else {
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

    if (project.tracks.empty()) {
        out << "  \"tracks\": []\n";
    } else {
        out << "  \"tracks\": [";
        for (std::size_t ti = 0; ti < project.tracks.size(); ++ti) {
            const auto& track = project.tracks[ti];
            out << (ti == 0 ? "\n" : ",\n");
            out << "    {\n";
            out << "      \"name\": " << quoteString(track.name) << ",\n";
            if (track.notes.empty()) {
                out << "      \"notes\": [],\n";
            } else {
                out << "      \"notes\": [";
                for (std::size_t ni = 0; ni < track.notes.size(); ++ni) {
                    out << (ni == 0 ? "\n" : ",\n") << "        ";
                    writeNote(out, track.notes[ni]);
                }
                out << "\n      ],\n";
            }
            if (track.controlEvents.empty()) {
                out << "      \"controlEvents\": []\n";
            } else {
                out << "      \"controlEvents\": [";
                for (std::size_t ei = 0; ei < track.controlEvents.size(); ++ei) {
                    out << (ei == 0 ? "\n" : ",\n") << "        ";
                    writeControlEvent(out, track.controlEvents[ei]);
                }
                out << "\n      ]\n";
            }
            out << "    }";
        }
        out << "\n  ]\n";
    }

    out << "}\n";
    return out.str();
}

// ---- deserialization ----

int requireInt(const ordered_json& parent, const char* key, const std::string& context) {
    const auto it = parent.find(key);
    if (it == parent.end() || !it->is_number_integer()) {
        fail(context + "." + key + " must be an integer");
    }
    return it->get<int>();
}

core::Tick requireTick(const ordered_json& parent, const char* key, const std::string& context) {
    const auto it = parent.find(key);
    if (it == parent.end() || !it->is_number_integer()) {
        fail(context + "." + key + " must be an integer tick");
    }
    const auto& value = *it;
    if (value.is_number_unsigned()) {
        const std::uint64_t raw = value.get<std::uint64_t>();
        if (raw > static_cast<std::uint64_t>(core::kMaxTick)) {
            fail(context + "." + key + " is out of range");
        }
        return static_cast<core::Tick>(raw);
    }
    const auto raw = value.get<std::int64_t>();
    if (raw < 0 || raw > core::kMaxTick) fail(context + "." + key + " is out of range");
    return static_cast<core::Tick>(raw);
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

core::Note parseNote(const ordered_json& json, const std::string& context) {
    if (!json.is_object()) fail(context + " must be an object");
    core::Note note;
    note.pitch = requireInt(json, "pitch", context);
    note.velocity = requireInt(json, "velocity", context);
    note.channel = requireInt(json, "channel", context);
    note.startTick = requireTick(json, "startTick", context);
    note.durationTicks = requireTick(json, "durationTicks", context);
    validateNote(note);
    return note;
}

core::ControlEvent parseControlEvent(const ordered_json& json, const std::string& context) {
    if (!json.is_object()) fail(context + " must be an object");
    core::ControlEvent event;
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
    validateControlEvent(event);
    return event;
}

}  // namespace

std::string ProjectJson::serialize(const core::Project& project) {
    validateTimeline(project);
    for (const auto& track : project.tracks) {
        if (track.name.empty()) fail("track name must not be empty");
        if (track.notes.empty() && track.controlEvents.empty()) {
            fail("track must contain at least one note or control event");
        }
        for (const auto& note : track.notes) validateNote(note);
        for (const auto& event : track.controlEvents) validateControlEvent(event);
    }

    // Emit canonical order even if the caller's vectors are unsorted.
    core::Project sorted = project;
    for (auto& track : sorted.tracks) {
        core::sortNotes(track.notes);
        core::sortControlEvents(track.controlEvents);
    }
    return formatProject(sorted);
}

core::Project ProjectJson::deserialize(std::string_view json) {
    ordered_json root;
    try {
        root = ordered_json::parse(json.begin(), json.end());
    } catch (const nlohmann::json::exception& error) {
        fail(std::string("invalid JSON: ") + error.what());
    }
    if (!root.is_object()) fail("root must be an object");

    const std::string context = "project";
    if (requireString(root, "format", context) != kFormat) fail("unsupported format");
    if (requireInt(root, "version", context) != kVersion) fail("unsupported version");
    const int ppq = requireInt(root, "ppq", context);
    if (ppq != core::kProjectPpq) fail("unsupported ppq " + std::to_string(ppq));

    core::Project project;
    project.ppq = ppq;

    const auto& tempos = requireArray(root, "tempoMap", context);
    if (tempos.empty()) fail("tempoMap must not be empty");
    core::Tick lastTick = -1;
    for (std::size_t i = 0; i < tempos.size(); ++i) {
        const std::string itemContext = "tempoMap[" + std::to_string(i) + "]";
        if (!tempos[i].is_object()) fail(itemContext + " must be an object");
        core::TempoEvent tempo;
        tempo.tick = requireTick(tempos[i], "tick", itemContext);
        tempo.microsecondsPerQuarter = requireInt(tempos[i], "microsecondsPerQuarter", itemContext);
        if (tempo.tick <= lastTick) fail(itemContext + " must be strictly sorted by tick");
        if (tempo.microsecondsPerQuarter < 1 || tempo.microsecondsPerQuarter > 0xFFFFFF) {
            fail(itemContext + ".microsecondsPerQuarter is out of range");
        }
        lastTick = tempo.tick;
        project.tempoMap.push_back(tempo);
    }
    if (project.tempoMap.front().tick != 0) fail("tempoMap must start at tick 0");

    const auto& signatures = requireArray(root, "timeSignatures", context);
    if (signatures.empty()) fail("timeSignatures must not be empty");
    lastTick = -1;
    for (std::size_t i = 0; i < signatures.size(); ++i) {
        const std::string itemContext = "timeSignatures[" + std::to_string(i) + "]";
        if (!signatures[i].is_object()) fail(itemContext + " must be an object");
        core::TimeSignatureEvent signature;
        signature.tick = requireTick(signatures[i], "tick", itemContext);
        signature.numerator = requireInt(signatures[i], "numerator", itemContext);
        signature.denominator = requireInt(signatures[i], "denominator", itemContext);
        if (signature.tick <= lastTick) fail(itemContext + " must be strictly sorted by tick");
        if (signature.numerator < 1 || signature.numerator > 255) {
            fail(itemContext + ".numerator is out of range");
        }
        if (signature.denominator < 1 || signature.denominator > 32768 ||
            (signature.denominator & (signature.denominator - 1)) != 0) {
            fail(itemContext + ".denominator must be a power of two in 1..32768");
        }
        lastTick = signature.tick;
        project.timeSignatures.push_back(signature);
    }
    if (project.timeSignatures.front().tick != 0) fail("timeSignatures must start at tick 0");

    const auto keyIt = root.find("keySignatures");
    if (keyIt != root.end()) {
        if (!keyIt->is_array()) fail("project.keySignatures must be an array");
        lastTick = -1;
        for (std::size_t i = 0; i < keyIt->size(); ++i) {
            const std::string itemContext = "keySignatures[" + std::to_string(i) + "]";
            const auto& item = (*keyIt)[i];
            if (!item.is_object()) fail(itemContext + " must be an object");
            core::KeySignatureEvent key;
            key.tick = requireTick(item, "tick", itemContext);
            key.sharpsFlats = requireInt(item, "sharpsFlats", itemContext);
            key.minor = requireBool(item, "minor", itemContext);
            if (key.tick <= lastTick) fail(itemContext + " must be strictly sorted by tick");
            if (key.sharpsFlats < -7 || key.sharpsFlats > 7) {
                fail(itemContext + ".sharpsFlats is out of range");
            }
            lastTick = key.tick;
            project.keySignatures.push_back(key);
        }
    }

    const auto& tracks = requireArray(root, "tracks", context);
    for (std::size_t ti = 0; ti < tracks.size(); ++ti) {
        const std::string trackContext = "tracks[" + std::to_string(ti) + "]";
        const auto& trackJson = tracks[ti];
        if (!trackJson.is_object()) fail(trackContext + " must be an object");

        core::Track track;
        track.name = requireString(trackJson, "name", trackContext);
        if (track.name.empty()) fail(trackContext + ".name must not be empty");

        const auto& notes = requireArray(trackJson, "notes", trackContext);
        for (std::size_t ni = 0; ni < notes.size(); ++ni) {
            track.notes.push_back(parseNote(
                notes[ni], trackContext + ".notes[" + std::to_string(ni) + "]"));
        }
        const auto& controls = requireArray(trackJson, "controlEvents", trackContext);
        for (std::size_t ei = 0; ei < controls.size(); ++ei) {
            track.controlEvents.push_back(parseControlEvent(
                controls[ei], trackContext + ".controlEvents[" + std::to_string(ei) + "]"));
        }
        if (track.notes.empty() && track.controlEvents.empty()) {
            fail(trackContext + " must contain at least one note or control event");
        }

        core::sortNotes(track.notes);
        core::sortControlEvents(track.controlEvents);
        project.tracks.push_back(std::move(track));
    }

    return project;
}

void ProjectJson::save(const core::Project& project, const std::filesystem::path& path) {
    const std::string text = serialize(project);

    std::filesystem::path tempPath = path;
    tempPath += ".tmp";
    {
        std::ofstream output(tempPath, std::ios::binary | std::ios::trunc);
        if (!output) fail("cannot open output file: " + pathToUtf8(tempPath));
        output.write(text.data(), static_cast<std::streamsize>(text.size()));
        output.flush();
        if (!output) {
            output.close();
            std::error_code ignored;
            std::filesystem::remove(tempPath, ignored);
            fail("failed to write output file: " + pathToUtf8(tempPath));
        }
    }

    std::error_code error;
    std::filesystem::rename(tempPath, path, error);
    if (error) {
        // Windows rename does not replace an existing file.
        std::error_code removeError;
        std::filesystem::remove(path, removeError);
        error.clear();
        std::filesystem::rename(tempPath, path, error);
        if (error) {
            std::error_code ignored;
            std::filesystem::remove(tempPath, ignored);
            fail("failed to replace output file: " + pathToUtf8(path));
        }
    }
}

core::Project ProjectJson::load(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) throw ProjectJsonError("Project JSON: cannot open file: " + pathToUtf8(path));
    std::string text(
        (std::istreambuf_iterator<char>(input)),
        std::istreambuf_iterator<char>());
    return deserialize(text);
}

}  // namespace daw::io
