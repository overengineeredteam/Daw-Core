#include "test_framework.hpp"

#include "allocation_hook.hpp"
#include "platform/fake_aaudio_api.hpp"

#include "daw/platform/aaudio_device.hpp"
#include "daw/platform/audio_device.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using namespace daw::platform;
using namespace daw::test;

namespace {

std::string expectError(const std::function<void()>& fn) {
    try {
        fn();
    } catch (const std::exception& error) {
        return error.what();
    }
    throw Failure("expected an exception, none was thrown");
}

int expectedRequestFrames(int sampleRate) {
    return std::max(1, static_cast<int>(std::llround(0.02 * static_cast<double>(sampleRate))));
}

// Records the frames count of every host callback invocation and fills the
// buffer with a running sample counter so continuity across chunks is visible.
struct ChunkProbe {
    std::vector<std::size_t> frames;
    std::vector<void*> pointers;
    std::vector<float> written;
    float next = 0.0f;
};

void chunkCallback(void* context, float* interleaved, std::size_t frames) noexcept {
    auto* probe = static_cast<ChunkProbe*>(context);
    probe->frames.push_back(frames);
    probe->pointers.push_back(interleaved);
    for (std::size_t i = 0; i < frames * 2; ++i) {
        interleaved[i] = probe->next;
        probe->written.push_back(probe->next);
        probe->next += 1.0f;
    }
}

struct CountingProbe {
    std::atomic<int> calls{0};
    std::atomic<std::size_t> lastFrames{0};
    std::atomic<std::uintptr_t> lastPointer{0};
    float marker = 0.0f;
};

void countingCallback(void* context, float* interleaved, std::size_t frames) noexcept {
    auto* probe = static_cast<CountingProbe*>(context);
    probe->calls.fetch_add(1, std::memory_order_relaxed);
    probe->lastFrames.store(frames, std::memory_order_relaxed);
    probe->lastPointer.store(reinterpret_cast<std::uintptr_t>(interleaved),
                             std::memory_order_relaxed);
    for (std::size_t i = 0; i < frames * 2; ++i) {
        interleaved[i] = probe->marker;
    }
}

void noopCallback(void* /*context*/, float* interleaved, std::size_t frames) noexcept {
    for (std::size_t i = 0; i < frames * 2; ++i) {
        interleaved[i] = 0.5f;
    }
}

AaudioApi withoutField(const AaudioApi& base, std::size_t index) {
    AaudioApi api = base;
    switch (index) {
        case 0: api.createStreamBuilder = nullptr; break;
        case 1: api.builderDelete = nullptr; break;
        case 2: api.setDirection = nullptr; break;
        case 3: api.setSharingMode = nullptr; break;
        case 4: api.setFormat = nullptr; break;
        case 5: api.setChannelCount = nullptr; break;
        case 6: api.setSampleRate = nullptr; break;
        case 7: api.setPerformanceMode = nullptr; break;
        case 8: api.setDataCallback = nullptr; break;
        case 9: api.setErrorCallback = nullptr; break;
        case 10: api.openStream = nullptr; break;
        case 11: api.streamClose = nullptr; break;
        case 12: api.requestStart = nullptr; break;
        case 13: api.requestStop = nullptr; break;
        case 14: api.waitForStateChange = nullptr; break;
        case 15: api.getState = nullptr; break;
        case 16: api.getSampleRate = nullptr; break;
        case 17: api.getChannelCount = nullptr; break;
        case 18: api.getFormat = nullptr; break;
        case 19: api.getBufferSizeInFrames = nullptr; break;
        case 20: api.convertResultToText = nullptr; break;
        default: throw Failure("invalid field index");
    }
    return api;
}

}  // namespace

