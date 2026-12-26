#pragma once

#include "daw/core/document.hpp"
#include "daw/engine/synth_preset.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace daw::engine {

// Numeric values define same-tick ordering: NoteOff must precede NoteOn so that a
// note ending where another begins frees its voice before the new one claims it.
enum class RenderEventKind {
    ControlChange = 0,
    PitchBend = 1,
    NoteOff = 2,
    NoteOn = 3,
};

struct RenderAutomationLane {
    std::string parameter;
    std::vector<core::AutomationPoint> points;

    bool operator==(const RenderAutomationLane&) const = default;
};

struct RenderTrack {
    double gain = 1.0;
    double pan = 0.0;
    bool audible = true;
    SynthPreset preset;
    std::vector<RenderAutomationLane> automation;

    bool operator==(const RenderTrack&) const = default;
};

struct RenderEvent {
    core::Tick tick = 0;
    RenderEventKind kind = RenderEventKind::NoteOn;
    std::size_t trackIndex = 0;
    int pitch = 0;
    int velocity = 0;
    std::uint32_t noteInstance = 0;
    int channel = 0;
    int controller = 0;
    int value = 0;

    bool operator==(const RenderEvent&) const = default;
};

struct RenderSnapshot {
    int ppq = core::kProjectPpq;
    core::Tick endTick = 0;
    std::vector<core::TempoEvent> tempoMap;
    std::vector<core::TimeSignatureEvent> timeSignatures;
    std::vector<RenderTrack> tracks;
    std::vector<RenderEvent> events;
};

// Runs on the control thread: may allocate and throws std::invalid_argument when a
// track's gain/pan or instrument reference is invalid, or when an expanded control event
// (CC7/CC11/CC64 or PitchBend) has an out-of-range tick, channel or value. All values are
// copied so the snapshot stays valid if the Project changes later.
RenderSnapshot buildRenderSnapshot(const core::Project& project);

}  // namespace daw::engine
