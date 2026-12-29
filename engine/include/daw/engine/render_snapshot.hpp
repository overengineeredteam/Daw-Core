#pragma once

#include "daw/core/document.hpp"
#include "daw/engine/synth_preset.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace daw::engine {

// Decoded stereo PCM supplied by the caller for one Project.audioSources entry. The table
// lets the engine stay off the filesystem (docs/decisions/0007, decision 3).
struct AudioSourceBuffer {
    int sampleRate = 48000;
    std::size_t frameCount = 0;
    std::shared_ptr<const std::vector<float>> interleaved;
};

using AudioSourceTable = std::map<std::string, AudioSourceBuffer>;

struct RenderAudioSource {
    std::string id;
    int sampleRate = 48000;
    std::size_t frameCount = 0;
    std::shared_ptr<const std::vector<float>> interleaved;

    bool operator==(const RenderAudioSource&) const = default;
};

struct RenderAudioClip {
    core::Tick startTick = 0;
    core::Tick lengthTicks = 0;
    std::size_t trackIndex = 0;
    std::size_t sourceIndex = 0;
    core::Tick sourceOffsetTicks = 0;
    double gain = 1.0;
    core::Tick fadeInTicks = 0;
    core::Tick fadeOutTicks = 0;
    bool loopEnabled = false;
    core::Tick loopTicks = 0;

    bool operator==(const RenderAudioClip&) const = default;
};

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
    // Index into RenderSnapshot::audioSources for builtin.sampler tracks; -1 otherwise.
    int samplerSourceIndex = -1;
    // Ordered insert chain (docs/data-models.md 15.1); array order is chain order and is
    // never sorted. Defaulted so existing aggregate initialization stays valid.
    std::vector<core::Effect> effects = {};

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
    // Only sources referenced by an audio clip or a sampler track, sorted by id.
    std::vector<RenderAudioSource> audioSources;
    // Audio clips in track order then canonical clip order.
    std::vector<RenderAudioClip> audioClips;
};

// Runs on the control thread: may allocate and throws std::invalid_argument when a
// track's gain/pan or instrument reference is invalid, or when an expanded control event
// (CC7/CC11/CC64 or PitchBend) has an out-of-range tick, channel or value. All values are
// copied so the snapshot stays valid if the Project changes later. Throws
// "render snapshot: audio data is required for '<sourceId>'" when the project references
// audio (an audio clip or a builtin.sampler track) because no PCM table was supplied.
RenderSnapshot buildRenderSnapshot(const core::Project& project);

// Same as above, resolving referenced audio sources (audio clips and builtin.sampler
// tracks) from Project.audioSources metadata and the supplied PCM table
// (docs/data-models.md 14.6). Unreferenced table entries are ignored and not validated.
RenderSnapshot buildRenderSnapshot(const core::Project& project, const AudioSourceTable& audio);

}  // namespace daw::engine
