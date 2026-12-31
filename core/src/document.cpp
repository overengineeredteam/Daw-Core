#include "daw/core/document.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <set>
#include <stdexcept>
#include <utility>

namespace daw::core {
namespace {

class Validator {
public:
    explicit Validator(const Project& project) : project_(project) {}

    std::vector<std::string> run() {
        if (project_.ppq != kProjectPpq) {
            add("ppq must be " + std::to_string(kProjectPpq), "/ppq");
        }
        if (project_.nextId < 1) {
            add("nextId must be at least 1", "/nextId");
        } else if (project_.nextId > kMaxIdSequence) {
            add("nextId must not exceed the maximum ID sequence (" +
                    std::to_string(kMaxIdSequence) + ")",
                "/nextId");
        }

        checkTimeline();
        checkMarkers();
        checkAudioSources();
        for (std::size_t ti = 0; ti < project_.tracks.size(); ++ti) {
            checkTrack(project_.tracks[ti], "/tracks/" + std::to_string(ti));
        }

        if (maxSequence_ >= project_.nextId) {
            add("nextId must be greater than the largest assigned ID sequence (" +
                    std::to_string(maxSequence_) + ")",
                "/nextId");
        }
        return std::move(issues_);
    }

private:
    void add(std::string message, const std::string& pointer) {
        issues_.push_back(std::move(message) + " at " + pointer);
    }

    void checkTimeline() {
        if (project_.tempoMap.empty()) add("tempoMap must not be empty", "/tempoMap");
        Tick last = -1;
        for (std::size_t i = 0; i < project_.tempoMap.size(); ++i) {
            const std::string pointer = "/tempoMap/" + std::to_string(i);
            const auto& tempo = project_.tempoMap[i];
            if (tempo.tick < 0 || tempo.tick > kMaxTick) add("tempoMap tick out of range", pointer + "/tick");
            if (i > 0 && tempo.tick <= last) add("tempoMap must be strictly sorted by tick", pointer + "/tick");
            if (tempo.microsecondsPerQuarter < 1 || tempo.microsecondsPerQuarter > 0xFFFFFF) {
                add("tempoMap microsecondsPerQuarter out of range", pointer + "/microsecondsPerQuarter");
            }
            last = tempo.tick;
        }
        if (!project_.tempoMap.empty() && project_.tempoMap.front().tick != 0) {
            add("tempoMap must start at tick 0", "/tempoMap/0/tick");
        }

        if (project_.timeSignatures.empty()) {
            add("timeSignatures must not be empty", "/timeSignatures");
        }
        last = -1;
        for (std::size_t i = 0; i < project_.timeSignatures.size(); ++i) {
            const std::string pointer = "/timeSignatures/" + std::to_string(i);
            const auto& signature = project_.timeSignatures[i];
            if (signature.tick < 0 || signature.tick > kMaxTick) {
                add("timeSignatures tick out of range", pointer + "/tick");
            }
            if (i > 0 && signature.tick <= last) {
                add("timeSignatures must be strictly sorted by tick", pointer + "/tick");
            }
            if (signature.numerator < 1 || signature.numerator > 255) {
                add("timeSignatures numerator out of range", pointer + "/numerator");
            }
            if (signature.denominator < 1 || signature.denominator > 32768 ||
                (signature.denominator & (signature.denominator - 1)) != 0) {
                add("timeSignatures denominator must be a power of two in 1..32768",
                    pointer + "/denominator");
            }
            last = signature.tick;
        }
        if (!project_.timeSignatures.empty() && project_.timeSignatures.front().tick != 0) {
            add("timeSignatures must start at tick 0", "/timeSignatures/0/tick");
        }

        last = -1;
        for (std::size_t i = 0; i < project_.keySignatures.size(); ++i) {
            const std::string pointer = "/keySignatures/" + std::to_string(i);
            const auto& key = project_.keySignatures[i];
            if (key.tick < 0 || key.tick > kMaxTick) {
                add("keySignatures tick out of range", pointer + "/tick");
            }
            if (i > 0 && key.tick <= last) {
                add("keySignatures must be strictly sorted by tick", pointer + "/tick");
            }
            if (key.sharpsFlats < -7 || key.sharpsFlats > 7) {
                add("keySignatures sharpsFlats out of range", pointer + "/sharpsFlats");
            }
            last = key.tick;
        }
    }

