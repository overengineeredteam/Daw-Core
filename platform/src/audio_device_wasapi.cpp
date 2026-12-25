// MinGW declares the WASAPI GUIDs (CLSID_MMDeviceEnumerator, IID_IAudioClient,
// ...) only as extern references; initguid.h turns them into selectany
// definitions so the backend needs no extra import library.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <initguid.h>

#include <audioclient.h>
#include <avrt.h>
#include <mmdeviceapi.h>
#include <mmreg.h>

#include "daw/platform/audio_device.hpp"
#include "wasapi_format.hpp"

#include <atomic>
#include <cmath>
#include <cstddef>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>

namespace {

using daw::platform::AudioDevice;
using daw::platform::AudioDeviceInfo;
using daw::platform::AudioRenderCallback;

struct CoTaskMemDeleter {
    void operator()(WAVEFORMATEX* format) const noexcept {
        CoTaskMemFree(format);
    }
};

template <typename T>
class ComPtr {
public:
    ComPtr() = default;
    ~ComPtr() {
        reset();
    }

    ComPtr(const ComPtr&) = delete;
    ComPtr& operator=(const ComPtr&) = delete;

    T* get() const noexcept {
        return pointer_;
    }

    T* operator->() const noexcept {
        return pointer_;
    }

    explicit operator bool() const noexcept {
        return pointer_ != nullptr;
    }

    T** put() noexcept {
        reset();
        return &pointer_;
    }

    void reset() noexcept {
        if (pointer_ != nullptr) {
            pointer_->Release();
            pointer_ = nullptr;
        }
    }

private:
    T* pointer_ = nullptr;
};

// Balances CoInitializeEx for the lifetime of the device. RPC_E_CHANGED_MODE
// means the calling thread already has an apartment (e.g. an STA UI thread);
// that existing initialization must not be balanced by CoUninitialize.
class ComApartment {
public:
    ComApartment() {
        const HRESULT result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (result == S_OK || result == S_FALSE) {
            initialized_ = true;
            return;
        }
        if (result == RPC_E_CHANGED_MODE) {
            return;
        }
        throwHresult("CoInitializeEx", result);
    }

    ~ComApartment() {
        if (initialized_) {
            CoUninitialize();
        }
    }

    ComApartment(const ComApartment&) = delete;
    ComApartment& operator=(const ComApartment&) = delete;

private:
    static void throwHresult(const char* operation, HRESULT result) {
        throw std::runtime_error(
            std::string("wasapi: ") + operation + " failed (hr=" +
            std::to_string(static_cast<long long>(result)) + ")");
    }

    bool initialized_ = false;
};

[[noreturn]] void throwHresult(const char* operation, HRESULT result) {
    throw std::runtime_error(
        std::string("wasapi: ") + operation + " failed (hr=" +
        std::to_string(static_cast<long long>(result)) + ")");
}

void checkHresult(HRESULT result, const char* operation) {
    if (FAILED(result)) {
        throwHresult(operation, result);
    }
}

// 20 ms shared-mode buffer request; the device may round it to its period.
constexpr REFERENCE_TIME kBufferDuration = 20 * 10000;

class WasapiDevice final : public AudioDevice {
public:
    WasapiDevice() {
        initialize();
    }

    WasapiDevice(const WasapiDevice&) = delete;
    WasapiDevice& operator=(const WasapiDevice&) = delete;

    ~WasapiDevice() override {
        stop();
    }

    AudioDeviceInfo info() const noexcept override {
        return info_;
    }

    bool running() const noexcept override {
        return running_.load(std::memory_order_acquire);
    }

    void start(AudioRenderCallback callback, void* context) override {
        if (startedOnce_) {
            throw std::runtime_error("wasapi: device can only be started once");
        }
        startedOnce_ = true;

        try {
            if (callback == nullptr) {
                throw std::runtime_error("wasapi: callback must not be null");
            }
            if (!client_ || !mixFormat_) {
                throw std::runtime_error("wasapi: device has no audio client");
            }
            if (!daw::platform::detail::isSupportedMixFormat(*mixFormat_)) {
                throw std::runtime_error(
                    "wasapi: mix format is not float32 stereo");
            }
            checkHresult(
                client_->Initialize(
                    AUDCLNT_SHAREMODE_SHARED,
                    AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
                    kBufferDuration,
                    0,
                    mixFormat_.get(),
                    nullptr),
                "IAudioClient::Initialize");

            UINT32 bufferFrames = 0;
            checkHresult(
                client_->GetBufferSize(&bufferFrames),
                "IAudioClient::GetBufferSize");
            if (bufferFrames == 0U) {
                throw std::runtime_error("wasapi: device buffer size is zero");
            }
            if (bufferFrames > static_cast<UINT32>(std::numeric_limits<int>::max())) {
                throw std::runtime_error("wasapi: device buffer is too large");
            }
            bufferFrames_ = bufferFrames;
            info_.bufferFrames = static_cast<int>(bufferFrames);

            bufferEvent_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            if (bufferEvent_ == nullptr) {
                throw std::runtime_error("wasapi: CreateEvent failed");
            }
            checkHresult(
                client_->SetEventHandle(bufferEvent_),
                "IAudioClient::SetEventHandle");
            checkHresult(
                client_->GetService(
                    IID_IAudioRenderClient,
                    reinterpret_cast<void**>(renderClient_.put())),
                "IAudioClient::GetService(IAudioRenderClient)");

            callback_ = callback;
            context_ = context;

            // WASAPI plays whatever is in the shared buffer as soon as Start()
            // runs, so the first block is rendered before starting the stream.
            BYTE* data = nullptr;
            checkHresult(
                renderClient_->GetBuffer(bufferFrames_, &data),
                "IAudioRenderClient::GetBuffer(prefill)");
            callback_(
                context_,
                reinterpret_cast<float*>(data),
                static_cast<std::size_t>(bufferFrames_));
            checkHresult(
                renderClient_->ReleaseBuffer(bufferFrames_, 0),
                "IAudioRenderClient::ReleaseBuffer(prefill)");

            checkHresult(client_->Start(), "IAudioClient::Start");
            started_ = true;

            running_.store(true, std::memory_order_release);
            try {
                thread_ = std::thread(&WasapiDevice::audioThreadMain, this);
            } catch (const std::exception& error) {
                throw std::runtime_error(
                    std::string("wasapi: audio thread creation failed: ") +
                    error.what());
            }
        } catch (...) {
            releaseResources();
            throw;
        }
    }

