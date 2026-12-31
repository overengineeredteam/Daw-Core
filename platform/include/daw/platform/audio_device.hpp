#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>

namespace daw::platform {

// Interleaved float32 stereo: frames * 2 samples, left/right alternating.
// Called from the audio thread; must be noexcept and must not allocate, lock,
// perform file I/O, throw, or block. See docs/data-models.md 10.2.
using AudioRenderCallback =
    void (*)(void* context, float* interleaved, std::size_t frames) noexcept;

// bufferFrames is the request value before start(); after a successful start()
// it holds the device's actual buffer size. 0 means unknown.
// See docs/data-models.md 10.2 (AudioDeviceInfo).
struct AudioDeviceInfo {
    int sampleRate = 48000;
    int channels = 2;
    int bufferFrames = 0;
};

// Platform audio output abstraction. The device owns the audio thread; the
// host owns the callback context and must keep it alive until stop() returns.
// Android lifecycle contract (device errors, audio focus loss, background):
// see docs/data-models.md 18.5; stop() must return before the host destroys the
// callback context (10.6).
class AudioDevice {
public:
    virtual ~AudioDevice() = default;

    AudioDevice(const AudioDevice&) = delete;
    AudioDevice& operator=(const AudioDevice&) = delete;
    AudioDevice(AudioDevice&&) = delete;
    AudioDevice& operator=(AudioDevice&&) = delete;

    // sampleRate and channels are valid before start(); bufferFrames is the
    // request value before start() and the actual device buffer afterwards.
    virtual AudioDeviceInfo info() const noexcept = 0;

    // False before start(), after stop(), and after the audio thread exits
    // because of an error.
    virtual bool running() const noexcept = 0;

    // Control thread. Each device instance can only be started once; starting
    // while running or after stop() throws std::runtime_error. On failure the
    // device releases its resources and running() is false.
    virtual void start(AudioRenderCallback callback, void* context) = 0;

    // Control thread. Idempotent; joins the audio thread before returning, so
    // no callback runs after stop() returns. The destructor stops a running
    // device automatically. stop() must return before the callback context or a
    // PlaybackSession is destroyed (docs/data-models.md 10.6, 18.5).
    virtual void stop() noexcept = 0;

protected:
    AudioDevice() = default;
};

// Windows: default output endpoint via WASAPI shared mode.
// Other platforms: throws std::runtime_error.
std::unique_ptr<AudioDevice> createDefaultAudioDevice();

}  // namespace daw::platform
