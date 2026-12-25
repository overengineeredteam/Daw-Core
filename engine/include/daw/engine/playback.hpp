#pragma once

#include "daw/engine/renderer.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace daw::engine {

// Reserved sentinel for the pending locate request: the audio thread treats this value as
// "no request", so locateFrame() never stores it (docs/data-models.md 10.4).
inline constexpr std::uint64_t kNoLocate = std::numeric_limits<std::uint64_t>::max();

// Transport and streaming state on top of Renderer for realtime playback
// (docs/data-models.md 10.4). Control-thread methods only publish atomic requests; the
// audio thread applies them at the next block boundary, so playing()/finished()/
// positionFrames() reflect the state after the most recent render().
class PlaybackSession {
public:
    // Control thread. Prepares the first RenderProgram from the snapshot (may allocate or
    // throw). Throws std::invalid_argument for an invalid RenderConfig or snapshot and
    // std::bad_alloc on allocation failure.
    PlaybackSession(RenderSnapshot snapshot, const RenderConfig& config);
    // Must run after the audio device has stopped: releases the active program, any
    // pending program and the whole retired chain.
    ~PlaybackSession();
    PlaybackSession(const PlaybackSession&) = delete;
    PlaybackSession& operator=(const PlaybackSession&) = delete;
    PlaybackSession(PlaybackSession&&) = delete;
    PlaybackSession& operator=(PlaybackSession&&) = delete;

    // Posts a play request; whether playback restarts or resumes is decided at the next
    // block boundary from the finished state there.
    void play() noexcept;
    // Posts a stop request that keeps the position and voices, and realigns the metronome.
    void stop() noexcept;
    // Posts a raw locate request (applied, clamped to totalFrames, at the next boundary).
    void locateFrame(std::uint64_t frame) noexcept;

    // Loop region [startTick, endTick), applied at the next block boundary. endTick is
    // clamped to core::kMaxTick first; returns false and leaves the loop unchanged when
    // startTick < 0, startTick > kMaxTick or the clamped endTick <= startTick.
    bool setLoop(core::Tick startTick, core::Tick endTick) noexcept;
    // Turns the loop off and zeroes both ticks.
    void clearLoop() noexcept;
    bool loopEnabled() const noexcept;
    core::Tick loopStartTick() const noexcept;
    core::Tick loopEndTick() const noexcept;

    // Turning the metronome on realigns its cursor to the current position at the next
    // block boundary; turning it off stops mixing immediately.
    void setMetronomeEnabled(bool enabled) noexcept;
    bool metronomeEnabled() const noexcept;

    // Control thread. Prepares a new program from snapshot and publishes it as the pending
    // switch applied at the next render() block boundary, keeping the position. May allocate
    // or throw; on failure pending_ and the active program are unchanged. Replaced pending
    // programs are freed before returning.
    void updateSnapshot(RenderSnapshot snapshot);
    // Control thread. Frees every program retired by block-boundary switches.
    void collectRetired() noexcept;

    bool playing() const noexcept;
    bool finished() const noexcept;
    std::uint64_t positionFrames() const noexcept;
    std::uint64_t totalFrames() const noexcept;
    int sampleRate() const noexcept;

    // AudioDevice callback entry point: forwards context to render().
    static void renderCallback(void* context, float* interleaved, std::size_t frames) noexcept;

    // Audio thread. Fills frames stereo pairs into interleaved, applying pending requests
    // at the block boundary. Never allocates, locks, does I/O, throws or deletes.
    void render(float* interleaved, std::size_t frames) noexcept;

private:
    // Defined in playback.cpp so the header stays free of ClickTrack and Renderer details.
    struct RenderProgram;

    RenderConfig config_;
    std::atomic<bool> playing_{false};
    std::atomic<bool> playRequested_{false};
    std::atomic<bool> stopRequested_{false};
    std::atomic<bool> finished_{false};
    std::atomic<std::uint64_t> positionFrames_{0};
    std::atomic<std::uint64_t> totalFrames_{0};
    std::atomic<int> sampleRate_{0};
    // Loop state is three independent atomics (10.4): setLoop writes the ticks before the
    // enable flag so a boundary that sees loopEnabled_ == true also sees a full range.
    std::atomic<bool> loopEnabled_{false};
    std::atomic<core::Tick> loopStartTick_{0};
    std::atomic<core::Tick> loopEndTick_{0};
    std::atomic<bool> metronomeEnabled_{false};
    std::atomic<bool> metronomeResetRequest_{false};
    RenderProgram* active_ = nullptr;
    std::atomic<RenderProgram*> pending_{nullptr};
    std::atomic<RenderProgram*> retiredHead_{nullptr};
    std::atomic<std::uint64_t> locateRequest_{kNoLocate};

    // Every atomic shared with the audio thread must be lock-free (CLAUDE.md rule 3).
    static_assert(std::atomic<bool>::is_always_lock_free);
    static_assert(std::atomic<int>::is_always_lock_free);
    static_assert(std::atomic<std::uint64_t>::is_always_lock_free);
    static_assert(std::atomic<core::Tick>::is_always_lock_free);
    static_assert(std::atomic<RenderProgram*>::is_always_lock_free);
};

namespace detail {

// Test-only hook: number of live RenderProgram objects. Not part of the public contract.
int liveRenderProgramCount();

}  // namespace detail

}  // namespace daw::engine
