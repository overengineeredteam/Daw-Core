#pragma once

#include "daw/platform/aaudio_device.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

namespace daw::test {

using daw::platform::AaudioApi;
using daw::platform::AaudioBuilderHandle;
using daw::platform::AaudioDataCallback;
using daw::platform::AaudioDataCallbackResult;
using daw::platform::AaudioErrorCallback;
using daw::platform::AaudioResult;
using daw::platform::AaudioStreamHandle;
using daw::platform::AaudioStreamState;

// Header-only fake of the Android AAudio C API. One FakeAaudio object owns a
// function table (api()) that can back any number of devices created with
// createAaudioAudioDevice(); every createStreamBuilder()/openStream() pair
// yields distinct handles so devices do not alias each other.
//
// createStreamBuilder and convertResultToText take no handle, so they find the
// owning fake through a thread-local pointer installed by api(); call api()
// on the thread that creates the device.

struct FakeBuilderCall {
    std::string setter;
    std::int64_t value = 0;
    const void* userData = nullptr;
};

struct FakeAaudioBuilder {
    class FakeAaudio* owner = nullptr;
    bool deleted = false;
    AaudioDataCallback dataCallback = nullptr;
    void* dataUserData = nullptr;
    AaudioErrorCallback errorCallback = nullptr;
    void* errorUserData = nullptr;
};

struct FakeAaudioStream {
    class FakeAaudio* owner = nullptr;
    AaudioStreamState state = daw::platform::kAaudioStateOpen;
    bool closed = false;
    std::int32_t sampleRate = 0;
    std::int32_t channelCount = 2;
    std::int32_t format = daw::platform::kAaudioFormatPcmFloat;
    std::int32_t bufferSizeInFrames = 0;
    AaudioDataCallback dataCallback = nullptr;
    void* dataUserData = nullptr;
    AaudioErrorCallback errorCallback = nullptr;
    void* errorUserData = nullptr;
    std::vector<std::string> calls;
    std::uint64_t callsAfterClose = 0;
    bool closeCalled = false;
    AaudioStreamState stateAtClose = -1;
    std::atomic<int> dataInvocations{0};
    std::atomic<int> errorInvocations{0};
};

class FakeAaudio {
public:
    // Configurable behaviour; set before creating/starting devices.
    std::int32_t sampleRate = 48000;
    std::int32_t channelCount = 2;
    std::int32_t format = daw::platform::kAaudioFormatPcmFloat;
    std::int32_t bufferSizeInFrames = 960;
    AaudioResult createStreamBuilderResult = daw::platform::kAaudioOk;
    AaudioResult openStreamResult = daw::platform::kAaudioOk;
    AaudioResult requestStartResult = daw::platform::kAaudioOk;
    AaudioResult requestStopResult = daw::platform::kAaudioOk;
    // When false, requestStop() leaves the state unchanged so stop() has to
    // poll getState()/waitForStateChange(); waitForStateChange() then moves the
    // stream to STOPPED.
    bool requestStopSetsStopped = true;
    AaudioResult streamCloseResult = daw::platform::kAaudioOk;
    bool provideConvertResultToText = true;
    std::string convertText = "AAUDIO_ERROR_FAKE";
    bool convertReturnsNull = false;

    FakeAaudio() {
        api_.createStreamBuilder = &FakeAaudio::createStreamBuilderThunk;
        api_.builderDelete = &FakeAaudio::builderDeleteThunk;
        api_.setDirection = &FakeAaudio::setDirectionThunk;
        api_.setSharingMode = &FakeAaudio::setSharingModeThunk;
        api_.setFormat = &FakeAaudio::setFormatThunk;
        api_.setChannelCount = &FakeAaudio::setChannelCountThunk;
        api_.setSampleRate = &FakeAaudio::setSampleRateThunk;
        api_.setPerformanceMode = &FakeAaudio::setPerformanceModeThunk;
        api_.setDataCallback = &FakeAaudio::setDataCallbackThunk;
        api_.setErrorCallback = &FakeAaudio::setErrorCallbackThunk;
        api_.openStream = &FakeAaudio::openStreamThunk;
        api_.streamClose = &FakeAaudio::streamCloseThunk;
        api_.requestStart = &FakeAaudio::requestStartThunk;
        api_.requestStop = &FakeAaudio::requestStopThunk;
        api_.waitForStateChange = &FakeAaudio::waitForStateChangeThunk;
        api_.getState = &FakeAaudio::getStateThunk;
        api_.getSampleRate = &FakeAaudio::getSampleRateThunk;
        api_.getChannelCount = &FakeAaudio::getChannelCountThunk;
        api_.getFormat = &FakeAaudio::getFormatThunk;
        api_.getBufferSizeInFrames = &FakeAaudio::getBufferSizeInFramesThunk;
        api_.convertResultToText = &FakeAaudio::convertResultToTextThunk;
    }