TEST_CASE(aaudioConstantsMatchDesign) {
    CHECK(kAaudioOk == 0);
    CHECK(kAaudioErrorBase == -900);
    CHECK(kAaudioErrorDisconnected == -899);
    CHECK(kAaudioDirectionOutput == 0);
    CHECK(kAaudioFormatPcmFloat == 2);
    CHECK(kAaudioSharingModeShared == 1);
    CHECK(kAaudioPerformanceModeLowLatency == 12);
    CHECK(kAaudioStateOpen == 2);
    CHECK(kAaudioStateStarting == 3);
    CHECK(kAaudioStateStarted == 4);
    CHECK(kAaudioStateStopping == 9);
    CHECK(kAaudioStateStopped == 10);
    CHECK(kAaudioStateClosing == 11);
    CHECK(kAaudioStateClosed == 12);
    CHECK(kAaudioCallbackContinue == 0);
    CHECK(kAaudioCallbackStop == 1);
    CHECK(kAaudioUnspecified == 0);
}

TEST_CASE(aaudioCreateConfiguresBuilderAndInfo) {
    FakeAaudio fake;
    fake.sampleRate = 48000;
    auto device = createAaudioAudioDevice(fake.api());
    CHECK(device != nullptr);
    CHECK(!device->running());

    const auto calls = fake.builderCalls();
    CHECK(calls.size() == 8U);
    CHECK(calls[0].setter == "setDirection");
    CHECK(calls[0].value == kAaudioDirectionOutput);
    CHECK(calls[1].setter == "setSharingMode");
    CHECK(calls[1].value == kAaudioSharingModeShared);
    CHECK(calls[2].setter == "setFormat");
    CHECK(calls[2].value == kAaudioFormatPcmFloat);
    CHECK(calls[3].setter == "setChannelCount");
    CHECK(calls[3].value == 2);
    CHECK(calls[4].setter == "setSampleRate");
    CHECK(calls[4].value == kAaudioUnspecified);
    CHECK(calls[5].setter == "setPerformanceMode");
    CHECK(calls[5].value == kAaudioPerformanceModeLowLatency);
    CHECK(calls[6].setter == "setDataCallback");
    CHECK(calls[7].setter == "setErrorCallback");
    CHECK(calls[6].userData != nullptr);
    CHECK(calls[6].userData == calls[7].userData);

    CHECK(fake.builderDeleteCount() == 1);
    const int openIndex = fake.callIndexOf("openStream");
    const int deleteIndex = fake.callIndexOf("builderDelete");
    CHECK(openIndex >= 0);
    CHECK(deleteIndex > openIndex);

    const AudioDeviceInfo info = device->info();
    CHECK(info.sampleRate == 48000);
    CHECK(info.channels == 2);
    CHECK(info.bufferFrames == expectedRequestFrames(48000));
    CHECK(info.bufferFrames == 960);
}

TEST_CASE(aaudioCreateRequestFramesIsAtLeastOne) {
    FakeAaudio fake;
    fake.sampleRate = 10;  // 0.02 * 10 = 0.2 rounds to 0, clamped to 1
    auto device = createAaudioAudioDevice(fake.api());
    CHECK(device->info().sampleRate == 10);
    CHECK(device->info().bufferFrames == 1);

    FakeAaudio fake2;
    fake2.sampleRate = 44100;
    auto device2 = createAaudioAudioDevice(fake2.api());
    CHECK(device2->info().bufferFrames == expectedRequestFrames(44100));
    CHECK(device2->info().bufferFrames == 882);
}

TEST_CASE(aaudioCreateRejectsIncompleteApiTable) {
    for (std::size_t i = 0; i < 20; ++i) {
        FakeAaudio probeFake;
        const AaudioApi broken = withoutField(probeFake.api(), i);
        const std::string message = expectError([&] {
            (void)createAaudioAudioDevice(broken);
        });
        CHECK(message == "aaudio: API function table is incomplete");
        CHECK(probeFake.callOrder().empty());
    }

    // convertResultToText is the only optional field.
    FakeAaudio optionalFake;
    const AaudioApi withoutText = withoutField(optionalFake.api(), 20);
    auto device = createAaudioAudioDevice(withoutText);
    CHECK(device != nullptr);
}

