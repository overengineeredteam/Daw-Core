#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace daw::core {

// Musical time unit; all project positions are absolute ticks from project start.
using Tick = std::int64_t;

inline constexpr int kProjectPpq = 960;
// Largest value a 4-byte SMF VLQ can carry; keeps exported delta times encodable.
inline constexpr Tick kMaxTick = 0x0FFFFFFF;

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

struct Note {
    int pitch = 60;       // 0..127
    int velocity = 100;   // 1..127; NoteOn with velocity 0 is a NoteOff
    int channel = 0;      // 0..15
    Tick startTick = 0;   // absolute project tick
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
    Tick tick = 0;  // absolute project tick
    ControlEventType type = ControlEventType::ControlChange;
    int channel = 0;  // 0..15
    int number = 0;   // CC controller or poly-pressure pitch
    int value = 0;    // CC value, pitch bend 0..16383, pressure
    int program = 0;  // Program Change program number

    bool operator==(const ControlEvent&) const = default;
};

struct Track {
    std::string name;
    std::vector<Note> notes;
    std::vector<ControlEvent> controlEvents;

    bool operator==(const Track&) const = default;
};

struct Project {
    int ppq = kProjectPpq;
    std::vector<TempoEvent> tempoMap;
    std::vector<TimeSignatureEvent> timeSignatures;
    std::vector<KeySignatureEvent> keySignatures;
    std::vector<Track> tracks;

    bool operator==(const Project&) const = default;
};

std::string_view controlEventTypeName(ControlEventType type);
std::optional<ControlEventType> parseControlEventType(std::string_view type);
int controlEventTypeOrder(ControlEventType type);

// Canonical ordering (docs/data-models.md 2.9). Used on import, JSON load, and export.
bool noteLess(const Note& left, const Note& right);
bool controlEventLess(const ControlEvent& left, const ControlEvent& right);
void sortNotes(std::vector<Note>& notes);
void sortControlEvents(std::vector<ControlEvent>& controlEvents);

}  // namespace daw::core
