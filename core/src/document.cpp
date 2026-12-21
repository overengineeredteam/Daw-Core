#include "daw/core/document.hpp"

#include <algorithm>

namespace daw::core {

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

int controlEventTypeOrder(ControlEventType type) {
    return static_cast<int>(type);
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

void sortNotes(std::vector<Note>& notes) {
    std::stable_sort(notes.begin(), notes.end(), noteLess);
}

void sortControlEvents(std::vector<ControlEvent>& controlEvents) {
    std::stable_sort(controlEvents.begin(), controlEvents.end(), controlEventLess);
}

}  // namespace daw::core