    void checkMarkers() {
        for (std::size_t i = 0; i < project_.markers.size(); ++i) {
            const std::string base = "/markers/" + std::to_string(i);
            const Marker& marker = project_.markers[i];
            checkId(marker.id, IdKind::Marker, base + "/id");
            if (marker.tick < 0 || marker.tick > kMaxTick) {
                add("marker tick out of range", base + "/tick");
            }
            if (marker.name.empty()) add("marker name must not be empty", base + "/name");
            if (i > 0 && markerLess(marker, project_.markers[i - 1])) {
                add("markers must be sorted by tick then id", base);
            }
        }
    }

    void checkAudioSources() {
        for (std::size_t i = 0; i < project_.audioSources.size(); ++i) {
            const std::string base = "/audioSources/" + std::to_string(i);
            const AudioSource& source = project_.audioSources[i];
            checkId(source.id, IdKind::AudioSource, base + "/id");
            if (source.path.empty()) add("audio source path must not be empty", base + "/path");
            if (source.sampleRate < 1 || source.sampleRate > 0x7FFFFFFF) {
                add("audio source sampleRate out of range", base + "/sampleRate");
            }
            if (source.channels != 2) add("audio source channels must be 2", base + "/channels");
        }
    }

    bool hasAudioSource(const std::string& id) const {
        if (id.empty()) return false;
        for (const AudioSource& source : project_.audioSources) {
            if (source.id == id) return true;
        }
        return false;
    }

    void checkId(const std::string& id, IdKind kind, const std::string& pointer) {
        if (id.empty()) {
            add("ID must not be empty", pointer);
            return;
        }
        const auto parsed = parseId(id, kind);
        if (!parsed) {
            add("invalid ID '" + id + "'", pointer);
            return;
        }
        if (!seenSequences_.insert(parsed->sequence).second) {
            add("duplicate ID sequence in '" + id + "'", pointer);
        }
        maxSequence_ = std::max(maxSequence_, parsed->sequence);
    }

    void checkTrack(const Track& track, const std::string& base) {
        checkId(track.id, IdKind::Track, base + "/id");
        if (track.name.empty()) add("track name must not be empty", base + "/name");
        if (track.channel < 0 || track.channel > 15) add("track channel out of range", base + "/channel");
        if (!std::isfinite(track.gain)) add("track gain must be finite", base + "/gain");
        if (!(track.pan >= -1.0 && track.pan <= 1.0)) add("track pan out of range", base + "/pan");
        if (track.route != Track::kRouteMaster) add("track route must be \"master\"", base + "/route");
        if (track.instrument.id.empty()) add("instrument id must not be empty", base + "/instrument/id");
        if (track.instrument.preset.empty()) {
            add("instrument preset must not be empty", base + "/instrument/preset");
        } else if (track.instrument.id == "builtin.sampler" &&
                   !hasAudioSource(track.instrument.preset)) {
            add("sampler source '" + track.instrument.preset + "' does not exist",
                base + "/instrument/preset");
        }

        for (std::size_t ei = 0; ei < track.effects.size(); ++ei) {
            checkEffect(track.effects[ei], base + "/effects/" + std::to_string(ei));
        }

        for (std::size_t ci = 0; ci < track.clips.size(); ++ci) {
            const std::string clipBase = base + "/clips/" + std::to_string(ci);
            const Clip& clip = track.clips[ci];
            if (ci > 0 && clipLess(clip, track.clips[ci - 1])) {
                add("clips must be sorted by startTick then id", clipBase);
            }
            checkClip(clip, clipBase);
        }

        for (std::size_t ai = 0; ai < track.automation.size(); ++ai) {
            const std::string laneBase = base + "/automation/" + std::to_string(ai);
            const AutomationLane& lane = track.automation[ai];
            if (ai > 0 && lane.parameter == track.automation[ai - 1].parameter) {
                add("automation parameter '" + lane.parameter + "' is duplicated", laneBase);
            } else if (ai > 0 && lane.parameter < track.automation[ai - 1].parameter) {
                add("automation must be sorted by parameter", laneBase);
            }
            checkAutomationLane(lane, laneBase);
        }
    }