    FakeAaudio(const FakeAaudio&) = delete;
    FakeAaudio& operator=(const FakeAaudio&) = delete;

    const AaudioApi& api() {
        tlsCurrent() = this;
        if (!provideConvertResultToText) {
            api_.convertResultToText = nullptr;
        } else {
            api_.convertResultToText = &FakeAaudio::convertResultToTextThunk;
        }
        return api_;
    }

    // Builder/stream calls in the order they happened, e.g. "createStreamBuilder",
    // "setDirection=0", "openStream", "builderDelete", "getBufferSizeInFrames",
    // "requestStart", "requestStop", "getState", "streamClose".
    std::vector<std::string> callOrder() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return callOrder_;
    }

    std::vector<FakeBuilderCall> builderCalls() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return builderCalls_;
    }

    int builderDeleteCount() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return builderDeleteCount_;
    }

    int createStreamBuilderCount() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return createStreamBuilderCount_;
    }

    std::int64_t lastWaitTimeoutNanos() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return lastWaitTimeoutNanos_;
    }

    std::vector<FakeAaudioStream*> streams() const {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<FakeAaudioStream*> result;
        result.reserve(streams_.size());
        for (const auto& stream : streams_) {
            result.push_back(stream.get());
        }
        return result;
    }

    FakeAaudioStream* lastStream() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return streams_.empty() ? nullptr : streams_.back().get();
    }

    int callIndexOf(const std::string& entry) const {
        std::lock_guard<std::mutex> lock(mutex_);
        for (std::size_t i = 0; i < callOrder_.size(); ++i) {
            if (callOrder_[i] == entry) {
                return static_cast<int>(i);
            }
        }
        return -1;
    }

    int callCount(const std::string& entry) const {
        std::lock_guard<std::mutex> lock(mutex_);
        int count = 0;
        for (const auto& call : callOrder_) {
            if (call == entry) {
                ++count;
            }
        }
        return count;
    }

    // Manually drives the stream's data callback, as AAudio would from its
    // audio thread. Safe to call from another thread while stop() runs.
    AaudioDataCallbackResult invokeDataCallback(FakeAaudioStream* stream, void* audioData,
                                                std::int32_t numFrames) {
        AaudioDataCallback callback = nullptr;
        void* userData = nullptr;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            callback = stream->dataCallback;
            userData = stream->dataUserData;
        }
        if (callback == nullptr) {
            throw std::logic_error("FakeAaudio: no data callback was registered");
        }
        stream->dataInvocations.fetch_add(1, std::memory_order_relaxed);
        return callback(stream, userData, audioData, numFrames);
    }

    // Manually drives the stream's error callback (e.g. kAaudioErrorDisconnected).
    void invokeErrorCallback(FakeAaudioStream* stream, AaudioResult error) {
        AaudioErrorCallback callback = nullptr;
        void* userData = nullptr;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            callback = stream->errorCallback;
            userData = stream->errorUserData;
        }
        if (callback == nullptr) {
            throw std::logic_error("FakeAaudio: no error callback was registered");
        }
        stream->errorInvocations.fetch_add(1, std::memory_order_relaxed);
        callback(stream, userData, error);
    }

