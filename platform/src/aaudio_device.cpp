#include "daw/platform/aaudio_device.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>

namespace {

using daw::platform::AaudioApi;
using daw::platform::AaudioBuilderHandle;
using daw::platform::AaudioDataCallbackResult;
using daw::platform::AaudioResult;
using daw::platform::AaudioStreamHandle;
using daw::platform::AaudioStreamState;
using daw::platform::AudioDevice;
using daw::platform::AudioDeviceInfo;
using daw::platform::AudioRenderCallback;

// 50 polls x 100 ms bounds how long stop() waits for the stream state to settle
// before closing anyway. docs/data-models.md 18.2.
constexpr int kStatePollLimit = 50;
constexpr std::int64_t kStateWaitTimeoutNanos = 100 * 1000 * 1000;

bool isComplete(const AaudioApi& api) {
    return api.createStreamBuilder != nullptr && api.builderDelete != nullptr &&
           api.setDirection != nullptr && api.setSharingMode != nullptr &&
           api.setFormat != nullptr && api.setChannelCount != nullptr &&
           api.setSampleRate != nullptr && api.setPerformanceMode != nullptr &&
           api.setDataCallback != nullptr && api.setErrorCallback != nullptr &&
           api.openStream != nullptr && api.streamClose != nullptr &&
           api.requestStart != nullptr && api.requestStop != nullptr &&
           api.waitForStateChange != nullptr && api.getState != nullptr &&
           api.getSampleRate != nullptr && api.getChannelCount != nullptr &&
           api.getFormat != nullptr && api.getBufferSizeInFrames != nullptr;
}

class AaudioDevice final : public AudioDevice {
public:
    explicit AaudioDevice(const AaudioApi& api) : api_(&api) {}

    ~AaudioDevice() override {
        stop();
    }

    AaudioDevice(const AaudioDevice&) = delete;
    AaudioDevice& operator=(const AaudioDevice&) = delete;

    // Opens and validates the stream. Only assigns stream_ once the stream is
    // known to be float32 stereo, so a failed open leaves nothing to stop.
    void open() {
        AaudioBuilderHandle builder = nullptr;
        const AaudioResult created = api_->createStreamBuilder(&builder);
        if (created != daw::platform::kAaudioOk) {
            throwFailure("createStreamBuilder", created);
        }
        api_->setDirection(builder, daw::platform::kAaudioDirectionOutput);
        api_->setSharingMode(builder, daw::platform::kAaudioSharingModeShared);
        api_->setFormat(builder, daw::platform::kAaudioFormatPcmFloat);
        api_->setChannelCount(builder, 2);
        api_->setSampleRate(builder, daw::platform::kAaudioUnspecified);
        api_->setPerformanceMode(builder, daw::platform::kAaudioPerformanceModeLowLatency);
        api_->setDataCallback(builder, &AaudioDevice::dataCallbackThunk, this);
        api_->setErrorCallback(builder, &AaudioDevice::errorCallbackThunk, this);

        AaudioStreamHandle stream = nullptr;
        const AaudioResult opened = api_->openStream(builder, &stream);
        // Builder must be deleted whether or not the stream opened (18.2 step 4).
        (void)api_->builderDelete(builder);
        if (opened != daw::platform::kAaudioOk) {
            throwFailure("openStream", opened);
        }

        const std::int32_t sampleRate = api_->getSampleRate(stream);
        const std::int32_t channelCount = api_->getChannelCount(stream);
        const std::int32_t format = api_->getFormat(stream);
        if (sampleRate <= 0 || channelCount != 2 ||
            format != daw::platform::kAaudioFormatPcmFloat) {
            (void)api_->streamClose(stream);
            throw std::runtime_error("aaudio: device format is not float32 stereo");
        }

        const int requestFrames = std::max(
            1, static_cast<int>(std::llround(0.02 * static_cast<double>(sampleRate))));
        stream_ = stream;
        requestFrames_ = requestFrames;
        bufferFrames_ = requestFrames;
        info_ = AudioDeviceInfo{sampleRate, 2, requestFrames};
    }

    AudioDeviceInfo info() const noexcept override {
        return info_;
    }

    bool running() const noexcept override {
        return running_.load(std::memory_order_acquire);
    }

    void start(AudioRenderCallback callback, void* context) override {
        // Once-only is checked and consumed before the null check, matching the
        // WASAPI backend: a rejected start still uses up the single attempt.
        if (startedOnce_) {
            throw std::runtime_error("aaudio: device can only be started once");
        }
        startedOnce_ = true;

        if (callback == nullptr) {
            throw std::runtime_error("aaudio: callback must not be null");
        }
        if (stream_ == nullptr) {
            throw std::runtime_error("aaudio: requestStart failed");
        }

        callback_ = callback;
        context_ = context;
        // Buffer size must be read before requestStart: AAudio may invoke the
        // data callback as soon as the stream starts, and the callback chunks by
        // bufferFrames_ which must therefore be >= 1 and published first.
        const std::int32_t reported = api_->getBufferSizeInFrames(stream_);
        const int bufferFrames = reported > 0 ? static_cast<int>(reported) : requestFrames_;
        bufferFrames_ = bufferFrames;
        info_.bufferFrames = bufferFrames;

        const AaudioResult result = api_->requestStart(stream_);
        if (result != daw::platform::kAaudioOk) {
            throwFailure("requestStart", result);
        }
        running_.store(true, std::memory_order_release);
    }