    // Canonical check order (docs/data-models.md 15.1): ID, per-parameter name then value,
    // duplicate/unsorted names, missing names in table order. The first error wins on load.
    void checkEffect(const Effect& effect, const std::string& base) {
        checkId(effect.id, IdKind::Effect, base + "/id");
        const auto& specs = effectParameterSpecs(effect.kind);
        const auto findSpec = [&](std::string_view name) -> const EffectParameterSpec* {
            for (const EffectParameterSpec& spec : specs) {
                if (spec.name == name) return &spec;
            }
            return nullptr;
        };
        for (std::size_t pi = 0; pi < effect.parameters.size(); ++pi) {
            const EffectParameter& parameter = effect.parameters[pi];
            const std::string parameterBase = base + "/parameters/" + std::to_string(pi);
            const EffectParameterSpec* spec = findSpec(parameter.name);
            if (spec == nullptr) {
                add("effect parameter '" + parameter.name + "' is not valid for " +
                        std::string(effectKindName(effect.kind)),
                    parameterBase + "/name");
                continue;
            }
            if (!std::isfinite(parameter.value)) {
                add("effect parameter '" + parameter.name + "' must be finite",
                    parameterBase + "/value");
            } else if (parameter.value < spec->minValue || parameter.value > spec->maxValue) {
                add("effect parameter '" + parameter.name + "' out of range " +
                        formatEffectNumber(spec->minValue) + ".." +
                        formatEffectNumber(spec->maxValue),
                    parameterBase + "/value");
            }
        }
        for (std::size_t pi = 1; pi < effect.parameters.size(); ++pi) {
            const std::string parameterBase = base + "/parameters/" + std::to_string(pi);
            const std::string& name = effect.parameters[pi].name;
            const std::string& previous = effect.parameters[pi - 1].name;
            if (name == previous) {
                add("effect parameter '" + name + "' is duplicated", parameterBase);
            } else if (name < previous) {
                add("effect parameters must be sorted by name", parameterBase);
            }
        }
        for (const EffectParameterSpec& spec : specs) {
            bool present = false;
            for (const EffectParameter& parameter : effect.parameters) {
                if (parameter.name == spec.name) {
                    present = true;
                    break;
                }
            }
            if (!present) {
                add("effect parameter '" + std::string(spec.name) + "' is missing",
                    base + "/parameters");
            }
        }
    }

