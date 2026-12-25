#include "daw/engine/playback.hpp"

#include "daw/engine/click_track.hpp"

#include <algorithm>
#include <span>
#include <utility>

namespace daw::engine {
namespace {

void writeSilence(float* interleaved, std::size_t frames) noexcept {
    for (std::size_t i = 0; i < frames * 2; ++i) {
        interleaved[i] = 0.0f;
    }
}

}  // namespace

// Owned by the control thread (new/delete) but used by the audio thread through
// active_. Declaration order is load-bearing: snapshot must be constructed before click
// and renderer and destroyed after them, because Renderer holds a reference to snapshot.
struct PlaybackSession::RenderProgram {
    RenderSnapshot snapshot;
    ClickTrack click;
    Renderer renderer;
    RenderProgram* retireNext = nullptr;

    // Control thread: builds a fully prepared program from the snapshot. May allocate or
    // throw (std::invalid_argument for an invalid config/snapshot, std::bad_alloc).
    RenderProgram(RenderSnapshot input, const RenderConfig& config)
        : snapshot(std::move(input)), click(), renderer(snapshot) {
        renderer.prepare(config);
        click.prepare(snapshot, renderer, config.sampleRate);
    }

    RenderProgram(const RenderProgram&) = delete;
    RenderProgram& operator=(const RenderProgram&) = delete;
};

PlaybackSession::PlaybackSession(RenderSnapshot snapshot, const RenderConfig& config)
    : config_(config), sampleRate_(config.sampleRate) {
    // If construction throws, the new-expression releases the memory and the partially
    // built session members destruct, so no program leaks.
    RenderProgram* program = new RenderProgram(std::move(snapshot), config);
    active_ = program;
    totalFrames_.store(program->renderer.totalFrames(), std::memory_order_relaxed);
}

PlaybackSession::~PlaybackSession() {
    // The audio device must already be stopped, so the audio thread no longer touches any
    // program. Control thread owns every delete.
    delete active_;
    delete pending_.exchange(nullptr, std::memory_order_acq_rel);
    RenderProgram* node = retiredHead_.exchange(nullptr, std::memory_order_acq_rel);
    while (node != nullptr) {
        RenderProgram* next = node->retireNext;
        delete node;
        node = next;
    }
}

void PlaybackSession::play() noexcept {
    playRequested_.store(true, std::memory_order_release);
    stopRequested_.store(false, std::memory_order_release);
}

void PlaybackSession::stop() noexcept {
    stopRequested_.store(true, std::memory_order_release);
    playRequested_.store(false, std::memory_order_release);
    metronomeResetRequest_.store(true, std::memory_order_release);
}

void PlaybackSession::locateFrame(std::uint64_t frame) noexcept {
    // kNoLocate is the "no request" sentinel, so a caller passing it must not turn into a
    // missing locate request; store the value just below it instead (10.4).
    if (frame == kNoLocate) {
        frame = kNoLocate - 1;
    }
    locateRequest_.store(frame, std::memory_order_release);
}

void PlaybackSession::setMetronomeEnabled(bool enabled) noexcept {
    metronomeEnabled_.store(enabled, std::memory_order_release);
    if (enabled) {
        metronomeResetRequest_.store(true, std::memory_order_release);
    }
}

bool PlaybackSession::metronomeEnabled() const noexcept {
    return metronomeEnabled_.load(std::memory_order_acquire);
}

bool PlaybackSession::playing() const noexcept {
    return playing_.load(std::memory_order_acquire);
}

bool PlaybackSession::finished() const noexcept {
    return finished_.load(std::memory_order_acquire);
}

std::uint64_t PlaybackSession::positionFrames() const noexcept {
    return positionFrames_.load(std::memory_order_acquire);
}

std::uint64_t PlaybackSession::totalFrames() const noexcept {
    return totalFrames_.load(std::memory_order_acquire);
}

int PlaybackSession::sampleRate() const noexcept {
    return sampleRate_.load(std::memory_order_relaxed);
}

void PlaybackSession::renderCallback(void* context, float* interleaved,
                                     std::size_t frames) noexcept {
    static_cast<PlaybackSession*>(context)->render(interleaved, frames);
}

void PlaybackSession::render(float* interleaved, std::size_t frames) noexcept {
    // Step 2: locate request. The request is clamped to the track end here; voices and the
    // metronome cursor are reset to the new position (no note chase, no fade).
    std::uint64_t frame = locateRequest_.exchange(kNoLocate, std::memory_order_acq_rel);
    if (frame != kNoLocate) {
        const std::uint64_t total = totalFrames_.load(std::memory_order_relaxed);
        if (frame > total) {
            frame = total;
        }
        active_->renderer.locate(frame);
        positionFrames_.store(frame, std::memory_order_relaxed);
        active_->click.reset(frame);
        if (frame >= total) {
            finished_.store(true, std::memory_order_relaxed);
            playing_.store(false, std::memory_order_relaxed);
        } else {
            finished_.store(false, std::memory_order_relaxed);
        }
    }

    // Step 3: stop request. Stops advancing and silences a sounding click, but keeps the
    // position and the voice pool so a later play() resumes mid-note (ADR-0003 decision 4).
    if (stopRequested_.exchange(false, std::memory_order_acq_rel)) {
        playing_.store(false, std::memory_order_relaxed);
        active_->click.reset(positionFrames_.load(std::memory_order_relaxed));
    }

    // Step 4: play request. Restart vs resume depends on the finished state at this
    // boundary, not at the time play() was called.
    if (playRequested_.exchange(false, std::memory_order_acq_rel)) {
        const bool finished = finished_.load(std::memory_order_relaxed);
        const std::uint64_t total = totalFrames_.load(std::memory_order_relaxed);
        if (finished) {
            active_->renderer.locate(0);
            positionFrames_.store(0, std::memory_order_relaxed);
            active_->click.reset(0);
            finished_.store(false, std::memory_order_relaxed);
            playing_.store(true, std::memory_order_relaxed);
        } else {
            playing_.store(true, std::memory_order_relaxed);
        }
        if (total == 0) {
            // An empty track has nothing to render: finish immediately and fall through to
            // the stopped-state silence below.
            finished_.store(true, std::memory_order_relaxed);
            playing_.store(false, std::memory_order_relaxed);
        }
    }

    // Step 5: metronome reset request (set when the metronome is switched on).
    if (metronomeResetRequest_.exchange(false, std::memory_order_acq_rel)) {
        active_->click.reset(positionFrames_.load(std::memory_order_relaxed));
    }

    // Step 6: stopped state writes silence; requests above have already taken effect and
    // the position does not advance.
    if (!playing_.load(std::memory_order_relaxed)) {
        writeSilence(interleaved, frames);
        return;
    }

    // Step 8: fill the block in segments bounded by the renderer block size and the track
    // end. play() has already handled total == 0, so position < total here.
    const std::uint64_t total = totalFrames_.load(std::memory_order_relaxed);
    std::uint64_t position = positionFrames_.load(std::memory_order_relaxed);
    const bool metronome = metronomeEnabled_.load(std::memory_order_acquire);
    const std::size_t blockSize = static_cast<std::size_t>(config_.blockSize);
    std::size_t filled = 0;
    bool ended = false;
    while (filled < frames) {
        if (position >= total) {
            ended = true;
            break;
        }
        std::size_t segment = std::min(frames - filled, blockSize);
        const std::uint64_t remaining = total - position;
        if (remaining < segment) {
            segment = static_cast<std::size_t>(remaining);
        }

        const std::size_t produced = active_->renderer.renderBlock(
            std::span<float>(interleaved + filled * 2, segment * 2), segment);
        if (produced == 0) {
            ended = true;
            break;
        }

        // Step 9: the metronome mixes on top of the segment the renderer just wrote, using
        // the segment's absolute start frame.
        if (metronome) {
            active_->click.mix(interleaved + filled * 2, produced, position);
        }

        filled += produced;
        position += produced;
        if (position >= total) {
            ended = true;
            break;
        }
    }
    // Step 10: the block-level position is published once the block is filled.
    positionFrames_.store(position, std::memory_order_relaxed);

    if (filled < frames) {
        for (std::size_t i = filled * 2; i < frames * 2; ++i) {
            interleaved[i] = 0.0f;
        }
    }
    if (ended) {
        finished_.store(true, std::memory_order_relaxed);
        playing_.store(false, std::memory_order_relaxed);
    }
}

}  // namespace daw::engine