private:
    static FakeAaudio*& tlsCurrent() {
        static thread_local FakeAaudio* current = nullptr;
        return current;
    }

    void recordCallLocked(const std::string& entry) {
        callOrder_.push_back(entry);
    }

    void recordStreamCallLocked(FakeAaudioStream* stream, const char* name) {
        recordCallLocked(name);
        stream->calls.push_back(name);
        if (stream->closed) {
            ++stream->callsAfterClose;
        }
    }

    static void recordSetter(AaudioBuilderHandle handle, const char* name, std::int64_t value) {
        auto* builder = static_cast<FakeAaudioBuilder*>(handle);
        FakeAaudio* self = builder->owner;
        std::lock_guard<std::mutex> lock(self->mutex_);
        self->builderCalls_.push_back(FakeBuilderCall{name, value, nullptr});
        self->recordCallLocked(std::string(name) + "=" + std::to_string(value));
    }

    static AaudioResult createStreamBuilderThunk(AaudioBuilderHandle* outBuilder) {
        FakeAaudio* self = tlsCurrent();
        std::lock_guard<std::mutex> lock(self->mutex_);
        ++self->createStreamBuilderCount_;
        self->recordCallLocked("createStreamBuilder");
        if (self->createStreamBuilderResult != daw::platform::kAaudioOk) {
            if (outBuilder != nullptr) {
                *outBuilder = nullptr;
            }
            return self->createStreamBuilderResult;
        }
        auto builder = std::make_unique<FakeAaudioBuilder>();
        builder->owner = self;
        FakeAaudioBuilder* raw = builder.get();
        self->builders_.push_back(std::move(builder));
        if (outBuilder != nullptr) {
            *outBuilder = raw;
        }
        return daw::platform::kAaudioOk;
    }

    static AaudioResult builderDeleteThunk(AaudioBuilderHandle handle) {
        auto* builder = static_cast<FakeAaudioBuilder*>(handle);
        FakeAaudio* self = builder->owner;
        std::lock_guard<std::mutex> lock(self->mutex_);
        ++self->builderDeleteCount_;
        builder->deleted = true;
        self->recordCallLocked("builderDelete");
        return daw::platform::kAaudioOk;
    }

    static void setDirectionThunk(AaudioBuilderHandle handle, std::int32_t direction) {
        recordSetter(handle, "setDirection", direction);
    }

    static void setSharingModeThunk(AaudioBuilderHandle handle, std::int32_t mode) {
        recordSetter(handle, "setSharingMode", mode);
    }

    static void setFormatThunk(AaudioBuilderHandle handle, std::int32_t format) {
        recordSetter(handle, "setFormat", format);
    }

    static void setChannelCountThunk(AaudioBuilderHandle handle, std::int32_t channels) {
        recordSetter(handle, "setChannelCount", channels);
    }

    static void setSampleRateThunk(AaudioBuilderHandle handle, std::int32_t sampleRate) {
        recordSetter(handle, "setSampleRate", sampleRate);
    }

    static void setPerformanceModeThunk(AaudioBuilderHandle handle, std::int32_t mode) {
        recordSetter(handle, "setPerformanceMode", mode);
    }

    static void setDataCallbackThunk(AaudioBuilderHandle handle, AaudioDataCallback callback,
                                     void* userData) {
        auto* builder = static_cast<FakeAaudioBuilder*>(handle);
        FakeAaudio* self = builder->owner;
        std::lock_guard<std::mutex> lock(self->mutex_);
        builder->dataCallback = callback;
        builder->dataUserData = userData;
        self->builderCalls_.push_back(
            FakeBuilderCall{"setDataCallback", callback != nullptr ? 1 : 0, userData});
        self->recordCallLocked("setDataCallback");
    }

    static void setErrorCallbackThunk(AaudioBuilderHandle handle, AaudioErrorCallback callback,
                                      void* userData) {
        auto* builder = static_cast<FakeAaudioBuilder*>(handle);
        FakeAaudio* self = builder->owner;
        std::lock_guard<std::mutex> lock(self->mutex_);
        builder->errorCallback = callback;
        builder->errorUserData = userData;
        self->builderCalls_.push_back(
            FakeBuilderCall{"setErrorCallback", callback != nullptr ? 1 : 0, userData});
        self->recordCallLocked("setErrorCallback");
    }

    static AaudioResult openStreamThunk(AaudioBuilderHandle handle,
                                        AaudioStreamHandle* outStream) {
        auto* builder = static_cast<FakeAaudioBuilder*>(handle);
        FakeAaudio* self = builder->owner;
        std::lock_guard<std::mutex> lock(self->mutex_);
        self->recordCallLocked("openStream");
        if (self->openStreamResult != daw::platform::kAaudioOk) {
            if (outStream != nullptr) {
                *outStream = nullptr;
            }
            return self->openStreamResult;
        }
        auto stream = std::make_unique<FakeAaudioStream>();
        stream->owner = self;
        stream->state = daw::platform::kAaudioStateOpen;
        stream->sampleRate = self->sampleRate;
        stream->channelCount = self->channelCount;
        stream->format = self->format;
        stream->bufferSizeInFrames = self->bufferSizeInFrames;
        stream->dataCallback = builder->dataCallback;
        stream->dataUserData = builder->dataUserData;
        stream->errorCallback = builder->errorCallback;
        stream->errorUserData = builder->errorUserData;
        FakeAaudioStream* raw = stream.get();
        self->streams_.push_back(std::move(stream));
        if (outStream != nullptr) {
            *outStream = raw;
        }
        return daw::platform::kAaudioOk;
    }

    static AaudioResult streamCloseThunk(AaudioStreamHandle handle) {
        auto* stream = static_cast<FakeAaudioStream*>(handle);
        FakeAaudio* self = stream->owner;
        std::lock_guard<std::mutex> lock(self->mutex_);
        self->recordStreamCallLocked(stream, "streamClose");
        if (!stream->closed) {
            stream->stateAtClose = stream->state;
            stream->state = daw::platform::kAaudioStateClosed;
            stream->closed = true;
            stream->closeCalled = true;
        }
        return self->streamCloseResult;
    }

    static AaudioResult requestStartThunk(AaudioStreamHandle handle) {
        auto* stream = static_cast<FakeAaudioStream*>(handle);
        FakeAaudio* self = stream->owner;
        std::lock_guard<std::mutex> lock(self->mutex_);
        self->recordStreamCallLocked(stream, "requestStart");
        if (self->requestStartResult != daw::platform::kAaudioOk) {
            return self->requestStartResult;
        }
        if (!stream->closed) {
            stream->state = daw::platform::kAaudioStateStarted;
        }
        return daw::platform::kAaudioOk;
    }

    static AaudioResult requestStopThunk(AaudioStreamHandle handle) {
        auto* stream = static_cast<FakeAaudioStream*>(handle);
        FakeAaudio* self = stream->owner;
        std::lock_guard<std::mutex> lock(self->mutex_);
        self->recordStreamCallLocked(stream, "requestStop");
        if (!stream->closed && self->requestStopSetsStopped) {
            stream->state = daw::platform::kAaudioStateStopped;
        }
        return self->requestStopResult;
    }

    static AaudioResult waitForStateChangeThunk(AaudioStreamHandle handle,
                                                AaudioStreamState inputState,
                                                AaudioStreamState* nextState,
                                                std::int64_t timeoutNanoseconds) {
        auto* stream = static_cast<FakeAaudioStream*>(handle);
        FakeAaudio* self = stream->owner;
        std::lock_guard<std::mutex> lock(self->mutex_);
        self->lastWaitTimeoutNanos_ = timeoutNanoseconds;
        self->recordStreamCallLocked(stream, "waitForStateChange");
        if (!stream->closed && stream->state == inputState) {
            stream->state = daw::platform::kAaudioStateStopped;
        }
        if (nextState != nullptr) {
            *nextState = stream->state;
        }
        return daw::platform::kAaudioOk;
    }

    static AaudioStreamState getStateThunk(AaudioStreamHandle handle) {
        auto* stream = static_cast<FakeAaudioStream*>(handle);
        FakeAaudio* self = stream->owner;
        std::lock_guard<std::mutex> lock(self->mutex_);
        self->recordStreamCallLocked(stream, "getState");
        return stream->state;
    }

    static std::int32_t getSampleRateThunk(AaudioStreamHandle handle) {
        auto* stream = static_cast<FakeAaudioStream*>(handle);
        FakeAaudio* self = stream->owner;
        std::lock_guard<std::mutex> lock(self->mutex_);
        self->recordStreamCallLocked(stream, "getSampleRate");
        return stream->sampleRate;
    }

    static std::int32_t getChannelCountThunk(AaudioStreamHandle handle) {
        auto* stream = static_cast<FakeAaudioStream*>(handle);
        FakeAaudio* self = stream->owner;
        std::lock_guard<std::mutex> lock(self->mutex_);
        self->recordStreamCallLocked(stream, "getChannelCount");
        return stream->channelCount;
    }

    static std::int32_t getFormatThunk(AaudioStreamHandle handle) {
        auto* stream = static_cast<FakeAaudioStream*>(handle);
        FakeAaudio* self = stream->owner;
        std::lock_guard<std::mutex> lock(self->mutex_);
        self->recordStreamCallLocked(stream, "getFormat");
        return stream->format;
    }

    static std::int32_t getBufferSizeInFramesThunk(AaudioStreamHandle handle) {
        auto* stream = static_cast<FakeAaudioStream*>(handle);
        FakeAaudio* self = stream->owner;
        std::lock_guard<std::mutex> lock(self->mutex_);
        self->recordStreamCallLocked(stream, "getBufferSizeInFrames");
        return stream->bufferSizeInFrames;
    }

    static const char* convertResultToTextThunk(AaudioResult /*result*/) {
        FakeAaudio* self = tlsCurrent();
        if (self == nullptr || self->convertReturnsNull) {
            return nullptr;
        }
        return self->convertText.c_str();
    }

    mutable std::mutex mutex_;
    AaudioApi api_;
    std::vector<std::unique_ptr<FakeAaudioBuilder>> builders_;
    std::vector<std::unique_ptr<FakeAaudioStream>> streams_;
    std::vector<FakeBuilderCall> builderCalls_;
    std::vector<std::string> callOrder_;
    int builderDeleteCount_ = 0;
    int createStreamBuilderCount_ = 0;
    std::int64_t lastWaitTimeoutNanos_ = 0;
};

}  // namespace daw::test