    void checkClip(const Clip& clip, const std::string& base) {
        checkId(clip.id, IdKind::Clip, base + "/id");
        if (clip.startTick < 0 || clip.startTick > kMaxTick) {
            add("clip startTick out of range", base + "/startTick");
        }
        if (clip.lengthTicks < 0) add("clip lengthTicks must not be negative", base + "/lengthTicks");
        if (clip.startTick >= 0 && clip.startTick <= kMaxTick &&
            (clip.lengthTicks < 0 || clip.lengthTicks > kMaxTick - clip.startTick)) {
            add("clip startTick + lengthTicks out of range", base + "/lengthTicks");
        }

        if (clip.kind == ClipKind::Midi) {
            if (!clip.sourceId.empty()) add("midi clip must not have a sourceId", base + "/sourceId");
            if (clip.sourceOffsetTicks != 0) {
                add("midi clip sourceOffsetTicks must be 0", base + "/sourceOffsetTicks");
            }
            if (clip.gain != 1.0) add("midi clip gain must be 1", base + "/gain");
            if (clip.fadeInTicks != 0) add("midi clip fadeInTicks must be 0", base + "/fadeInTicks");
            if (clip.fadeOutTicks != 0) {
                add("midi clip fadeOutTicks must be 0", base + "/fadeOutTicks");
            }
        } else {
            if (clip.sourceId.empty()) {
                add("audio clip sourceId must not be empty", base + "/sourceId");
            } else if (!hasAudioSource(clip.sourceId)) {
                add("audio clip source '" + clip.sourceId + "' does not exist", base + "/sourceId");
            }
            if (!clip.notes.empty()) add("audio clip must not contain notes", base + "/notes");
            if (!clip.controlEvents.empty()) {
                add("audio clip must not contain control events", base + "/controlEvents");
            }
            if (!std::isfinite(clip.gain)) add("audio clip gain must be finite", base + "/gain");
            else if (clip.gain < 0) add("audio clip gain must not be negative", base + "/gain");
            if (clip.sourceOffsetTicks < 0 || clip.sourceOffsetTicks > kMaxTick) {
                add("sourceOffsetTicks out of range", base + "/sourceOffsetTicks");
            }
            if (clip.fadeInTicks < 0 || clip.fadeInTicks > kMaxTick) {
                add("fadeInTicks out of range", base + "/fadeInTicks");
            }
            if (clip.fadeOutTicks < 0 || clip.fadeOutTicks > kMaxTick) {
                add("fadeOutTicks out of range", base + "/fadeOutTicks");
            }
        }
        if (clip.loopTicks < 0 || clip.loopTicks > kMaxTick) {
            add("clip loopTicks out of range", base + "/loopTicks");
        } else if (clip.loopEnabled && clip.loopTicks == 0) {
            add("clip loopTicks must be positive when loop is enabled", base + "/loopTicks");
        } else if (!clip.loopEnabled && clip.loopTicks != 0) {
            add("clip loopTicks must be 0 when loop is disabled", base + "/loopTicks");
        }

        for (std::size_t ni = 0; ni < clip.notes.size(); ++ni) {
            const std::string noteBase = base + "/notes/" + std::to_string(ni);
            const Note& note = clip.notes[ni];
            if (ni > 0 && noteLess(note, clip.notes[ni - 1])) {
                add("notes must be in canonical order", noteBase);
            }
            checkNote(note, clip.startTick, noteBase);
        }

        for (std::size_t ei = 0; ei < clip.controlEvents.size(); ++ei) {
            const std::string eventBase = base + "/controlEvents/" + std::to_string(ei);
            const ControlEvent& event = clip.controlEvents[ei];
            if (ei > 0 && controlEventLess(event, clip.controlEvents[ei - 1])) {
                add("controlEvents must be in canonical order", eventBase);
            }
            checkControlEvent(event, clip.startTick, eventBase);
        }
    }

    void checkNote(const Note& note, Tick clipStart, const std::string& base) {
        checkId(note.id, IdKind::Note, base + "/id");
        if (note.pitch < 0 || note.pitch > 127) add("note pitch out of range", base + "/pitch");
        if (note.velocity < 1 || note.velocity > 127) add("note velocity out of range", base + "/velocity");
        if (note.channel < 0 || note.channel > 15) add("note channel out of range", base + "/channel");
        if (note.startTick < 0 || note.startTick > kMaxTick) {
            add("note startTick out of range", base + "/startTick");
            return;
        }
        if (note.durationTicks < 0 || note.durationTicks > kMaxTick) {
            add("note durationTicks out of range", base + "/durationTicks");
            return;
        }
        if (clipStart < 0 || clipStart > kMaxTick ||
            note.startTick > kMaxTick - clipStart ||
            note.durationTicks > kMaxTick - clipStart - note.startTick) {
            add("clip.startTick + note.startTick + durationTicks out of range", base + "/durationTicks");
        }
    }

