#pragma once

#include <optional>
#include <string_view>

namespace daw::engine {

enum class Waveform { Sine, Triangle, Saw, Square };

struct SynthPreset {
    Waveform waveform = Waveform::Sine;
    double attackSeconds = 0.0;
    double decaySeconds = 0.0;
    double sustainLevel = 1.0;
    double releaseSeconds = 0.0;
    double cutoffHz = 0.0;

    bool operator==(const SynthPreset&) const = default;
};

// Resolves Track.instrument by (id, preset) against the built-in table; unknown pairs
// yield std::nullopt so callers can report which reference failed.
std::optional<SynthPreset> findBuiltinPreset(std::string_view id, std::string_view preset);

}  // namespace daw::engine
