#include "daw/engine/synth_preset.hpp"

namespace daw::engine {

std::optional<SynthPreset> findBuiltinPreset(std::string_view id, std::string_view preset) {
    if (id == "builtin.synth" && preset == "default") {
        return SynthPreset{Waveform::Sine, 0.005, 0.080, 0.70, 0.050, 0.0};
    }
    return std::nullopt;
}

}  // namespace daw::engine
