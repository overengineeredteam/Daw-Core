#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace daw::core {

// Musical time unit. Clip starts, timeline events and automation points are absolute
// project ticks; note and control-event positions are relative to Clip.startTick
// (docs/decisions/0001-model-v2-decisions.md, decision 1).
using Tick = std::int64_t;
// Audio sample frame count (docs/decisions/0001-model-v2-decisions.md, decision 4).
using Frame = std::uint64_t;

inline constexpr int kProjectPpq = 960;
// Largest value a 4-byte SMF VLQ can carry; keeps exported delta times encodable.
inline constexpr Tick kMaxTick = 0x0FFFFFFF;
// Version 2 keeps every object ID unique across the whole project, so sequence numbers
// are drawn from one counter instead of one per value type.
inline constexpr std::uint64_t kMaxIdSequence = 0xFFFFFFFFULL;

enum class IdKind : char {
    Track = 't',
    Clip = 'c',
    Note = 'n',
    ControlEvent = 'e',
    AutomationLane = 'a',
    Marker = 'm',
    AudioSource = 's',
    Effect = 'f',
};

enum class ClipKind { Midi, Audio };

struct TempoEvent {
    Tick tick = 0;
    int microsecondsPerQuarter = 500000;

    bool operator==(const TempoEvent&) const = default;
};

struct TimeSignatureEvent {
    Tick tick = 0;
    int numerator = 4;
    int denominator = 4;

    bool operator==(const TimeSignatureEvent&) const = default;
};

struct KeySignatureEvent {
    Tick tick = 0;
    int sharpsFlats = 0;
    bool minor = false;

    bool operator==(const KeySignatureEvent&) const = default;
};

// Project-level single-point timeline marker (docs/data-models.md 13.1); not part of the
// clip tree and never reaches the engine.
struct Marker {
    std::string id;
    Tick tick = 0;  // absolute project tick
    std::string name;

    bool operator==(const Marker&) const = default;
};

struct Note {
    std::string id;
    int pitch = 60;       // 0..127
    int velocity = 100;   // 1..127; NoteOn with velocity 0 is a NoteOff
    int channel = 0;      // 0..15
    Tick startTick = 0;   // relative to the owning Clip.startTick
    Tick durationTicks = 0;

    bool operator==(const Note&) const = default;
};

enum class ControlEventType {
    ControlChange,
    ProgramChange,
    PitchBend,
    PolyPressure,
    ChannelPressure,
};

struct ControlEvent {
    std::string id;
    Tick tick = 0;  // relative to the owning Clip.startTick
    ControlEventType type = ControlEventType::ControlChange;
    int channel = 0;  // 0..15
    int number = 0;   // CC controller or poly-pressure pitch; other types leave it 0
    int value = 0;    // CC value, pitch bend 0..16383, pressure; program_change leaves it 0
    int program = 0;  // program_change only; other types leave it 0

    bool operator==(const ControlEvent&) const = default;
};

// Audio source metadata (docs/data-models.md 14.1); decoded PCM lives in the engine snapshot,
// never in the project.
struct AudioSource {
    std::string id;
    std::string path;
    int sampleRate = 48000;
    int channels = 2;
    std::uint64_t frameCount = 0;

    bool operator==(const AudioSource&) const = default;
};

struct Clip {
    std::string id;
    Tick startTick = 0;    // absolute project tick
    Tick lengthTicks = 0;  // playback window length, independent of event positions
    std::vector<Note> notes;
    std::vector<ControlEvent> controlEvents;
    // Appended after controlEvents with defaults so existing aggregate initialization stays
    // valid (docs/decisions/0007-audio-capability-decisions.md, decision 2).
    ClipKind kind = ClipKind::Midi;
    std::string sourceId = {};  // explicit default keeps GCC -Wmissing-field-initializers quiet
    Tick sourceOffsetTicks = 0;
    double gain = 1.0;
    Tick fadeInTicks = 0;
    Tick fadeOutTicks = 0;
    bool loopEnabled = false;
    Tick loopTicks = 0;

    bool operator==(const Clip&) const = default;
};

struct Instrument {
    static constexpr const char* kDefaultId = "builtin.synth";
    static constexpr const char* kDefaultPreset = "default";

    std::string id = kDefaultId;
    std::string preset = kDefaultPreset;

    bool operator==(const Instrument&) const = default;
};

struct AutomationPoint {
    Tick tick = 0;  // absolute project tick
    double value = 0.0;

    bool operator==(const AutomationPoint&) const = default;
};

struct AutomationLane {
    static constexpr const char* kParameterGain = "gain";
    static constexpr const char* kParameterPan = "pan";

    std::string id;
    std::string parameter;
    std::vector<AutomationPoint> points;

    bool operator==(const AutomationLane&) const = default;
};