TEST_CASE(aaudioCreateRejectsNonFloat32Stereo) {
    {
        FakeAaudio fake;
        fake.format = 1;  // AAUDIO_FORMAT_PCM_I16
        const std::string message = expectError([&] {
            (void)createAaudioAudioDevice(fake.api());
        });
        CHECK(message == "aaudio: device format is not float32 stereo");
        CHECK(fake.lastStream() != nullptr);
        CHECK(fake.lastStream()->closeCalled);
        CHECK(fake.builderDeleteCount() == 1);
        for (auto* stream : fake.streams()) {
            CHECK(stream->callsAfterClose == 0U);
        }
    }
    {
        FakeAaudio fake;
        fake.channelCount = 1;
        const std::string message = expectError([&] {
            (void)createAaudioAudioDevice(fake.api());
        });
        CHECK(message == "aaudio: device format is not float32 stereo");
        CHECK(fake.lastStream()->closeCalled);
    }
    {
        FakeAaudio fake;
        fake.sampleRate = 0;
        const std::string message = expectError([&] {
            (void)createAaudioAudioDevice(fake.api());
        });
        CHECK(message == "aaudio: device format is not float32 stereo");
        CHECK(fake.lastStream()->closeCalled);
    }
}

TEST_CASE(aaudioCreateFailureMessages) {
    {
        FakeAaudio fake;
        fake.createStreamBuilderResult = -901;
        fake.convertText = "AAUDIO_ERROR_FAKE";
        const std::string message = expectError([&] {
            (void)createAaudioAudioDevice(fake.api());
        });
        CHECK(message == "aaudio: createStreamBuilder failed: AAUDIO_ERROR_FAKE");
        CHECK(fake.builderDeleteCount() == 0);
    }
    {
        FakeAaudio fake;
        fake.openStreamResult = -902;
        fake.convertText = "AAUDIO_ERROR_OPEN";
        const std::string message = expectError([&] {
            (void)createAaudioAudioDevice(fake.api());
        });
        CHECK(message == "aaudio: openStream failed: AAUDIO_ERROR_OPEN");
        // The builder is deleted even when openStream fails.
        CHECK(fake.builderDeleteCount() == 1);
    }
    {
        FakeAaudio fake;
        fake.openStreamResult = -902;
        fake.provideConvertResultToText = false;
        const std::string message = expectError([&] {
            (void)createAaudioAudioDevice(fake.api());
        });
        CHECK(message == "aaudio: openStream failed");
    }
    {
        FakeAaudio fake;
        fake.openStreamResult = -902;
        fake.convertText = "";
        const std::string message = expectError([&] {
            (void)createAaudioAudioDevice(fake.api());
        });
        CHECK(message == "aaudio: openStream failed");
    }
    {
        FakeAaudio fake;
        fake.openStreamResult = -902;
        fake.convertReturnsNull = true;
        const std::string message = expectError([&] {
            (void)createAaudioAudioDevice(fake.api());
        });
        CHECK(message == "aaudio: openStream failed");
    }
}

TEST_CASE(aaudioStartRejectsNullCallbackAndConsumesOnce) {
    FakeAaudio fake;
    auto device = createAaudioAudioDevice(fake.api());
    CHECK(!device->running());

    const std::string message = expectError([&] { device->start(nullptr, nullptr); });
    CHECK(message == "aaudio: callback must not be null");
    CHECK(!device->running());
    CHECK(fake.callCount("requestStart") == 0);

    const std::string again = expectError([&] { device->start(&noopCallback, nullptr); });
    CHECK(again == "aaudio: device can only be started once");
    CHECK(!device->running());
    CHECK(fake.callCount("requestStart") == 0);
}

TEST_CASE(aaudioStartReadsBufferSizeBeforeRequestStart) {
    FakeAaudio fake;
    fake.sampleRate = 48000;
    fake.bufferSizeInFrames = 720;
    auto device = createAaudioAudioDevice(fake.api());
    CHECK(device->info().bufferFrames == 960);

    CountingProbe probe;
    device->start(&countingCallback, &probe);
    CHECK(device->running());
    CHECK(device->info().bufferFrames == 720);

    const int getBufferIndex = fake.callIndexOf("getBufferSizeInFrames");
    const int startIndex = fake.callIndexOf("requestStart");
    CHECK(getBufferIndex >= 0);
    CHECK(startIndex > getBufferIndex);

    // Starting a second time is rejected whether running or stopped.
    CHECK(expectError([&] { device->start(&countingCallback, &probe); }) ==
          "aaudio: device can only be started once");
    device->stop();
    CHECK(expectError([&] { device->start(&countingCallback, &probe); }) ==
          "aaudio: device can only be started once");
}

