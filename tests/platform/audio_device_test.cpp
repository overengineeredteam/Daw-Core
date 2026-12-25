#include "test_framework.hpp"

#include "platform/fake_audio_device.hpp"

#include "daw/platform/audio_device.hpp"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <type_traits>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstring>
#include <mmreg.h>

#include "wasapi_format.hpp"
#endif

using namespace daw::platform;
using namespace daw::test;

namespace {

static_assert(!std::is_copy_constructible_v<AudioDevice>);
static_assert(!std::is_copy_assignable_v<AudioDevice>);
static_assert(!std::is_move_constructible_v<AudioDevice>);
static_assert(!std::is_move_assignable_v<AudioDevice>);
static_assert(!std::is_copy_constructible_v<FakeDevice>);
static_assert(!std::is_move_constructible_v<FakeDevice>);
static_assert(std::has_virtual_destructor_v<AudioDevice>);

struct CallbackProbe {
    int calls = 0;
    std::size_t frames = 0;
    float marker = 0.0f;
};

void probeCallback(void* context, float* interleaved, std::size_t frames) noexcept {
    auto* probe = static_cast<CallbackProbe*>(context);
    ++probe->calls;
    probe->frames = frames;
    for (std::size_t i = 0; i < frames * 2; ++i) {
        interleaved[i] = probe->marker;
    }
}

}  // namespace

TEST_CASE(audioDeviceInfoDefaults) {
    const AudioDeviceInfo info{};
    CHECK(info.sampleRate == 48000);
    CHECK(info.channels == 2);
    CHECK(info.bufferFrames == 0);
}

#ifndef _WIN32

TEST_CASE(createDefaultAudioDeviceThrowsOnNonWindows) {
    bool threw = false;
    try {
        (void)createDefaultAudioDevice();
    } catch (const std::runtime_error&) {
        threw = true;
    }
    CHECK(threw);
}

#endif

TEST_CASE(fakeDeviceStartStopAndInfo) {
    const AudioDeviceInfo configured{44100, 2, 882};
    FakeDevice device(configured);
    CHECK(!device.running());
    CHECK(device.startCalls() == 0);
    CHECK(device.info().sampleRate == 44100);
    CHECK(device.info().channels == 2);
    CHECK(device.info().bufferFrames == 882);

    CallbackProbe probe;
    device.start(&probeCallback, &probe);
    CHECK(device.running());
    CHECK(device.startCalls() == 1);

    bool threw = false;
    try {
        device.start(&probeCallback, &probe);
    } catch (const std::runtime_error&) {
        threw = true;
    }
    CHECK(threw);

    device.pump();
    CHECK(probe.calls == 1);
    CHECK(probe.frames == 882);
    CHECK(device.callbackCount() == 1);
    CHECK(device.lastFrames() == 882);

    device.stop();
    CHECK(!device.running());
    CHECK(device.stopCalls() == 1);

    // stop() is idempotent.
    device.stop();
    device.stop();
    CHECK(!device.running());
    CHECK(device.stopCalls() == 3);

    // Restarting after stop() throws; each instance starts once.
    threw = false;
    try {
        device.start(&probeCallback, &probe);
    } catch (const std::runtime_error&) {
        threw = true;
    }
    CHECK(threw);
    CHECK(!device.running());

    // No callbacks after stop().
    threw = false;
    try {
        device.pump();
    } catch (const std::logic_error&) {
        threw = true;
    }
    CHECK(threw);
    CHECK(probe.calls == 1);
}

TEST_CASE(fakeDeviceDoesNotRewriteCallbackFrames) {
    FakeDevice device(AudioDeviceInfo{48000, 2, 960});
    CallbackProbe probe;
    probe.marker = 0.25f;
    device.start(&probeCallback, &probe);

    device.pump(48);
    CHECK(probe.frames == 48);
    CHECK(device.lastFrames() == 48);
    CHECK(device.buffer().size() == 96);

    device.pump(960);
    CHECK(probe.frames == 960);
    CHECK(device.lastFrames() == 960);
    CHECK(device.buffer().size() == 1920);

    const std::size_t frames = 480;
    device.pump(frames);
    CHECK(probe.frames == frames);
    CHECK(device.lastFrames() == frames);
    CHECK(device.buffer().size() == frames * 2);
    CHECK(device.callbackCount() == 3);
}

TEST_CASE(fakeDevicePumpWithoutStartThrows) {
    FakeDevice device(AudioDeviceInfo{48000, 2, 480});
    bool threw = false;
    try {
        device.pump();
    } catch (const std::logic_error&) {
        threw = true;
    }
    CHECK(threw);
    CHECK(device.callbackCount() == 0);
}

TEST_CASE(fakeDeviceRejectsNullCallback) {
    FakeDevice device;
    bool threw = false;
    try {
        device.start(nullptr, nullptr);
    } catch (const std::runtime_error&) {
        threw = true;
    }
    CHECK(threw);
    CHECK(!device.running());
    CHECK(device.startCalls() == 0);
}

TEST_CASE(fakeDeviceGetterInfoMatchesConfiguration) {
    const AudioDeviceInfo configured{96000, 2, 1920};
    FakeDevice first(configured);
    const FakeDevice second(configured);
    const FakeDevice third;
    const AudioDevice* base = &first;
    CHECK(base->info().sampleRate == 96000);
    CHECK(base->info().bufferFrames == 1920);
    CHECK(first.info().channels == 2);
    CHECK(base->running() == false);
    CHECK(base->info().sampleRate == second.info().sampleRate);
    CHECK(third.info().bufferFrames == 0);
}