// Built-in track insert effect (docs/data-models.md 15.1).
enum class EffectKind { Eq, Compressor, Delay, Reverb };

struct EffectParameter {
    std::string name;
    double value = 0.0;

    bool operator==(const EffectParameter&) const = default;
};

// One entry of a Track's ordered insert chain: effects are processed in array order, so
// the vector order is semantic and is never sorted by sortProject.
struct Effect {
    std::string id;
    EffectKind kind = EffectKind::Eq;
    bool enabled = true;
    std::vector<EffectParameter> parameters;

    bool operator==(const Effect&) const = default;
};

// Fixed parameter table for one EffectKind, sorted by name (docs/data-models.md 15.2).
struct EffectParameterSpec {
    std::string_view name;
    double defaultValue;
    double minValue;
    double maxValue;
};

struct Track {
    static constexpr const char* kRouteMaster = "master";

    std::string id;
    std::string name;
    int channel = 0;
    double gain = 1.0;
    double pan = 0.0;
    bool mute = false;
    bool solo = false;
    std::string route = kRouteMaster;
    Instrument instrument;
    std::vector<Clip> clips;
    std::vector<AutomationLane> automation;
    // Appended last with a default so existing aggregate initialization stays valid;
    // the array order is the insert-chain order (docs/data-models.md 15.1).
    // The explicit `= {}` keeps GCC -Wmissing-field-initializers quiet for 11-field Track{...}.
    std::vector<Effect> effects = {};

    bool operator==(const Track&) const = default;
};

struct Project {
    int ppq = kProjectPpq;
    // Monotonic; never rewound by undo, and deleted IDs are never reused
    // (docs/decisions/0001-model-v2-decisions.md, decision 2).
    std::uint64_t nextId = 1;
    std::vector<TempoEvent> tempoMap;
    std::vector<TimeSignatureEvent> timeSignatures;
    std::vector<KeySignatureEvent> keySignatures;
    std::vector<Marker> markers;
    std::vector<AudioSource> audioSources;
    std::vector<Track> tracks;

    bool operator==(const Project&) const = default;
};

std::string_view controlEventTypeName(ControlEventType type);
std::string_view clipKindName(ClipKind kind);
std::optional<ClipKind> parseClipKind(std::string_view kind);
std::optional<ControlEventType> parseControlEventType(std::string_view type);
int controlEventTypeOrder(ControlEventType type);
std::string_view effectKindName(EffectKind kind);
std::optional<EffectKind> parseEffectKind(std::string_view kind);
const std::vector<EffectParameterSpec>& effectParameterSpecs(EffectKind kind);
// Shortest round-trip decimal text for range messages (e.g. "-18", "0.95", "0.70710678").
// core cannot depend on nlohmann, whose dump() would also print "-18.0".
std::string formatEffectNumber(double value);

// Canonical ordering (docs/data-models.md 8.2). Used on import, migration, validation and export.
bool noteLess(const Note& left, const Note& right);
bool controlEventLess(const ControlEvent& left, const ControlEvent& right);
bool clipLess(const Clip& left, const Clip& right);
bool markerLess(const Marker& left, const Marker& right);
bool automationPointLess(const AutomationPoint& left, const AutomationPoint& right);
bool automationLaneLess(const AutomationLane& left, const AutomationLane& right);
void sortNotes(std::vector<Note>& notes);
void sortControlEvents(std::vector<ControlEvent>& controlEvents);
void sortClips(std::vector<Clip>& clips);
void sortMarkers(std::vector<Marker>& markers);
void sortAutomationPoints(std::vector<AutomationPoint>& points);
void sortAutomation(std::vector<AutomationLane>& automation);
void sortProject(Project& project);

bool isAutomationParameter(std::string_view parameter);
bool isValidRoute(std::string_view route);

struct ParsedId {
    IdKind kind = IdKind::Track;
    std::uint64_t sequence = 0;

    bool operator==(const ParsedId&) const = default;
};

// ID format is the kind prefix followed by a positive decimal integer without leading
// zeros (docs/data-models.md 8.4).
std::optional<ParsedId> parseId(std::string_view id, IdKind kind);
std::string formatId(IdKind kind, std::uint64_t sequence);

// Sequence numbers are never reused; throws std::out_of_range("ID sequence exhausted")
// when nextId is outside 1..kMaxIdSequence-1 (nextId >= kMaxIdSequence rejects without
// modifying nextId), so the largest allocated sequence is 0xFFFFFFFE and every allocated ID
// stays parsable.
std::string allocateId(Project& project, IdKind kind);

// Returns every violation of the v2 rules (docs/data-models.md 8.4, 8.5) in traversal
// order as "message at /json/like/path"; empty means the project is valid.
std::vector<std::string> validateProject(const Project& project);

}  // namespace daw::core
