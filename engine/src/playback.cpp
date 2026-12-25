#include "daw/engine/playback.hpp"

#include "daw/engine/click_track.hpp"

#include <algorithm>
#include <span>
#include <utility>

namespace daw::engine {
namespace {

std::atomic<int> gLiveRenderPrograms{0};

void writeSilence(float* interleaved, std::size_t frames) noexcept {
    for (std::size_t i = 0; i < frames * 2; ++i) {
        interleaved[i] = 0.0f;
    }
}

// Loop region converted to frames with the active program's tempo map (10.4 steps 1/2/4/7).
// valid is startFrame < endFrame, which also rejects a loop starting at or past the end.
struct LoopRange {
    std::uint64_t startFrame = 0;
    std::uint64_t endFrame = 0;
    bool valid = false;
};

LoopRange loopRangeFor(const Renderer& renderer, const std::atomic<bool>& loopEnabled,
                       const std::atomic<core::Tick>& loopStartTick,
                       const std::atomic<core::Tick>& loopEndTick, std::uint64_t total) noexcept {
    LoopRange range;
    // Acquire pairs with setLoop's release store of loopEnabled_, which happens after the
    // tick stores, so a visible enable flag guarantees the whole range is visible too.
    if (!loopEnabled.load(std::memory_order_acquire)) {
        return range;
    }
    range.startFrame = renderer.frameForTick(loopStartTick.load(std::memory_order_relaxed));
    range.endFrame = std::min(renderer.frameForTick(loopEndTick.load(std::memory_order_relaxed)),
                              total);
    range.valid = range.startFrame < range.endFrame;
    return range;
}

}  // namespace

namespace detail {

int liveRenderProgramCount() {
    return gLiveRenderPrograms.load(std::memory_order_relaxed);
}

}  // namespace detail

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
        // Counted only once fully built: a throwing constructor never reaches its
        // destructor, so the live count stays exact.
        gLiveRenderPrograms.fetch_add(1, std::memory_order_relaxed);
    }

    ~RenderProgram() {
        gLiveRenderPrograms.fetch_sub(1, std::memory_order_relaxed);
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

bool PlaybackSession::setLoop(core::Tick startTick, core::Tick endTick) noexcept {
    // Clamp first so an oversized endTick cannot overflow frameForTick later.
    const core::Tick clampedEnd = std::min(endTick, core::kMaxTick);
    if (startTick < 0 || startTick > core::kMaxTick || clampedEnd <= startTick) {
        return false;
    }
    // Ticks before the enable flag: a block boundary that sees loopEnabled_ == true also
    // sees the range stored before it.
    loopStartTick_.store(startTick, std::memory_order_release);
    loopEndTick_.store(clampedEnd, std::memory_order_release);
    loopEnabled_.store(true, std::memory_order_release);
    return true;
}

void PlaybackSession::clearLoop() noexcept {
    // Disable first so a concurrent boundary never applies a half-cleared range.
    loopEnabled_.store(false, std::memory_order_release);
    loopStartTick_.store(0, std::memory_order_relaxed);
    loopEndTick_.store(0, std::memory_order_relaxed);
}

bool PlaybackSession::loopEnabled() const noexcept {
    return loopEnabled_.load(std::memory_order_acquire);
}

core::Tick PlaybackSession::loopStartTick() const noexcept {
    return loopStartTick_.load(std::memory_order_acquire);
}

core::Tick PlaybackSession::loopEndTick() const noexcept {
    return loopEndTick_.load(std::memory_order_acquire);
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

void PlaybackSession::updateSnapshot(RenderSnapshot snapshot) {
    // Build fully before publishing: if this throws, the old pending and active programs
    // stay untouched.
    RenderProgram* program = new RenderProgram(std::move(snapshot), config_);
    // Replacing an unconsumed pending frees it on the control thread, so repeated updates
    // before the next block boundary merge into the last one.
    delete pending_.exchange(program, std::memory_order_acq_rel);
}

void PlaybackSession::collectRetired() noexcept {
    // The audio thread never touches a node again once it is linked onto retiredHead_, so
    // taking the whole chain here makes it safe to free.
    RenderProgram* node = retiredHead_.exchange(nullptr, std::memory_order_acq_rel);
    while (node != nullptr) {
        RenderProgram* next = node->retireNext;
        delete node;
        node = next;
    }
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
    // Step 1: block-boundary snapshot switch. The pending program is located at the raw
    // block-level position (not truncated; locate clamps internally when the new track is
    // shorter) and the old program is handed to the control thread through the retired
    // stack; the audio thread never deletes.
    if (RenderProgram* next = pending_.exchange(nullptr, std::memory_order_acq_rel)) {
        const std::uint64_t position = positionFrames_.load(std::memory_order_relaxed);
        next->renderer.locate(position);

        // Each program is pushed once and never reused, so ABA cannot occur.
        RenderProgram* node = active_;
        node->retireNext = retiredHead_.load(std::memory_order_relaxed);
        while (!retiredHead_.compare_exchange_weak(node->retireNext, node,
                                                   std::memory_order_acq_rel,
                                                   std::memory_order_relaxed)) {
        }

        active_ = next;
        const std::uint64_t total = static_cast<std::uint64_t>(next->renderer.totalFrames());
        totalFrames_.store(total, std::memory_order_relaxed);
        active_->click.reset(position);
        if (position >= total) {
            const LoopRange loop = loopRangeFor(active_->renderer, loopEnabled_, loopStartTick_,
                                                loopEndTick_, total);
            if (loop.valid) {
                active_->renderer.locate(loop.startFrame);
                positionFrames_.store(loop.startFrame, std::memory_order_relaxed);
                active_->click.reset(loop.startFrame);
                finished_.store(false, std::memory_order_relaxed);
            } else {
                finished_.store(true, std::memory_order_relaxed);
                playing_.store(false, std::memory_order_relaxed);
            }
        }
    }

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
            const LoopRange loop = loopRangeFor(active_->renderer, loopEnabled_, loopStartTick_,
                                                loopEndTick_, total);
            if (loop.valid) {
                active_->renderer.locate(loop.startFrame);
                positionFrames_.store(loop.startFrame, std::memory_order_relaxed);
                active_->click.reset(loop.startFrame);
                finished_.store(false, std::memory_order_relaxed);
            } else {
                finished_.store(true, std::memory_order_relaxed);
                playing_.store(false, std::memory_order_relaxed);
            }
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
            // A finished session restarts at the loop start when the loop is valid and at
            // frame 0 otherwise.
            const LoopRange loop = loopRangeFor(active_->renderer, loopEnabled_, loopStartTick_,
                                                loopEndTick_, total);
            const std::uint64_t start = loop.valid ? loop.startFrame : 0;
            active_->renderer.locate(start);
            positionFrames_.store(start, std::memory_order_relaxed);
            active_->click.reset(start);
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
    // the position does not advance. Loop changes do not touch playing, so a stopped
    // session stays silent and keeps its position even outside the loop region.
    if (!playing_.load(std::memory_order_relaxed)) {
        writeSilence(interleaved, frames);
        return;
    }

    // Step 7: loop check at the block boundary. A valid loop whose position is outside
    // [startFrame, endFrame) jumps back to startFrame; voices are cleared, no chase. The
    // range is read once per block and stays fixed for the whole block.
    const std::uint64_t total = totalFrames_.load(std::memory_order_relaxed);
    std::uint64_t position = positionFrames_.load(std::memory_order_relaxed);
    const LoopRange loop = loopRangeFor(active_->renderer, loopEnabled_, loopStartTick_,
                                        loopEndTick_, total);
    if (loop.valid && (position < loop.startFrame || position >= loop.endFrame)) {
        active_->renderer.locate(loop.startFrame);
        position = loop.startFrame;
        active_->click.reset(loop.startFrame);
    }

    // Step 8: fill the block in segments bounded by the renderer block size, the loop end
    // (only when the loop is valid) and the track end. play() has already handled total ==
    // 0, so position < total here.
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
        if (loop.valid) {
            const std::uint64_t toLoopEnd = loop.endFrame - position;
            if (toLoopEnd < segment) {
                segment = static_cast<std::size_t>(toLoopEnd);
            }
        }
        const std::uint64_t toTrackEnd = total - position;
        if (toTrackEnd < segment) {
            segment = static_cast<std::size_t>(toTrackEnd);
        }
        if (segment == 0) {
            // A zero-length segment cannot advance the position; stop instead of spinning.
            ended = true;
            break;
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
        if (loop.valid && position >= loop.endFrame) {
            // Wrap takes priority over finishing, even when endFrame == total.
            active_->renderer.locate(loop.startFrame);
            position = loop.startFrame;
            active_->click.reset(loop.startFrame);
            continue;
        }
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