    void checkControlEvent(const ControlEvent& event, Tick clipStart, const std::string& base) {
        checkId(event.id, IdKind::ControlEvent, base + "/id");
        if (event.tick < 0 || event.tick > kMaxTick) {
            add("control event tick out of range", base + "/tick");
        } else if (clipStart < 0 || clipStart > kMaxTick || event.tick > kMaxTick - clipStart) {
            add("clip.startTick + event.tick out of range", base + "/tick");
        }
        if (event.channel < 0 || event.channel > 15) {
            add("control event channel out of range", base + "/channel");
        }
        switch (event.type) {
            case ControlEventType::ControlChange:
                if (event.number < 0 || event.number > 127) {
                    add("control_change number out of range", base + "/number");
                }
                if (event.value < 0 || event.value > 127) {
                    add("control_change value out of range", base + "/value");
                }
                break;
            case ControlEventType::ProgramChange:
                if (event.program < 0 || event.program > 127) {
                    add("program_change program out of range", base + "/program");
                }
                break;
            case ControlEventType::PitchBend:
                if (event.value < 0 || event.value > 16383) {
                    add("pitch_bend value out of range", base + "/value");
                }
                break;
            case ControlEventType::PolyPressure:
                if (event.number < 0 || event.number > 127) {
                    add("poly_pressure number out of range", base + "/number");
                }
                if (event.value < 0 || event.value > 127) {
                    add("poly_pressure value out of range", base + "/value");
                }
                break;
            case ControlEventType::ChannelPressure:
                if (event.value < 0 || event.value > 127) {
                    add("channel_pressure value out of range", base + "/value");
                }
                break;
        }
    }

    void checkAutomationLane(const AutomationLane& lane, const std::string& base) {
        checkId(lane.id, IdKind::AutomationLane, base + "/id");
        if (!isAutomationParameter(lane.parameter)) {
            add("automation parameter must be \"gain\" or \"pan\"", base + "/parameter");
        }
        for (std::size_t pi = 0; pi < lane.points.size(); ++pi) {
            const std::string pointBase = base + "/points/" + std::to_string(pi);
            const AutomationPoint& point = lane.points[pi];
            if (point.tick < 0 || point.tick > kMaxTick) {
                add("automation point tick out of range", pointBase + "/tick");
            }
            if (pi > 0 && point.tick <= lane.points[pi - 1].tick) {
                add("automation points must be strictly sorted by tick", pointBase + "/tick");
            }
            if (!std::isfinite(point.value)) {
                add("automation point value must be finite", pointBase + "/value");
            }
        }
    }

