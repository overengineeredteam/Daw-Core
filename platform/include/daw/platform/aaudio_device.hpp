#pragma once

#include "daw/platform/audio_device.hpp"

#include <cstdint>
#include <memory>

namespace daw::platform {

// Mirrors the Android NDK AAudio C API (<aaudio/AAudio.h>, API 26) without
// including NDK headers, so the device logic builds and is tested on every
// platform. Values must match the NDK enums; audio_device_aaudio.cpp checks
// this with static_assert on Android. See docs/data-models.md 18.1.
using AaudioBuilderHandle = void*;
using AaudioStreamHandle = void*;
using AaudioResult = std::int32_t;
using AaudioDataCallbackResult = std::int32_t;
using AaudioStreamState = std::int32_t;

using AaudioDataCallback = AaudioDataCallbackResult (*)(
    AaudioStreamHandle stream, void* userData, void* audioData, std::int32_t numFrames);
using AaudioErrorCallback = void (*)(
    AaudioStreamHandle stream, void* userData, AaudioResult error);

inline constexpr AaudioResult kAaudioOk = 0;
inline constexpr AaudioResult kAaudioErrorBase = -900;
// AAUDIO_ERROR_DISCONNECTED. For tests and callers to recognise disconnects;
// the device backend itself only checks for any non-zero error.
inline constexpr AaudioResult kAaudioErrorDisconnected = -899;

inline constexpr std::int32_t kAaudioDirectionOutput = 0;
inline constexpr std::int32_t kAaudioFormatPcmFloat = 2;
inline constexpr std::int32_t kAaudioSharingModeShared = 1;
inline constexpr std::int32_t kAaudioPerformanceModeLowLatency = 12;

inline constexpr AaudioStreamState kAaudioStateOpen = 2;
inline constexpr AaudioStreamState kAaudioStateStarting = 3;
inline constexpr AaudioStreamState kAaudioStateStarted = 4;
inline constexpr AaudioStreamState kAaudioStateStopping = 9;
inline constexpr AaudioStreamState kAaudioStateStopped = 10;
inline constexpr AaudioStreamState kAaudioStateClosing = 11;
inline constexpr AaudioStreamState kAaudioStateClosed = 12;

inline constexpr AaudioDataCallbackResult kAaudioCallbackContinue = 0;
inline constexpr AaudioDataCallbackResult kAaudioCallbackStop = 1;

inline constexpr std::int32_t kAaudioUnspecified = 0;

// All fields are raw function pointers so tests can inject a fake API table.
// Every field is required except convertResultToText (docs/data-models.md 18.1).
struct AaudioApi {
    AaudioResult (*createStreamBuilder)(AaudioBuilderHandle* outBuilder) = nullptr;
    AaudioResult (*builderDelete)(AaudioBuilderHandle builder) = nullptr;
    void (*setDirection)(AaudioBuilderHandle builder, std::int32_t direction) = nullptr;
    void (*setSharingMode)(AaudioBuilderHandle builder, std::int32_t mode) = nullptr;
    void (*setFormat)(AaudioBuilderHandle builder, std::int32_t format) = nullptr;
    void (*setChannelCount)(AaudioBuilderHandle builder, std::int32_t channels) = nullptr;
    void (*setSampleRate)(AaudioBuilderHandle builder, std::int32_t sampleRate) = nullptr;
    void (*setPerformanceMode)(AaudioBuilderHandle builder, std::int32_t mode) = nullptr;
    void (*setDataCallback)(AaudioBuilderHandle builder, AaudioDataCallback callback,
                            void* userData) = nullptr;
    void (*setErrorCallback)(AaudioBuilderHandle builder, AaudioErrorCallback callback,
                             void* userData) = nullptr;
    AaudioResult (*openStream)(AaudioBuilderHandle builder, AaudioStreamHandle* outStream) =
        nullptr;
    AaudioResult (*streamClose)(AaudioStreamHandle stream) = nullptr;
    AaudioResult (*requestStart)(AaudioStreamHandle stream) = nullptr;
    AaudioResult (*requestStop)(AaudioStreamHandle stream) = nullptr;
    AaudioResult (*waitForStateChange)(AaudioStreamHandle stream, AaudioStreamState inputState,
                                       AaudioStreamState* nextState,
                                       std::int64_t timeoutNanoseconds) = nullptr;
    AaudioStreamState (*getState)(AaudioStreamHandle stream) = nullptr;
    std::int32_t (*getSampleRate)(AaudioStreamHandle stream) = nullptr;
    std::int32_t (*getChannelCount)(AaudioStreamHandle stream) = nullptr;
    std::int32_t (*getFormat)(AaudioStreamHandle stream) = nullptr;
    std::int32_t (*getBufferSizeInFrames)(AaudioStreamHandle stream) = nullptr;
    const char* (*convertResultToText)(AaudioResult result) = nullptr;
};

// Output device backed by the given AAudio function table. The table must stay
// valid until the returned device is destroyed. The table is treated as
// stateless, so one table may back any number of independent devices.
// Throws std::invalid_argument("aaudio: API function table is incomplete") when
// a required function is null; throws std::runtime_error when opening the
// stream fails or its format is not float32 stereo. See docs/data-models.md 18.2.
// The device never stops or rebuilds itself: after an error callback running()
// is false and the caller follows the lifecycle contract in docs/data-models.md
// 18.5 (stop(), then destroy the session and device, then create a new device).
std::unique_ptr<AudioDevice> createAaudioAudioDevice(const AaudioApi& api);

}  // namespace daw::platform