#ifdef _WIN32

namespace {

// KSDATAFORMAT_SUBTYPE_PCM (00000001-0000-0010-8000-00aa00389b71); the float
// subtype comes from wasapi_format.hpp.
const GUID kSubtypePcm = {
    0x00000001U, 0x0000U, 0x0010U,
    {0x80U, 0x00U, 0x00U, 0xaaU, 0x00U, 0x38U, 0x9bU, 0x71U},
};

WAVEFORMATEXTENSIBLE makeExtensibleFormat(std::uint16_t tag, std::uint16_t channels,
                                          std::uint16_t bits, const GUID& subformat) {
    WAVEFORMATEXTENSIBLE format{};
    format.Format.wFormatTag = static_cast<WORD>(tag);
    format.Format.nChannels = channels;
    format.Format.nSamplesPerSec = 48000;
    format.Format.wBitsPerSample = bits;
    format.Format.nBlockAlign =
        static_cast<WORD>(channels * (bits / 8));
    format.Format.nAvgBytesPerSec =
        format.Format.nSamplesPerSec * format.Format.nBlockAlign;
    format.Format.cbSize =
        static_cast<WORD>(sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX));
    format.Samples.wValidBitsPerSample = bits;
    format.SubFormat = subformat;
    return format;
}

WAVEFORMATEX baseFormat(std::uint16_t tag, std::uint16_t channels, std::uint16_t bits) {
    WAVEFORMATEX format{};
    format.wFormatTag = static_cast<WORD>(tag);
    format.nChannels = channels;
    format.nSamplesPerSec = 48000;
    format.wBitsPerSample = bits;
    format.nBlockAlign = static_cast<WORD>(channels * (bits / 8));
    format.nAvgBytesPerSec = format.nSamplesPerSec * format.nBlockAlign;
    format.cbSize = 0;
    return format;
}

}  // namespace

TEST_CASE(isSupportedMixFormatAcceptsFloat32Stereo) {
    WAVEFORMATEX format = baseFormat(WAVE_FORMAT_IEEE_FLOAT, 2, 32);
    CHECK(daw::platform::detail::isSupportedMixFormat(format));

    const WAVEFORMATEXTENSIBLE extended =
        makeExtensibleFormat(WAVE_FORMAT_EXTENSIBLE, 2, 32,
                             daw::platform::detail::kIeeeFloatSubtype);
    CHECK(daw::platform::detail::isSupportedMixFormat(extended.Format));
}

TEST_CASE(isSupportedMixFormatRejectsUnsupportedFormats) {
    // PCM (integer) tag.
    WAVEFORMATEX pcm = baseFormat(WAVE_FORMAT_PCM, 2, 32);
    CHECK(!daw::platform::detail::isSupportedMixFormat(pcm));

    // Unsupported tag.
    WAVEFORMATEX adpcm = baseFormat(WAVE_FORMAT_ADPCM, 2, 32);
    CHECK(!daw::platform::detail::isSupportedMixFormat(adpcm));

    // Non-stereo (mono / 6 channels).
    WAVEFORMATEX mono = baseFormat(WAVE_FORMAT_IEEE_FLOAT, 1, 32);
    CHECK(!daw::platform::detail::isSupportedMixFormat(mono));
    WAVEFORMATEX six = baseFormat(WAVE_FORMAT_IEEE_FLOAT, 6, 32);
    CHECK(!daw::platform::detail::isSupportedMixFormat(six));

    // Not 32-bit.
    WAVEFORMATEX bits16 = baseFormat(WAVE_FORMAT_IEEE_FLOAT, 2, 16);
    CHECK(!daw::platform::detail::isSupportedMixFormat(bits16));
    WAVEFORMATEX bits64 = baseFormat(WAVE_FORMAT_IEEE_FLOAT, 2, 64);
    CHECK(!daw::platform::detail::isSupportedMixFormat(bits64));

    // EXTENSIBLE with a non-float subformat.
    const WAVEFORMATEXTENSIBLE extensiblePcm =
        makeExtensibleFormat(WAVE_FORMAT_EXTENSIBLE, 2, 32, kSubtypePcm);
    CHECK(!daw::platform::detail::isSupportedMixFormat(extensiblePcm.Format));

    // EXTENSIBLE with a short/missing extension is rejected.
    WAVEFORMATEX shortExtensible = baseFormat(WAVE_FORMAT_EXTENSIBLE, 2, 32);
    shortExtensible.cbSize = 0;
    CHECK(!daw::platform::detail::isSupportedMixFormat(shortExtensible));
}

TEST_CASE(createDefaultAudioDeviceInfoMatchesRequestedBuffer) {
    std::unique_ptr<AudioDevice> device;
    try {
        device = createDefaultAudioDevice();
    } catch (const std::runtime_error&) {
        // No default output endpoint on this machine; acceptable.
        return;
    }
    CHECK(device != nullptr);
    CHECK(!device->running());
    const AudioDeviceInfo info = device->info();
    CHECK(info.channels == 2);
    CHECK(info.sampleRate > 0);
    const int expected =
        static_cast<int>(std::llround(0.02 * static_cast<double>(info.sampleRate)));
    CHECK(info.bufferFrames == expected);
}

#endif
