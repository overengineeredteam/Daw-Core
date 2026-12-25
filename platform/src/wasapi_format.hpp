#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

// WAVEFORMATEXTENSIBLE, WAVEFORMATEX, WAVE_FORMAT_IEEE_FLOAT.
#include <mmreg.h>

namespace daw::platform::detail {

// KSDATAFORMAT_SUBTYPE_IEEE_FLOAT (00000003-0000-0010-8000-00aa00389b71).
// MinGW declares the named GUID as an extern reference to libuuid; spelling
// the value locally keeps this header usable from tests that do not link it.
inline const GUID kIeeeFloatSubtype = {
    0x00000003U, 0x0000U, 0x0010U,
    {0x80U, 0x00U, 0x00U, 0xaaU, 0x00U, 0x38U, 0x9bU, 0x71U},
};

// True for the shared-mode mix formats the backend can feed directly without
// conversion (docs/data-models.md 10.2): float32, stereo, interleaved.
inline bool isSupportedMixFormat(const WAVEFORMATEX& format) {
    if (format.nChannels != 2U || format.wBitsPerSample != 32U) {
        return false;
    }
    if (format.wFormatTag == WAVE_FORMAT_IEEE_FLOAT) {
        return true;
    }
    if (format.wFormatTag != WAVE_FORMAT_EXTENSIBLE) {
        return false;
    }
    const auto minimumExtension = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
    if (format.cbSize < minimumExtension) {
        return false;
    }
    const auto* extended = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(&format);
    return IsEqualGUID(extended->SubFormat, kIeeeFloatSubtype) != 0;
}

}  // namespace daw::platform::detail
