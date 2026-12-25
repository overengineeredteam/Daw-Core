#include "daw/platform/audio_device.hpp"

#include <stdexcept>

namespace daw::platform {

std::unique_ptr<AudioDevice> createDefaultAudioDevice() {
    throw std::runtime_error("no audio backend for this platform");
}

}  // namespace daw::platform