TEST_CASE(aaudioStartFailureKeepsOnceOnly) {
    FakeAaudio fake;
    fake.requestStartResult = -903;
    fake.convertText = "AAUDIO_ERROR_START";
    auto device = createAaudioAudioDevice(fake.api());

    const std::string message = expectError([&] { device->start(&noopCallback, nullptr); });
    CHECK(message == "aaudio: requestStart failed: AAUDIO_ERROR_START");
    CHECK(!device->running());
    CHECK(expectError([&] { device->start(&noopCallback, nullptr); }) ==
          "aaudio: device can only be started once");

    // A failed start still leaves a stoppable device.
    device->stop();
    CHECK(!device->running());
}

TEST_CASE(aaudioStartFailureWithoutText) {
    FakeAaudio fake;
    fake.requestStartResult = -903;
    fake.provideConvertResultToText = false;
    auto device = createAaudioAudioDevice(fake.api());
    CHECK(expectError([&] { device->start(&noopCallback, nullptr); }) ==
          "aaudio: requestStart failed");
    CHECK(!device->running());
}

TEST_CASE(aaudioNonPositiveBufferSizeFallsBackToRequestValue) {
    for (std::int32_t reported : {0, -5}) {
        FakeAaudio fake;
        fake.sampleRate = 48000;
        fake.bufferSizeInFrames = reported;
        auto device = createAaudioAudioDevice(fake.api());
        device->start(&noopCallback, nullptr);
        CHECK(device->info().bufferFrames == 960);
        CHECK(device->info().bufferFrames == expectedRequestFrames(48000));
        device->stop();
    }
}

TEST_CASE(aaudioDataCallbackSingleChunkPassesSamePointer) {
    FakeAaudio fake;
    fake.bufferSizeInFrames = 480;
    auto device = createAaudioAudioDevice(fake.api());
    CountingProbe probe;
    probe.marker = 0.25f;
    device->start(&countingCallback, &probe);

    std::vector<float> buffer(960, -1.0f);
    const AaudioDataCallbackResult result = fake.invokeDataCallback(
        fake.lastStream(), buffer.data(), 480);
    CHECK(result == kAaudioCallbackContinue);
    CHECK(probe.calls.load() == 1);
    CHECK(probe.lastFrames.load() == 480U);
    CHECK(probe.lastPointer.load() == reinterpret_cast<std::uintptr_t>(buffer.data()));
    for (float sample : buffer) {
        CHECK(sample == 0.25f);
    }
}

TEST_CASE(aaudioDataCallbackChunksByBufferFrames) {
    FakeAaudio fake;
    fake.bufferSizeInFrames = 480;
    auto device = createAaudioAudioDevice(fake.api());
    ChunkProbe probe;
    device->start(&chunkCallback, &probe);

    std::vector<float> buffer(1000 * 2, -1.0f);
    const AaudioDataCallbackResult result = fake.invokeDataCallback(
        fake.lastStream(), buffer.data(), 1000);
    CHECK(result == kAaudioCallbackContinue);
    CHECK(probe.frames.size() == 3U);
    CHECK(probe.frames[0] == 480U);
    CHECK(probe.frames[1] == 480U);
    CHECK(probe.frames[2] == 40U);
    CHECK(probe.pointers[0] == buffer.data());
    CHECK(probe.pointers[1] == buffer.data() + 480 * 2);
    CHECK(probe.pointers[2] == buffer.data() + 960 * 2);

    // Samples written through successive chunk pointers are continuous.
    CHECK(buffer.size() == 2000U);
    for (std::size_t i = 0; i < buffer.size(); ++i) {
        CHECK(buffer[i] == static_cast<float>(i));
    }
}