    void stop() noexcept override {
        // Step 1: disable the callback first so any in-flight or late data
        // callback only zero-fills and returns STOP.
        stopping_.store(true, std::memory_order_release);
        running_.store(false, std::memory_order_release);

        AaudioStreamHandle stream = stream_;
        if (stream == nullptr) {
            return;
        }

        // Step 2: request stop, then poll until the stream reaches a terminal or
        // stopping state. Return values are ignored; a failure just moves on.
        (void)api_->requestStop(stream);
        AaudioStreamState state = api_->getState(stream);
        for (int i = 0; i < kStatePollLimit &&
                        state != daw::platform::kAaudioStateStopped &&
                        state != daw::platform::kAaudioStateClosed &&
                        state != daw::platform::kAaudioStateStopping;
             ++i) {
            (void)api_->waitForStateChange(stream, state, &state, kStateWaitTimeoutNanos);
        }

        // Step 3: wait for in-flight callbacks with no upper bound. Closing while
        // a callback still runs would let it touch the host context after stop()
        // returns, breaking the 10.2 contract that no callback runs afterwards.
        while (inCallback_.load(std::memory_order_acquire) != 0) {
            std::this_thread::yield();
        }

        // Step 4: close the stream and forget it; no stream function is called
        // after this point.
        (void)api_->streamClose(stream);
        stream_ = nullptr;
    }

private:
    [[noreturn]] void throwFailure(const char* operation, AaudioResult result) const {
        std::string message = std::string("aaudio: ") + operation + " failed";
        if (api_->convertResultToText != nullptr) {
            const char* text = api_->convertResultToText(result);
            if (text != nullptr && text[0] != '\0') {
                message += ": ";
                message += text;
            }
        }
        throw std::runtime_error(message);
    }

    static AaudioDataCallbackResult dataCallbackThunk(AaudioStreamHandle /*stream*/,
                                                      void* userData, void* audioData,
                                                      std::int32_t numFrames) {
        return static_cast<AaudioDevice*>(userData)->dataCallback(audioData, numFrames);
    }

    static void errorCallbackThunk(AaudioStreamHandle /*stream*/, void* userData,
                                   AaudioResult error) {
        static_cast<AaudioDevice*>(userData)->errorCallback(error);
    }

    AaudioDataCallbackResult dataCallback(void* audioData, std::int32_t numFrames) noexcept {
        // Incremented on entry so stop() can wait for this callback to finish
        // before closing the stream and returning.
        inCallback_.fetch_add(1, std::memory_order_acq_rel);
        struct InFlightExit {
            std::atomic<int>& counter;
            ~InFlightExit() {
                counter.fetch_sub(1, std::memory_order_acq_rel);
            }
        } exitGuard{inCallback_};

        float* out = static_cast<float*>(audioData);
        if (stopping_.load(std::memory_order_acquire) ||
            error_.load(std::memory_order_acquire) != 0 || callback_ == nullptr ||
            numFrames <= 0) {
            for (std::int32_t i = 0; i < numFrames * 2; ++i) {
                out[i] = 0.0f;
            }
            return daw::platform::kAaudioCallbackStop;
        }

        // AAudio may hand over more frames than bufferFrames; chunk so the host
        // callback still sees 1 <= frames <= info().bufferFrames (10.2).
        const std::int32_t block = bufferFrames_;
        std::int32_t remaining = numFrames;
        std::ptrdiff_t offset = 0;
        while (remaining > 0) {
            const std::int32_t chunk = remaining < block ? remaining : block;
            callback_(context_, out + offset, static_cast<std::size_t>(chunk));
            offset += static_cast<std::ptrdiff_t>(chunk) * 2;
            remaining -= chunk;
        }
        return daw::platform::kAaudioCallbackContinue;
    }

    void errorCallback(AaudioResult error) noexcept {
        // AAudio forbids stopping or closing the stream from the error callback,
        // so only record the error and flip running(); the caller stops later.
        error_.store(error, std::memory_order_release);
        running_.store(false, std::memory_order_release);
    }

    const AaudioApi* api_ = nullptr;
    AaudioStreamHandle stream_ = nullptr;
    int requestFrames_ = 0;
    int bufferFrames_ = 0;
    AudioDeviceInfo info_;
    AudioRenderCallback callback_ = nullptr;
    void* context_ = nullptr;
    bool startedOnce_ = false;
    std::atomic<bool> running_{false};
    std::atomic<bool> stopping_{false};
    std::atomic<int> error_{0};
    std::atomic<int> inCallback_{0};
};

}  // namespace

namespace daw::platform {

std::unique_ptr<AudioDevice> createAaudioAudioDevice(const AaudioApi& api) {
    if (!isComplete(api)) {
        throw std::invalid_argument("aaudio: API function table is incomplete");
    }
    auto device = std::make_unique<AaudioDevice>(api);
    device->open();
    return device;
}

}  // namespace daw::platform
