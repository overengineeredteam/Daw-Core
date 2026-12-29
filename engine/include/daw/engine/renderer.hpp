#pragma once

#include "daw/engine/render_snapshot.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace daw::engine {

struct RenderConfig {
    int sampleRate = 48000;
    int blockSize = 512;
};

struct OfflineRenderResult {
    int sampleRate = 0;
    int channels = 2;
    std::size_t frameCount = 0;
    std::vector<float> interleaved;
};

// Samples a RenderSnapshot block by block. prepare() runs on the control thread and may
// allocate or throw; renderBlock() runs on the audio thread and must not allocate, lock,
// do I/O or throw (docs/requirements.md v0.3.0 FR-2/FR-3).
class Renderer {
public:
    // The snapshot must outlive the renderer; it is read-only and never copied.
    explicit Renderer(const RenderSnapshot& snapshot);
    ~Renderer();
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;
    Renderer(Renderer&&) noexcept;
    Renderer& operator=(Renderer&&) noexcept;

    // Validates config, converts ticks to samples, resets the voice pool and cursors.
    // Throws std::invalid_argument for a non-positive sampleRate/blockSize, an invalid
    // snapshot tempoMap (via core::TempoMap), an event with an out-of-range track,
    // channel, controller or value (docs/data-models.md 12.2), an audio clip / sampler
    // source that violates docs/data-models.md 14.6 (only referenced audio sources are
    // checked), or an effect whose kind or parameter table violates docs/data-models.md
    // 15.5 (checked after the audio rules; each track's chain is built for the config
    // sample rate); any throw leaves the previous prepared state untouched.
    void prepare(const RenderConfig& config);

    // Renders min(frames, blockSize, totalFrames - currentSample) stereo frames into
    // interleaved and returns how many frames were written. Each track's post-fader
    // signal runs through its ordered effect chain before the master sum, with state
    // sitting at its prepared initial values (docs/data-models.md 15.5). Effects do not
    // extend totalFrames. The span must hold at least 2 * that count floats. Returns 0
    // once totalFrames is reached.
    std::size_t renderBlock(std::span<float> interleaved, std::size_t frames);

    // Valid after prepare(): total frames the render will produce. Follows the NoteOff/
    // CC64 sustain rules of docs/data-models.md 12.4 and extends to the end of every
    // length-bearing audio clip (docs/data-models.md 14.6).
    std::size_t totalFrames() const;

    // NoteOn events dropped because all 64 voices were busy; cleared by prepare().
    std::size_t ignoredNoteOns() const;

    // Jumps the render position to min(frame, totalFrames): clears the voice pool (including
    // filter state), moves the event cursor to the first event at or after the new position,
    // resets the automation cursors, restores each channel's CC7/CC11 state from the last
    // gain point, its CC64 sustain state from the last pedal point and its pitch-bend ratio
    // from the last bend point, all strictly before the position (channelGain set directly
    // to the target, no smoothing history; docs/data-models.md 12.5), and resets every
    // effect processor to its prepared initial state without reallocating (docs/data-models.md
    // 15.5). No note chase, no fade. Requires prepare(); before prepare() it is a defensive
    // no-op. Audio thread: no allocation, no throw.
    void locate(std::uint64_t frame);

    // Converts a tick to an absolute frame with the TempoMap saved by prepare().
    // Throws std::logic_error before prepare().
    std::uint64_t frameForTick(core::Tick tick) const;

    // Absolute frame the next renderBlock() starts at; 0 before prepare().
    std::uint64_t positionFrames() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Prepares a renderer once and loops renderBlock until totalFrames. The returned
// interleaved buffer is stereo (L, R, ...) and holds frameCount * 2 floats.
OfflineRenderResult renderOffline(const RenderSnapshot& snapshot, RenderConfig config);

}  // namespace daw::engine