TEST_CASE(aaudioDataCallbackAllocatesNothing) {
    FakeAaudio fake;
    fake.bufferSizeInFrames = 480;
    auto device = createAaudioAudioDevice(fake.api());
    CountingProbe probe;
    device->start(&countingCallback, &probe);

    std::vector<float> buffer(128 * 2, 0.0f);
    setCountAllocations(true);
    resetAllocationCount();
    const AaudioDataCallbackResult result = fake.invokeDataCallback(
        fake.lastStream(), buffer.data(), 128);
    setCountAllocations(false);
    CHECK(result == kAaudioCallbackContinue);
    CHECK(allocationCount() == 0U);
}

TEST_CASE(aaudioDataCallbackNonPositiveFramesStops) {
    FakeAaudio fake;
    auto device = createAaudioAudioDevice(fake.api());
    CountingProbe probe;
    device->start(&countingCallback, &probe);
    const AaudioDataCallbackResult result =
        fake.invokeDataCallback(fake.lastStream(), nullptr, 0);
    CHECK(result == kAaudioCallbackStop);
    CHECK(probe.calls.load() == 0);
}

TEST_CASE(aaudioErrorCallbackFlipsRunningAndStopsDataCallback) {
    FakeAaudio fake;
    fake.bufferSizeInFrames = 480;
    auto device = createAaudioAudioDevice(fake.api());
    CountingProbe probe;
    probe.marker = 0.75f;
    device->start(&countingCallback, &probe);
    CHECK(device->running());

    fake.invokeErrorCallback(fake.lastStream(), kAaudioErrorDisconnected);
    CHECK(!device->running());
    // The error callback only flips state; it never touches stream control.
    CHECK(fake.callCount("requestStop") == 0);
    CHECK(fake.callCount("streamClose") == 0);
    CHECK(fake.callCount("waitForStateChange") == 0);

    std::vector<float> buffer(480 * 2, -1.0f);
    const AaudioDataCallbackResult result = fake.invokeDataCallback(
        fake.lastStream(), buffer.data(), 480);
    CHECK(result == kAaudioCallbackStop);
    CHECK(probe.calls.load() == 0);
    for (float sample : buffer) {
        CHECK(sample == 0.0f);
    }

    // stop() is safe and idempotent after an error callback.
    device->stop();
    device->stop();
    CHECK(!device->running());
    CHECK(fake.lastStream()->closeCalled);
    CHECK(fake.lastStream()->callsAfterClose == 0U);
}

TEST_CASE(aaudioRecreateDeviceFromSameApiTable) {
    FakeAaudio fake;
    auto first = createAaudioAudioDevice(fake.api());
    CountingProbe firstProbe;
    first->start(&countingCallback, &firstProbe);
    CHECK(first->running());
    fake.invokeErrorCallback(fake.lastStream(), kAaudioErrorDisconnected);
    CHECK(!first->running());
    first->stop();
    first.reset();

    auto second = createAaudioAudioDevice(fake.api());
    CHECK(second != nullptr);
    CHECK(!second->running());
    CountingProbe secondProbe;
    second->start(&countingCallback, &secondProbe);
    CHECK(second->running());

    const auto streams = fake.streams();
    CHECK(streams.size() == 2U);
    CHECK(streams[0] != streams[1]);
    fake.invokeDataCallback(streams[1], nullptr, 0);
    (void)secondProbe;
    // The second stream is independent from the first (which was stopped).
    std::vector<float> buffer(960 * 2, -1.0f);
    CHECK(fake.invokeDataCallback(streams[1], buffer.data(), 960) == kAaudioCallbackContinue);
    CHECK(secondProbe.calls.load() == 1);
    second->stop();
    CHECK(!second->running());
}