    void stop() noexcept override {
        releaseResources();
    }

private:
    void initialize() {
        checkHresult(
            CoCreateInstance(
                CLSID_MMDeviceEnumerator,
                nullptr,
                CLSCTX_ALL,
                IID_IMMDeviceEnumerator,
                reinterpret_cast<void**>(enumerator_.put())),
            "CoCreateInstance(MMDeviceEnumerator)");
        checkHresult(
            enumerator_->GetDefaultAudioEndpoint(
                eRender, eConsole, device_.put()),
            "GetDefaultAudioEndpoint");
        checkHresult(
            device_->Activate(
                IID_IAudioClient,
                CLSCTX_ALL,
                nullptr,
                reinterpret_cast<void**>(client_.put())),
            "IMMDevice::Activate(IAudioClient)");

        WAVEFORMATEX* rawFormat = nullptr;
        checkHresult(
            client_->GetMixFormat(&rawFormat),
            "IAudioClient::GetMixFormat");
        if (rawFormat == nullptr) {
            throw std::runtime_error("wasapi: GetMixFormat returned null");
        }
        mixFormat_.reset(rawFormat);

        info_.sampleRate = static_cast<int>(mixFormat_->nSamplesPerSec);
        info_.channels = 2;
        info_.bufferFrames = static_cast<int>(
            std::llround(0.02 * static_cast<double>(info_.sampleRate)));
    }

    void releaseResources() noexcept {
        running_.store(false, std::memory_order_release);
        if (bufferEvent_ != nullptr) {
            SetEvent(bufferEvent_);
        }
        if (thread_.joinable()) {
            try {
                thread_.join();
            } catch (...) {
                // stop() is noexcept and called from the destructor.
            }
        }
        if (started_ && client_) {
            (void)client_->Stop();
            started_ = false;
        }
        if (bufferEvent_ != nullptr) {
            CloseHandle(bufferEvent_);
            bufferEvent_ = nullptr;
        }
        renderClient_.reset();
        client_.reset();
        device_.reset();
        enumerator_.reset();
        mixFormat_.reset();
    }

    void audioThreadMain() noexcept {
        const HRESULT comResult = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        const bool comInitialized = SUCCEEDED(comResult);

        DWORD taskIndex = 0;
        HANDLE avrtHandle =
            AvSetMmThreadCharacteristicsW(L"Pro Audio", &taskIndex);

        while (running_.load(std::memory_order_acquire)) {
            const DWORD waitResult = WaitForSingleObject(bufferEvent_, 100);
            if (!running_.load(std::memory_order_acquire)) {
                break;
            }
            if (waitResult != WAIT_OBJECT_0) {
                if (waitResult == WAIT_FAILED) {
                    break;
                }
                continue;
            }

            UINT32 padding = 0;
            if (FAILED(client_->GetCurrentPadding(&padding))) {
                break;
            }
            if (padding >= bufferFrames_) {
                continue;
            }

            const UINT32 available = bufferFrames_ - padding;
            BYTE* data = nullptr;
            if (FAILED(renderClient_->GetBuffer(available, &data))) {
                break;
            }
            callback_(
                context_,
                reinterpret_cast<float*>(data),
                static_cast<std::size_t>(available));
            if (FAILED(renderClient_->ReleaseBuffer(available, 0))) {
                break;
            }
        }

        if (avrtHandle != nullptr) {
            (void)AvRevertMmThreadCharacteristics(avrtHandle);
        }
        if (comInitialized) {
            CoUninitialize();
        }
        running_.store(false, std::memory_order_release);
    }

    // Declared first so COM stays initialized until every interface is released.
    ComApartment com_;
    ComPtr<IMMDeviceEnumerator> enumerator_;
    ComPtr<IMMDevice> device_;
    ComPtr<IAudioClient> client_;
    ComPtr<IAudioRenderClient> renderClient_;
    std::unique_ptr<WAVEFORMATEX, CoTaskMemDeleter> mixFormat_;
    HANDLE bufferEvent_ = nullptr;
    UINT32 bufferFrames_ = 0;
    AudioDeviceInfo info_;
    AudioRenderCallback callback_ = nullptr;
    void* context_ = nullptr;
    std::thread thread_;
    std::atomic<bool> running_{false};
    bool startedOnce_ = false;
    bool started_ = false;
};

}  // namespace

namespace daw::platform {

std::unique_ptr<AudioDevice> createDefaultAudioDevice() {
    return std::make_unique<WasapiDevice>();
}

}  // namespace daw::platform
