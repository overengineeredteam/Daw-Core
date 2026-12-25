#pragma once

#include "daw/platform/audio_device.hpp"

#include <cstddef>
#include <stdexcept>
#include <vector>

namespace daw::test {

// Header-only fake AudioDevice for tests that must not open real hardware.
// The test drives the audio callback manually with pump(). Header-only mirrors
// tests/smf_builder.hpp so CLI tests and platform tests can share it.
class FakeDevice final : public daw::platform::AudioDevice {
public:
    FakeDevice() = default;

    // pumpFrames overrides info.bufferFrames as the block size used by pump();
    // it defaults to info.bufferFrames, and 0 means no implicit pump size.
    explicit FakeDevice(daw::platform::AudioDeviceInfo info, int pumpFrames = 0)
        : info_(info),
          pumpFrames_(pumpFrames > 0 ? pumpFrames : info.bufferFrames) {
        if (info_.bufferFrames < 0 || pumpFrames_ < 0) {
            throw std::invalid_argument("FakeDevice: negative frame count");
        }
    }

    daw::platform::AudioDeviceInfo info() const noexcept override {
        return info_;
    }

    bool running() const noexcept override {
        return running_;
    }

    void start(daw::platform::AudioRenderCallback callback,
               void* context) override {
        if (callback == nullptr) {
            throw std::runtime_error("FakeDevice: callback must not be null");
        }
        if (startCalls_ > 0) {
            throw std::runtime_error("FakeDevice: device can only be started once");
        }
        ++startCalls_;
        callback_ = callback;
        context_ = context;
        running_ = true;
    }

    void stop() noexcept override {
        ++stopCalls_;
        running_ = false;
    }

    // Runs the callback once for the configured pump frame count.
    void pump() {
        if (pumpFrames_ <= 0) {
            throw std::logic_error("FakeDevice: pump() has no configured frame count");
        }
        pump(static_cast<std::size_t>(pumpFrames_));
    }

    // Runs the callback once for frames frames. Throws std::logic_error when
    // not running, matching a real backend which never calls back after stop().
    void pump(std::size_t frames) {
        if (!running_ || callback_ == nullptr) {
            throw std::logic_error("FakeDevice: pump() requires a running device");
        }
        if (frames == 0) {
            throw std::logic_error("FakeDevice: pump() needs at least one frame");
        }
        if (info_.bufferFrames > 0 && frames > static_cast<std::size_t>(info_.bufferFrames)) {
            throw std::logic_error("FakeDevice: pump() exceeds bufferFrames");
        }
        buffer_.assign(frames * 2, 0.0f);
        callback_(context_, buffer_.data(), frames);
        ++callbackCount_;
        lastFrames_ = frames;
    }

    int startCalls() const noexcept {
        return startCalls_;
    }

    int stopCalls() const noexcept {
        return stopCalls_;
    }

    int callbackCount() const noexcept {
        return callbackCount_;
    }

    std::size_t lastFrames() const noexcept {
        return lastFrames_;
    }

    const std::vector<float>& buffer() const noexcept {
        return buffer_;
    }

private:
    daw::platform::AudioDeviceInfo info_;
    int pumpFrames_ = 0;
    daw::platform::AudioRenderCallback callback_ = nullptr;
    void* context_ = nullptr;
    bool running_ = false;
    int startCalls_ = 0;
    int stopCalls_ = 0;
    int callbackCount_ = 0;
    std::size_t lastFrames_ = 0;
    std::vector<float> buffer_;
};

}  // namespace daw::test