TEST_CASE(aaudioStopOrderAndNoCallsAfterClose) {
    FakeAaudio fake;
    auto device = createAaudioAudioDevice(fake.api());
    device->start(&noopCallback, nullptr);
    device->stop();
    CHECK(!device->running());

    const int requestStopIndex = fake.callIndexOf("requestStop");
    const int closeIndex = fake.callIndexOf("streamClose");
    CHECK(requestStopIndex >= 0);
    CHECK(closeIndex > requestStopIndex);

    FakeAaudioStream* stream = fake.lastStream();
    CHECK(stream->closeCalled);
    CHECK(stream->stateAtClose == kAaudioStateStopped);
    CHECK(stream->callsAfterClose == 0U);
    const std::size_t callsBefore = stream->calls.size();

    // Idempotent: further stops touch nothing.
    device->stop();
    device->stop();
    CHECK(stream->calls.size() == callsBefore);
    CHECK(stream->callsAfterClose == 0U);
    CHECK(fake.callCount("streamClose") == 1);
}

TEST_CASE(aaudioStopPollsStateWhenRequestStopIsAsync) {
    FakeAaudio fake;
    fake.requestStopSetsStopped = false;
    auto device = createAaudioAudioDevice(fake.api());
    device->start(&noopCallback, nullptr);
    device->stop();

    CHECK(fake.callIndexOf("requestStop") >= 0);
    CHECK(fake.callIndexOf("getState") > fake.callIndexOf("requestStop"));
    CHECK(fake.callIndexOf("waitForStateChange") > fake.callIndexOf("requestStop"));
    CHECK(fake.callIndexOf("streamClose") > fake.callIndexOf("waitForStateChange"));
    CHECK(fake.lastWaitTimeoutNanos() == 100000000);
    CHECK(fake.lastStream()->stateAtClose == kAaudioStateStopped);
    CHECK(fake.lastStream()->callsAfterClose == 0U);
}

TEST_CASE(aaudioStopBeforeStartClosesStream) {
    FakeAaudio fake;
    {
        auto device = createAaudioAudioDevice(fake.api());
        CHECK(!device->running());
        device->stop();
        CHECK(!device->running());
        CHECK(fake.callIndexOf("requestStop") >= 0);
        CHECK(fake.callIndexOf("streamClose") > fake.callIndexOf("requestStop"));
        CHECK(fake.lastStream()->closeCalled);
        CHECK(fake.callCount("streamClose") == 1);
    }
    // Destructor after stop does not close again.
    CHECK(fake.callCount("streamClose") == 1);
    CHECK(fake.lastStream()->callsAfterClose == 0U);
}

TEST_CASE(aaudioDestructorStopsRunningDevice) {
    FakeAaudio fake;
    {
        auto device = createAaudioAudioDevice(fake.api());
        device->start(&noopCallback, nullptr);
        CHECK(device->running());
        CHECK(fake.callCount("requestStop") == 0);
    }
    CHECK(fake.callCount("requestStop") == 1);
    CHECK(fake.callCount("streamClose") == 1);
    CHECK(fake.lastStream()->closeCalled);
    CHECK(fake.lastStream()->stateAtClose == kAaudioStateStopped);
    CHECK(fake.lastStream()->callsAfterClose == 0U);
}

namespace {

// Host callback that blocks on a condition variable until released, recording
// the order of "host exited" vs "stop returned".
struct BlockingProbe {
    std::mutex mutex;
    std::condition_variable cv;
    bool entered = false;
    bool release = false;
    std::atomic<int> calls{0};
    std::mutex orderMutex;
    std::vector<std::string> order;
    std::atomic<bool> stopReturned{false};

    void record(const char* event) {
        std::lock_guard<std::mutex> lock(orderMutex);
        order.push_back(event);
    }
};

void blockingCallback(void* context, float* interleaved, std::size_t frames) noexcept {
    auto* probe = static_cast<BlockingProbe*>(context);
    probe->calls.fetch_add(1, std::memory_order_relaxed);
    {
        std::unique_lock<std::mutex> lock(probe->mutex);
        probe->entered = true;
        probe->cv.notify_all();
        probe->cv.wait(lock, [&] { return probe->release; });
    }
    probe->record("hostExit");
    for (std::size_t i = 0; i < frames * 2; ++i) {
        interleaved[i] = 0.0f;
    }
}

}  // namespace