    const Project& project_;
    std::vector<std::string> issues_;
    std::set<std::uint64_t> seenSequences_;
    std::uint64_t maxSequence_ = 0;
};

}  // namespace

std::string_view controlEventTypeName(ControlEventType type) {
    switch (type) {
        case ControlEventType::ControlChange:
            return "control_change";
        case ControlEventType::ProgramChange:
            return "program_change";
        case ControlEventType::PitchBend:
            return "pitch_bend";
        case ControlEventType::PolyPressure:
            return "poly_pressure";
        case ControlEventType::ChannelPressure:
            return "channel_pressure";
    }
    return "unknown";
}

std::optional<ControlEventType> parseControlEventType(std::string_view type) {
    if (type == "control_change") return ControlEventType::ControlChange;
    if (type == "program_change") return ControlEventType::ProgramChange;
    if (type == "pitch_bend") return ControlEventType::PitchBend;
    if (type == "poly_pressure") return ControlEventType::PolyPressure;
    if (type == "channel_pressure") return ControlEventType::ChannelPressure;
    return std::nullopt;
}

std::string_view clipKindName(ClipKind kind) {
    switch (kind) {
        case ClipKind::Midi:
            return "midi";
        case ClipKind::Audio:
            return "audio";
    }
    return "unknown";
}

std::optional<ClipKind> parseClipKind(std::string_view kind) {
    if (kind == "midi") return ClipKind::Midi;
    if (kind == "audio") return ClipKind::Audio;
    return std::nullopt;
}

int controlEventTypeOrder(ControlEventType type) {
    return static_cast<int>(type);
}

std::string_view effectKindName(EffectKind kind) {
    switch (kind) {
        case EffectKind::Eq:
            return "eq";
        case EffectKind::Compressor:
            return "compressor";
        case EffectKind::Delay:
            return "delay";
        case EffectKind::Reverb:
            return "reverb";
    }
    return "unknown";
}

std::optional<EffectKind> parseEffectKind(std::string_view kind) {
    if (kind == "eq") return EffectKind::Eq;
    if (kind == "compressor") return EffectKind::Compressor;
    if (kind == "delay") return EffectKind::Delay;
    if (kind == "reverb") return EffectKind::Reverb;
    return std::nullopt;
}

const std::vector<EffectParameterSpec>& effectParameterSpecs(EffectKind kind) {
    // Tables must stay sorted by name: validation and JSON text both rely on this order.
    static const std::vector<EffectParameterSpec> kEq = {
        {"highFreqHz", 6000.0, 1000.0, 16000.0},
        {"highGainDb", 0.0, -18.0, 18.0},
        {"lowFreqHz", 120.0, 20.0, 2000.0},
        {"lowGainDb", 0.0, -18.0, 18.0},
        {"midFreqHz", 1000.0, 100.0, 10000.0},
        {"midGainDb", 0.0, -18.0, 18.0},
        {"midQ", 0.70710678, 0.1, 10.0},
    };
    static const std::vector<EffectParameterSpec> kCompressor = {
        {"attackMs", 10.0, 0.1, 1000.0},
        {"makeupGainDb", 0.0, 0.0, 24.0},
        {"ratio", 4.0, 1.0, 20.0},
        {"releaseMs", 100.0, 1.0, 5000.0},
        {"thresholdDb", -18.0, -60.0, 0.0},
    };
    static const std::vector<EffectParameterSpec> kDelay = {
        {"delayMs", 250.0, 1.0, 2000.0},
        {"feedback", 0.3, 0.0, 0.95},
        {"mix", 0.5, 0.0, 1.0},
    };
    static const std::vector<EffectParameterSpec> kReverb = {
        {"damping", 0.2, 0.0, 0.9},
        {"mix", 0.33, 0.0, 1.0},
        {"roomSize", 0.5, 0.0, 0.98},
        {"width", 1.0, 0.0, 1.0},
    };
    switch (kind) {
        case EffectKind::Eq:
            return kEq;
        case EffectKind::Compressor:
            return kCompressor;
        case EffectKind::Delay:
            return kDelay;
        case EffectKind::Reverb:
            return kReverb;
    }
    return kEq;
}

std::string formatEffectNumber(double value) {
    char buffer[64];
    const auto result = std::to_chars(buffer, buffer + sizeof buffer, value);
    return std::string(buffer, result.ptr);
}

bool noteLess(const Note& left, const Note& right) {
    if (left.startTick != right.startTick) return left.startTick < right.startTick;
    if (left.pitch != right.pitch) return left.pitch < right.pitch;
    if (left.channel != right.channel) return left.channel < right.channel;
    if (left.durationTicks != right.durationTicks) return left.durationTicks < right.durationTicks;
    return left.velocity < right.velocity;
}

bool controlEventLess(const ControlEvent& left, const ControlEvent& right) {
    if (left.tick != right.tick) return left.tick < right.tick;
    if (left.type != right.type) {
        return controlEventTypeOrder(left.type) < controlEventTypeOrder(right.type);
    }
    if (left.channel != right.channel) return left.channel < right.channel;
    if (left.number != right.number) return left.number < right.number;
    if (left.value != right.value) return left.value < right.value;
    return left.program < right.program;
}

bool clipLess(const Clip& left, const Clip& right) {
    if (left.startTick != right.startTick) return left.startTick < right.startTick;
    // "c10" sorts before "c9": contract is lexicographic string order, not numeric order.
    return left.id < right.id;
}

bool markerLess(const Marker& left, const Marker& right) {
    if (left.tick != right.tick) return left.tick < right.tick;
    // "m10" sorts before "m9": contract is lexicographic string order, not numeric order.
    return left.id < right.id;
}

bool automationPointLess(const AutomationPoint& left, const AutomationPoint& right) {
    return left.tick < right.tick;
}

bool automationLaneLess(const AutomationLane& left, const AutomationLane& right) {
    return left.parameter < right.parameter;
}

void sortNotes(std::vector<Note>& notes) {
    std::stable_sort(notes.begin(), notes.end(), noteLess);
}

void sortControlEvents(std::vector<ControlEvent>& controlEvents) {
    std::stable_sort(controlEvents.begin(), controlEvents.end(), controlEventLess);
}

void sortClips(std::vector<Clip>& clips) {
    std::stable_sort(clips.begin(), clips.end(), clipLess);
}

void sortMarkers(std::vector<Marker>& markers) {
    std::stable_sort(markers.begin(), markers.end(), markerLess);
}

void sortAutomationPoints(std::vector<AutomationPoint>& points) {
    std::stable_sort(points.begin(), points.end(), automationPointLess);
}

void sortAutomation(std::vector<AutomationLane>& automation) {
    std::stable_sort(automation.begin(), automation.end(), automationLaneLess);
}

void sortProject(Project& project) {
    sortMarkers(project.markers);
    for (auto& track : project.tracks) {
        for (auto& clip : track.clips) {
            sortNotes(clip.notes);
            sortControlEvents(clip.controlEvents);
        }
        sortClips(track.clips);
        for (auto& lane : track.automation) sortAutomationPoints(lane.points);
        sortAutomation(track.automation);
    }
}

bool isAutomationParameter(std::string_view parameter) {
    return parameter == AutomationLane::kParameterGain ||
           parameter == AutomationLane::kParameterPan;
}

bool isValidRoute(std::string_view route) {
    return route == Track::kRouteMaster;
}

std::optional<ParsedId> parseId(std::string_view id, IdKind kind) {
    if (id.size() < 2) return std::nullopt;
    if (id.front() != static_cast<char>(kind)) return std::nullopt;
    const std::string_view digits = id.substr(1);
    if (digits.front() == '0') return std::nullopt;
    std::uint64_t sequence = 0;
    for (const char ch : digits) {
        if (ch < '0' || ch > '9') return std::nullopt;
        const std::uint64_t digit = static_cast<std::uint64_t>(ch - '0');
        if (sequence > (kMaxIdSequence - digit) / 10) return std::nullopt;
        sequence = sequence * 10 + digit;
    }
    if (sequence == 0) return std::nullopt;
    return ParsedId{kind, sequence};
}

std::string formatId(IdKind kind, std::uint64_t sequence) {
    return std::string(1, static_cast<char>(kind)) + std::to_string(sequence);
}

std::string allocateId(Project& project, IdKind kind) {
    // nextId == kMaxIdSequence is a legal project state (the last allocated sequence was
    // kMaxIdSequence - 1); allocating again would move nextId past the maximum.
    if (project.nextId < 1 || project.nextId >= kMaxIdSequence) {
        throw std::out_of_range("ID sequence exhausted");
    }
    return formatId(kind, project.nextId++);
}

std::vector<std::string> validateProject(const Project& project) {
    return Validator(project).run();
}

}  // namespace daw::core
