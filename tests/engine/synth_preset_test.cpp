#include "test_framework.hpp"

#include "daw/engine/synth_preset.hpp"

#include <set>
#include <string>
#include <string_view>

using namespace daw::engine;
using namespace daw::test;

TEST_CASE(synthPresetDefaultBuiltinFound) {
    const auto preset = findBuiltinPreset("builtin.synth", "default");
    CHECK(preset.has_value());
    CHECK(preset->waveform == Waveform::Sine);
    CHECK(preset->attackSeconds == 0.005);
    CHECK(preset->decaySeconds == 0.080);
    CHECK(preset->sustainLevel == 0.70);
    CHECK(preset->releaseSeconds == 0.050);
    CHECK(preset->cutoffHz == 0.0);
}

TEST_CASE(synthPresetUnknownPairReturnsNullopt) {
    CHECK(!findBuiltinPreset("builtin.synth", "pad").has_value());
    CHECK(!findBuiltinPreset("builtin.synth", "Default").has_value());
    CHECK(!findBuiltinPreset("builtin.synth", "").has_value());
    CHECK(!findBuiltinPreset("builtin.other", "default").has_value());
    CHECK(!findBuiltinPreset("", "default").has_value());
    CHECK(!findBuiltinPreset("", "").has_value());
}

TEST_CASE(synthPresetLookupAcceptsStringView) {
    const std::string id = "builtin.synth";
    const std::string preset = "default";
    const std::string_view idView = id;
    const std::string_view presetView = preset;
    CHECK(findBuiltinPreset(idView, presetView).has_value());
    CHECK(findBuiltinPreset(std::string_view("builtin.synth-extra").substr(0, 13), presetView).has_value());
    CHECK(!findBuiltinPreset(idView, presetView.substr(0, 3)).has_value());
}

TEST_CASE(synthPresetWaveformEnumeratorsAreDistinct) {
    const std::set<int> values = {
        static_cast<int>(Waveform::Sine),
        static_cast<int>(Waveform::Triangle),
        static_cast<int>(Waveform::Saw),
        static_cast<int>(Waveform::Square),
    };
    CHECK(values.size() == 4);
}