TEST_CASE(aaudioStopWaitsForInFlightCallback) {
    FakeAaudio fake;
    auto device = createAaudioAudioDevice(fake.api());
    BlockingProbe probe;
    device->start(&blockingCallback, &probe);

    FakeAaudioStream* stream = fake.lastStream();
    std::thread callbackThread([&] {
        std::vector<float> buffer(960 * 2, 0.0f);
        fake.invokeDataCallback(stream, buffer.data(), 960);
    });

    {
        std::unique_lock<std::mutex> lock(probe.mutex);
        probe.cv.wait(lock, [&] { return probe.entered; });
    }

    std::atomic<bool> stopStarted{false};
    std::atomic<bool> releasedWhileStopPending{false};
    std::thread releaseThread([&] {
        // Release only once stop() has started issuing stream calls. If stop()
        // returned early (while the callback is still blocked), that is a bug.
        while (fake.callCount("requestStop") == 0 && !probe.stopReturned.load()) {
            std::this_thread::yield();
        }
        if (probe.stopReturned.load()) {
            probe.record("stopReturnedBeforeRelease");
        } else {
            releasedWhileStopPending.store(true);
        }
        {
            std::lock_guard<std::mutex> lock(probe.mutex);
            probe.release = true;
        }
        probe.cv.notify_all();
    });

    stopStarted.store(true);
    device->stop();
    probe.stopReturned.store(true);
    probe.record("stopReturned");

    releaseThread.join();
    callbackThread.join();

    CHECK(releasedWhileStopPending.load());
    CHECK(probe.calls.load() == 1);
    CHECK(!device->running());

    // The in-flight callback must have exited before stop() returned.
    int hostExitIndex = -1;
    int stopReturnedIndex = -1;
    for (std::size_t i = 0; i < probe.order.size(); ++i) {
        if (probe.order[i] == "hostExit") {
            hostExitIndex = static_cast<int>(i);
        }
        if (probe.order[i] == "stopReturned") {
            stopReturnedIndex = static_cast<int>(i);
        }
        CHECK(probe.order[i] != "stopReturnedBeforeRelease");
    }
    CHECK(hostExitIndex >= 0);
    CHECK(stopReturnedIndex > hostExitIndex);

    // After stop() returned no host callback runs again.
    std::vector<float> buffer(960 * 2, -1.0f);
    const AaudioDataCallbackResult result = fake.invokeDataCallback(stream, buffer.data(), 960);
    CHECK(result == kAaudioCallbackStop);
    CHECK(probe.calls.load() == 1);
    for (float sample : buffer) {
        CHECK(sample == 0.0f);
    }
    CHECK(stream->callsAfterClose == 0U);
    CHECK(stream->closeCalled);
}

TEST_CASE(aaudioTwoDevicesShareTableIndependently) {
    FakeAaudio fake;
    fake.bufferSizeInFrames = 480;
    auto first = createAaudioAudioDevice(fake.api());
    auto second = createAaudioAudioDevice(fake.api());
    CHECK(fake.callCount("createStreamBuilder") == 2);
    CHECK(fake.callCount("openStream") == 2);
    CHECK(fake.builderDeleteCount() == 2);

    CountingProbe firstProbe;
    CountingProbe secondProbe;
    first->start(&countingCallback, &firstProbe);
    second->start(&countingCallback, &secondProbe);
    CHECK(first->running());
    CHECK(second->running());

    const auto streams = fake.streams();
    CHECK(streams.size() == 2U);
    CHECK(streams[0] != streams[1]);

    fake.invokeErrorCallback(streams[0], kAaudioErrorDisconnected);
    CHECK(!first->running());
    CHECK(second->running());

    std::vector<float> buffer(480 * 2, -1.0f);
    CHECK(fake.invokeDataCallback(streams[1], buffer.data(), 480) == kAaudioCallbackContinue);
    CHECK(firstProbe.calls.load() == 0);
    CHECK(secondProbe.calls.load() == 1);

    first->stop();
    second->stop();
    CHECK(streams[0]->closeCalled);
    CHECK(streams[1]->closeCalled);
    CHECK(streams[0]->callsAfterClose == 0U);
    CHECK(streams[1]->callsAfterClose == 0U);
}
