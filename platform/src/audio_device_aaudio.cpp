// Android-only adapter: wraps the NDK AAudio C API in an AaudioApi table so the
// device logic in aaudio_device.cpp stays free of NDK headers and is testable on
// every platform. See docs/data-models.md 18.1 and 18.2.
#include "daw/platform/aaudio_device.hpp"

#include <aaudio/AAudio.h>

#include <cstdint>
#include <memory>

namespace {

using namespace daw::platform;

static_assert(kAaudioOk == AAUDIO_OK);
static_assert(kAaudioErrorBase == AAUDIO_ERROR_BASE);
static_assert(kAaudioErrorDisconnected == AAUDIO_ERROR_DISCONNECTED);
static_assert(kAaudioDirectionOutput == AAUDIO_DIRECTION_OUTPUT);
static_assert(kAaudioFormatPcmFloat == AAUDIO_FORMAT_PCM_FLOAT);
static_assert(kAaudioSharingModeShared == AAUDIO_SHARING_MODE_SHARED);
static_assert(kAaudioPerformanceModeLowLatency == AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
static_assert(kAaudioStateOpen == AAUDIO_STREAM_STATE_OPEN);
static_assert(kAaudioStateStarting == AAUDIO_STREAM_STATE_STARTING);
static_assert(kAaudioStateStarted == AAUDIO_STREAM_STATE_STARTED);
static_assert(kAaudioStateStopping == AAUDIO_STREAM_STATE_STOPPING);
static_assert(kAaudioStateStopped == AAUDIO_STREAM_STATE_STOPPED);
static_assert(kAaudioStateClosing == AAUDIO_STREAM_STATE_CLOSING);
static_assert(kAaudioStateClosed == AAUDIO_STREAM_STATE_CLOSED);
static_assert(kAaudioCallbackContinue == AAUDIO_CALLBACK_RESULT_CONTINUE);
static_assert(kAaudioCallbackStop == AAUDIO_CALLBACK_RESULT_STOP);
static_assert(kAaudioUnspecified == AAUDIO_UNSPECIFIED);

AAudioStreamBuilder* builderOf(AaudioBuilderHandle builder) noexcept {
    return static_cast<AAudioStreamBuilder*>(builder);
}

AAudioStream* streamOf(AaudioStreamHandle stream) noexcept {
    return static_cast<AAudioStream*>(stream);
}

AaudioResult createStreamBuilder(AaudioBuilderHandle* outBuilder) {
    return AAudio_createStreamBuilder(reinterpret_cast<AAudioStreamBuilder**>(outBuilder));
}

AaudioResult builderDelete(AaudioBuilderHandle builder) {
    return AAudioStreamBuilder_delete(builderOf(builder));
}

void setDirection(AaudioBuilderHandle builder, std::int32_t direction) {
    AAudioStreamBuilder_setDirection(builderOf(builder), direction);
}

void setSharingMode(AaudioBuilderHandle builder, std::int32_t mode) {
    AAudioStreamBuilder_setSharingMode(builderOf(builder), mode);
}

void setFormat(AaudioBuilderHandle builder, std::int32_t format) {
    AAudioStreamBuilder_setFormat(builderOf(builder), format);
}

void setChannelCount(AaudioBuilderHandle builder, std::int32_t channels) {
    AAudioStreamBuilder_setChannelCount(builderOf(builder), channels);
}

void setSampleRate(AaudioBuilderHandle builder, std::int32_t sampleRate) {
    AAudioStreamBuilder_setSampleRate(builderOf(builder), sampleRate);
}

void setPerformanceMode(AaudioBuilderHandle builder, std::int32_t mode) {
    AAudioStreamBuilder_setPerformanceMode(builderOf(builder), mode);
}

void setDataCallback(AaudioBuilderHandle builder, AaudioDataCallback callback, void* userData) {
    // The callback's stream argument is never used by AaudioDevice; AAudio passes
    // the same userData pointer set here through to the callback.
    AAudioStreamBuilder_setDataCallback(
        builderOf(builder),
        reinterpret_cast<AAudioStream_dataCallback>(callback), userData);
}

void setErrorCallback(AaudioBuilderHandle builder, AaudioErrorCallback callback, void* userData) {
    AAudioStreamBuilder_setErrorCallback(
        builderOf(builder),
        reinterpret_cast<AAudioStream_errorCallback>(callback), userData);
}

AaudioResult openStream(AaudioBuilderHandle builder, AaudioStreamHandle* outStream) {
    return AAudioStreamBuilder_openStream(builderOf(builder),
                                          reinterpret_cast<AAudioStream**>(outStream));
}

AaudioResult streamClose(AaudioStreamHandle stream) {
    return AAudioStream_close(streamOf(stream));
}

AaudioResult requestStart(AaudioStreamHandle stream) {
    return AAudioStream_requestStart(streamOf(stream));
}

AaudioResult requestStop(AaudioStreamHandle stream) {
    return AAudioStream_requestStop(streamOf(stream));
}

AaudioResult waitForStateChange(AaudioStreamHandle stream, AaudioStreamState inputState,
                                AaudioStreamState* nextState, std::int64_t timeoutNanoseconds) {
    return AAudioStream_waitForStateChange(streamOf(stream), inputState, nextState,
                                           timeoutNanoseconds);
}

AaudioStreamState getState(AaudioStreamHandle stream) {
    return AAudioStream_getState(streamOf(stream));
}

std::int32_t getSampleRate(AaudioStreamHandle stream) {
    return AAudioStream_getSampleRate(streamOf(stream));
}

std::int32_t getChannelCount(AaudioStreamHandle stream) {
    return AAudioStream_getChannelCount(streamOf(stream));
}

std::int32_t getFormat(AaudioStreamHandle stream) {
    return AAudioStream_getFormat(streamOf(stream));
}

std::int32_t getBufferSizeInFrames(AaudioStreamHandle stream) {
    return AAudioStream_getBufferSizeInFrames(streamOf(stream));
}

const char* convertResultToText(AaudioResult result) {
    return AAudio_convertResultToText(result);
}

AaudioApi realAaudioApi() {
    AaudioApi api;
    api.createStreamBuilder = &createStreamBuilder;
    api.builderDelete = &builderDelete;
    api.setDirection = &setDirection;
    api.setSharingMode = &setSharingMode;
    api.setFormat = &setFormat;
    api.setChannelCount = &setChannelCount;
    api.setSampleRate = &setSampleRate;
    api.setPerformanceMode = &setPerformanceMode;
    api.setDataCallback = &setDataCallback;
    api.setErrorCallback = &setErrorCallback;
    api.openStream = &openStream;
    api.streamClose = &streamClose;
    api.requestStart = &requestStart;
    api.requestStop = &requestStop;
    api.waitForStateChange = &waitForStateChange;
    api.getState = &getState;
    api.getSampleRate = &getSampleRate;
    api.getChannelCount = &getChannelCount;
    api.getFormat = &getFormat;
    api.getBufferSizeInFrames = &getBufferSizeInFrames;
    api.convertResultToText = &convertResultToText;
    return api;
}

}  // namespace

namespace daw::platform {

std::unique_ptr<AudioDevice> createDefaultAudioDevice() {
    return createAaudioAudioDevice(realAaudioApi());
}

}  // namespace daw::platform
