#include "test_framework.hpp"

#include "daw/core/document.hpp"
#include "daw/io/project_json.hpp"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <string>
#include <utility>
#include <vector>

using namespace daw::core;
using namespace daw::test;

namespace {

Project emptyProject() {
    Project project;
    project.tempoMap = {TempoEvent{0, 500000}};
    project.timeSignatures = {TimeSignatureEvent{0, 4, 4}};
    return project;
}

Effect makeEffect(const std::string& id, EffectKind kind, bool enabled = true) {
    Effect effect;
    effect.id = id;
    effect.kind = kind;
    effect.enabled = enabled;
    for (const EffectParameterSpec& spec : effectParameterSpecs(kind)) {
        effect.parameters.push_back(EffectParameter{std::string(spec.name), spec.defaultValue});
    }
    return effect;
}

Project projectWithEffects(std::vector<Effect> effects, std::uint64_t nextId = 100) {
    Project project = emptyProject();
    project.nextId = nextId;
    Track track;
    track.id = "t1";
    track.name = "T";
    track.effects = std::move(effects);
    project.tracks.push_back(std::move(track));
    return project;
}

bool specIs(const EffectParameterSpec& spec, std::string_view name, double defaultValue,
            double minValue, double maxValue) {
    return spec.name == name && spec.defaultValue == defaultValue && spec.minValue == minValue &&
           spec.maxValue == maxValue;
}

bool hasIssue(const Project& project, const std::string& expected) {
    for (const auto& issue : validateProject(project)) {
        if (issue == expected) return true;
    }
    return false;
}

}  // namespace

TEST_CASE(effectKindNamesAndParsing) {
    CHECK(effectKindName(EffectKind::Eq) == "eq");
    CHECK(effectKindName(EffectKind::Compressor) == "compressor");
    CHECK(effectKindName(EffectKind::Delay) == "delay");
    CHECK(effectKindName(EffectKind::Reverb) == "reverb");

    CHECK(parseEffectKind("eq") == EffectKind::Eq);
    CHECK(parseEffectKind("compressor") == EffectKind::Compressor);
    CHECK(parseEffectKind("delay") == EffectKind::Delay);
    CHECK(parseEffectKind("reverb") == EffectKind::Reverb);

    CHECK(!parseEffectKind("").has_value());
    CHECK(!parseEffectKind("chorus").has_value());
    CHECK(!parseEffectKind("EQ").has_value());
    CHECK(!parseEffectKind("Eq").has_value());
    CHECK(!parseEffectKind(" eq").has_value());
    CHECK(!parseEffectKind("eq ").has_value());
    CHECK(!parseEffectKind("compressor ").has_value());
}

TEST_CASE(effectDefaultsAndEquality) {
    const EffectParameter parameter;
    CHECK(parameter.name.empty());
    CHECK(parameter.value == 0.0);
    CHECK(parameter == (EffectParameter{"", 0.0}));
    CHECK(!(parameter == EffectParameter{"midQ", 0.0}));
    CHECK(!(parameter == EffectParameter{"", 1.0}));
    CHECK(!(parameter == EffectParameter{"midFreqHz", 0.0}));
    const EffectParameter sameA{"a", 1.0};
    const EffectParameter sameB{"a", 1.0};
    CHECK(sameA == sameB);

    const Effect effect;
    CHECK(effect.id.empty());
    CHECK(effect.kind == EffectKind::Eq);
    CHECK(effect.enabled);
    CHECK(effect.parameters.empty());

    const Effect eq = makeEffect("f2", EffectKind::Eq);
    CHECK(eq == makeEffect("f2", EffectKind::Eq));
    CHECK(!(eq == makeEffect("f3", EffectKind::Eq)));
    CHECK(!(eq == makeEffect("f2", EffectKind::Delay)));
    CHECK(!(eq == makeEffect("f2", EffectKind::Eq, false)));
    CHECK(!(eq == Effect{"f2", EffectKind::Eq, true, {}}));

    Track track;
    CHECK(track.effects.empty());
    // Existing aggregate initialization stays valid; effects is appended with a default.
    const Track aggregate{"t1", "T", 0, 1.0, 0.0, false, false, "master",
                          Instrument{"builtin.synth", "default"}, {}, {}};
    CHECK(aggregate.effects.empty());
    CHECK(aggregate.instrument == (Instrument{"builtin.synth", "default"}));
}

TEST_CASE(effectIdKindUsesFPrefix) {
    CHECK(static_cast<char>(IdKind::Effect) == 'f');
    CHECK(parseId("f5", IdKind::Effect) == (ParsedId{IdKind::Effect, 5}));
    CHECK(formatId(IdKind::Effect, 5) == "f5");
    CHECK(!parseId("f5", IdKind::Track).has_value());
    CHECK(!parseId("t5", IdKind::Effect).has_value());
    CHECK(!parseId("f0", IdKind::Effect).has_value());
    CHECK(!parseId("f05", IdKind::Effect).has_value());
    CHECK(!parseId("f", IdKind::Effect).has_value());
    CHECK(!parseId("f5x", IdKind::Effect).has_value());
    CHECK(!parseId("F5", IdKind::Effect).has_value());

    Project project;
    CHECK(allocateId(project, IdKind::Track) == "t1");
    CHECK(allocateId(project, IdKind::Effect) == "f2");
    CHECK(allocateId(project, IdKind::Clip) == "c3");
    CHECK(allocateId(project, IdKind::Effect) == "f4");
    CHECK(project.nextId == 5U);
}

TEST_CASE(effectParameterSpecsMatchDataModel) {
    const auto& eq = effectParameterSpecs(EffectKind::Eq);
    CHECK(eq.size() == 7U);
    CHECK(specIs(eq[0], "highFreqHz", 6000.0, 1000.0, 16000.0));
    CHECK(specIs(eq[1], "highGainDb", 0.0, -18.0, 18.0));
    CHECK(specIs(eq[2], "lowFreqHz", 120.0, 20.0, 2000.0));
    CHECK(specIs(eq[3], "lowGainDb", 0.0, -18.0, 18.0));
    CHECK(specIs(eq[4], "midFreqHz", 1000.0, 100.0, 10000.0));
    CHECK(specIs(eq[5], "midGainDb", 0.0, -18.0, 18.0));
    CHECK(specIs(eq[6], "midQ", 0.70710678, 0.1, 10.0));

    const auto& compressor = effectParameterSpecs(EffectKind::Compressor);
    CHECK(compressor.size() == 5U);
    CHECK(specIs(compressor[0], "attackMs", 10.0, 0.1, 1000.0));
    CHECK(specIs(compressor[1], "makeupGainDb", 0.0, 0.0, 24.0));
    CHECK(specIs(compressor[2], "ratio", 4.0, 1.0, 20.0));
    CHECK(specIs(compressor[3], "releaseMs", 100.0, 1.0, 5000.0));
    CHECK(specIs(compressor[4], "thresholdDb", -18.0, -60.0, 0.0));

    const auto& delay = effectParameterSpecs(EffectKind::Delay);
    CHECK(delay.size() == 3U);
    CHECK(specIs(delay[0], "delayMs", 250.0, 1.0, 2000.0));
    CHECK(specIs(delay[1], "feedback", 0.3, 0.0, 0.95));
    CHECK(specIs(delay[2], "mix", 0.5, 0.0, 1.0));

    const auto& reverb = effectParameterSpecs(EffectKind::Reverb);
    CHECK(reverb.size() == 4U);
    CHECK(specIs(reverb[0], "damping", 0.2, 0.0, 0.9));
    CHECK(specIs(reverb[1], "mix", 0.33, 0.0, 1.0));
    CHECK(specIs(reverb[2], "roomSize", 0.5, 0.0, 0.98));
    CHECK(specIs(reverb[3], "width", 1.0, 0.0, 1.0));

    for (const EffectKind kind : {EffectKind::Eq, EffectKind::Compressor, EffectKind::Delay,
                                  EffectKind::Reverb}) {
        const auto& specs = effectParameterSpecs(kind);
        for (std::size_t i = 1; i < specs.size(); ++i) {
            CHECK(specs[i - 1].name < specs[i].name);
        }
        for (const EffectParameterSpec& spec : specs) {
            CHECK(spec.minValue <= spec.defaultValue);
            CHECK(spec.defaultValue <= spec.maxValue);
        }
    }
}

TEST_CASE(effectValidationAcceptsValidEffects) {
    CHECK(validateProject(projectWithEffects({})).empty());

    const Project project = projectWithEffects({
        makeEffect("f2", EffectKind::Eq),
        makeEffect("f3", EffectKind::Compressor),
        makeEffect("f4", EffectKind::Delay),
        makeEffect("f5", EffectKind::Reverb, false),
    });
    CHECK(validateProject(project).empty());

    // Boundary values (min and max) are valid for every parameter of every kind.
    for (const EffectKind kind : {EffectKind::Eq, EffectKind::Compressor, EffectKind::Delay,
                                  EffectKind::Reverb}) {
        for (const EffectParameterSpec& spec : effectParameterSpecs(kind)) {
            for (const double value : {spec.minValue, spec.maxValue}) {
                Effect effect = makeEffect("f2", kind);
                for (EffectParameter& parameter : effect.parameters) {
                    if (parameter.name == spec.name) parameter.value = value;
                }
                CHECK(validateProject(projectWithEffects({effect})).empty());
            }
        }
    }
}

TEST_CASE(effectValidationRejectsBadId) {
    {
        Effect effect = makeEffect("", EffectKind::Eq);
        CHECK(hasIssue(projectWithEffects({effect}), "ID must not be empty at /tracks/0/effects/0/id"));
    }
    {
        Effect effect = makeEffect("x1", EffectKind::Eq);
        CHECK(hasIssue(projectWithEffects({effect}), "invalid ID 'x1' at /tracks/0/effects/0/id"));
    }
    {
        Effect effect = makeEffect("f01", EffectKind::Eq);
        CHECK(hasIssue(projectWithEffects({effect}), "invalid ID 'f01' at /tracks/0/effects/0/id"));
    }
    {
        // Effect sequence clashes with the track sequence t1.
        Effect effect = makeEffect("f1", EffectKind::Eq);
        CHECK(hasIssue(projectWithEffects({effect}),
                       "duplicate ID sequence in 'f1' at /tracks/0/effects/0/id"));
    }
    {
        // Two effects sharing one sequence: the second is reported.
        Project project = projectWithEffects(
            {makeEffect("f2", EffectKind::Eq), makeEffect("f2", EffectKind::Delay)});
        CHECK(hasIssue(project, "duplicate ID sequence in 'f2' at /tracks/0/effects/1/id"));
    }
    {
        // Effect f2 clashes with a later-validated clip c2: the clip is reported.
        Project project = projectWithEffects({makeEffect("f2", EffectKind::Eq)});
        Clip clip;
        clip.id = "c2";
        project.tracks[0].clips.push_back(clip);
        CHECK(hasIssue(project, "duplicate ID sequence in 'c2' at /tracks/0/clips/0/id"));
    }
}

TEST_CASE(effectValidationCountsEffectSequencesInNextId) {
    {
        Project project = projectWithEffects({makeEffect("f5", EffectKind::Eq)}, 5);
        CHECK(hasIssue(project,
                       "nextId must be greater than the largest assigned ID sequence (5) at /nextId"));
        project.nextId = 6;
        CHECK(validateProject(project).empty());
    }
    {
        Project project = projectWithEffects({makeEffect("f4294967295", EffectKind::Eq)},
                                             kMaxIdSequence);
        CHECK(hasIssue(project,
                       "nextId must be greater than the largest assigned ID sequence (4294967295) at /nextId"));
    }
}

TEST_CASE(effectValidationRejectsInvalidParameters) {
    {
        Effect effect = makeEffect("f2", EffectKind::Eq);
        effect.parameters[0].name = "bogus";
        const Project project = projectWithEffects({effect});
        CHECK(hasIssue(project,
                       "effect parameter 'bogus' is not valid for eq at /tracks/0/effects/0/parameters/0/name"));
    }
    {
        Effect effect = makeEffect("f2", EffectKind::Eq);
        effect.parameters[0].name = "";
        const Project project = projectWithEffects({effect});
        CHECK(hasIssue(project,
                       "effect parameter '' is not valid for eq at /tracks/0/effects/0/parameters/0/name"));
    }
    {
        Effect effect = makeEffect("f2", EffectKind::Delay);
        effect.parameters[0].name = "highFreqHz";
        const Project project = projectWithEffects({effect});
        CHECK(hasIssue(project,
                       "effect parameter 'highFreqHz' is not valid for delay at /tracks/0/effects/0/parameters/0/name"));
    }
    {
        // An invalid name skips the numeric check for that parameter.
        Effect effect = makeEffect("f2", EffectKind::Eq);
        effect.parameters[0].name = "bogus";
        effect.parameters[0].value = std::numeric_limits<double>::quiet_NaN();
        for (const auto& issue : validateProject(projectWithEffects({effect}))) {
            CHECK(issue.find("must be finite") == std::string::npos);
        }
    }
    {
        Effect effect = makeEffect("f2", EffectKind::Eq);
        effect.parameters[0].value = std::numeric_limits<double>::quiet_NaN();
        CHECK(hasIssue(projectWithEffects({effect}),
                       "effect parameter 'highFreqHz' must be finite at /tracks/0/effects/0/parameters/0/value"));
        effect.parameters[0].value = std::numeric_limits<double>::infinity();
        CHECK(hasIssue(projectWithEffects({effect}),
                       "effect parameter 'highFreqHz' must be finite at /tracks/0/effects/0/parameters/0/value"));
        effect.parameters[0].value = -std::numeric_limits<double>::infinity();
        CHECK(hasIssue(projectWithEffects({effect}),
                       "effect parameter 'highFreqHz' must be finite at /tracks/0/effects/0/parameters/0/value"));
    }
    {
        Effect effect = makeEffect("f2", EffectKind::Eq);
        effect.parameters[0].value = 999.0;
        CHECK(hasIssue(projectWithEffects({effect}),
                       "effect parameter 'highFreqHz' out of range 1000..16000 at /tracks/0/effects/0/parameters/0/value"));
        effect.parameters[0].value = 16001.0;
        CHECK(hasIssue(projectWithEffects({effect}),
                       "effect parameter 'highFreqHz' out of range 1000..16000 at /tracks/0/effects/0/parameters/0/value"));
    }
    {
        Effect effect = makeEffect("f2", EffectKind::Eq);
        effect.parameters[1].value = 18.5;
        CHECK(hasIssue(projectWithEffects({effect}),
                       "effect parameter 'highGainDb' out of range -18..18 at /tracks/0/effects/0/parameters/1/value"));
        effect.parameters[1].value = -18.5;
        CHECK(hasIssue(projectWithEffects({effect}),
                       "effect parameter 'highGainDb' out of range -18..18 at /tracks/0/effects/0/parameters/1/value"));
    }
    {
        Effect effect = makeEffect("f2", EffectKind::Eq);
        effect.parameters[6].value = 0.09;
        CHECK(hasIssue(projectWithEffects({effect}),
                       "effect parameter 'midQ' out of range 0.1..10 at /tracks/0/effects/0/parameters/6/value"));
        effect.parameters[6].value = 10.01;
        CHECK(hasIssue(projectWithEffects({effect}),
                       "effect parameter 'midQ' out of range 0.1..10 at /tracks/0/effects/0/parameters/6/value"));
    }
    {
        Effect effect = makeEffect("f2", EffectKind::Compressor);
        effect.parameters[4].value = -61.0;
        CHECK(hasIssue(projectWithEffects({effect}),
                       "effect parameter 'thresholdDb' out of range -60..0 at /tracks/0/effects/0/parameters/4/value"));
        effect.parameters[4].value = 0.5;
        CHECK(hasIssue(projectWithEffects({effect}),
                       "effect parameter 'thresholdDb' out of range -60..0 at /tracks/0/effects/0/parameters/4/value"));
    }
    {
        Effect effect = makeEffect("f2", EffectKind::Delay);
        effect.parameters[1].value = 0.96;
        CHECK(hasIssue(projectWithEffects({effect}),
                       "effect parameter 'feedback' out of range 0..0.95 at /tracks/0/effects/0/parameters/1/value"));
    }
    {
        Effect effect = makeEffect("f2", EffectKind::Reverb);
        effect.parameters[2].value = 0.99;
        CHECK(hasIssue(projectWithEffects({effect}),
                       "effect parameter 'roomSize' out of range 0..0.98 at /tracks/0/effects/0/parameters/2/value"));
    }
}

TEST_CASE(effectValidationRejectsDuplicateAndUnsortedParameters) {
    {
        Effect effect = makeEffect("f2", EffectKind::Eq);
        effect.parameters[1] = effect.parameters[0];  // [highFreqHz, highFreqHz, lowFreqHz, ...]
        const Project project = projectWithEffects({effect});
        CHECK(hasIssue(project,
                       "effect parameter 'highFreqHz' is duplicated at /tracks/0/effects/0/parameters/1"));
    }
    {
        Effect effect = makeEffect("f2", EffectKind::Eq);
        std::swap(effect.parameters[0], effect.parameters[1]);  // highGainDb before highFreqHz
        const Project project = projectWithEffects({effect});
        CHECK(hasIssue(project,
                       "effect parameters must be sorted by name at /tracks/0/effects/0/parameters/1"));
    }
    {
        Effect effect = makeEffect("f2", EffectKind::Delay);
        std::swap(effect.parameters[0], effect.parameters[2]);  // mix, feedback, delayMs
        const Project project = projectWithEffects({effect});
        CHECK(hasIssue(project,
                       "effect parameters must be sorted by name at /tracks/0/effects/0/parameters/1"));
    }
}

TEST_CASE(effectValidationRejectsMissingParameters) {
    {
        Effect effect = makeEffect("f2", EffectKind::Eq);
        effect.parameters.pop_back();  // drop midQ
        const Project project = projectWithEffects({effect});
        CHECK(hasIssue(project,
                       "effect parameter 'midQ' is missing at /tracks/0/effects/0/parameters"));
    }
    {
        Effect effect = makeEffect("f2", EffectKind::Eq);
        effect.parameters.clear();
        const Project project = projectWithEffects({effect});
        const std::vector<std::string> expected = {
            "effect parameter 'highFreqHz' is missing at /tracks/0/effects/0/parameters",
            "effect parameter 'highGainDb' is missing at /tracks/0/effects/0/parameters",
            "effect parameter 'lowFreqHz' is missing at /tracks/0/effects/0/parameters",
            "effect parameter 'lowGainDb' is missing at /tracks/0/effects/0/parameters",
            "effect parameter 'midFreqHz' is missing at /tracks/0/effects/0/parameters",
            "effect parameter 'midGainDb' is missing at /tracks/0/effects/0/parameters",
            "effect parameter 'midQ' is missing at /tracks/0/effects/0/parameters",
        };
        CHECK(validateProject(project) == expected);
    }
}

TEST_CASE(effectValidationReportsErrorsInCanonicalOrder) {
    // Step 1 (ID) -> step 2 (per parameter: name then value) -> step 3 (duplicate/sorted)
    // -> step 4 (missing, in parameter table order).
    Effect effect;
    effect.id = "x1";  // step 1: invalid ID
    effect.kind = EffectKind::Eq;
    effect.parameters = {
        EffectParameter{"bogus", 0.0},          // step 2: invalid name (no value check)
        EffectParameter{"highFreqHz", 999.0},   // step 2: out of range
        EffectParameter{"highFreqHz", 6000.0},  // step 3: duplicated with previous
        EffectParameter{"lowFreqHz", 120.0},
        EffectParameter{"midFreqHz", 1000.0},
    };
    const Project project = projectWithEffects({effect});
    const std::vector<std::string> expected = {
        "invalid ID 'x1' at /tracks/0/effects/0/id",
        "effect parameter 'bogus' is not valid for eq at /tracks/0/effects/0/parameters/0/name",
        "effect parameter 'highFreqHz' out of range 1000..16000 at /tracks/0/effects/0/parameters/1/value",
        "effect parameter 'highFreqHz' is duplicated at /tracks/0/effects/0/parameters/2",
        "effect parameter 'highGainDb' is missing at /tracks/0/effects/0/parameters",
        "effect parameter 'lowGainDb' is missing at /tracks/0/effects/0/parameters",
        "effect parameter 'midGainDb' is missing at /tracks/0/effects/0/parameters",
        "effect parameter 'midQ' is missing at /tracks/0/effects/0/parameters",
    };
    CHECK(validateProject(project) == expected);
}

TEST_CASE(effectValidationRunsBetweenInstrumentAndClips) {
    {
        Project project = projectWithEffects({makeEffect("x1", EffectKind::Eq)});
        project.tracks[0].instrument.id = "";
        Clip clip;
        clip.id = "x2";
        project.tracks[0].clips.push_back(clip);
        const std::vector<std::string> expected = {
            "instrument id must not be empty at /tracks/0/instrument/id",
            "invalid ID 'x1' at /tracks/0/effects/0/id",
            "invalid ID 'x2' at /tracks/0/clips/0/id",
        };
        CHECK(validateProject(project) == expected);
    }
    {
        // The sampler source check belongs to instrument and also precedes effects.
        Project project = projectWithEffects({makeEffect("x1", EffectKind::Eq)});
        project.tracks[0].instrument = Instrument{"builtin.sampler", "s9"};
        const std::vector<std::string> expected = {
            "sampler source 's9' does not exist at /tracks/0/instrument/preset",
            "invalid ID 'x1' at /tracks/0/effects/0/id",
        };
        CHECK(validateProject(project) == expected);
    }
}

TEST_CASE(sortProjectDoesNotReorderEffects) {
    Project project = projectWithEffects({
        makeEffect("f9", EffectKind::Delay),
        makeEffect("f3", EffectKind::Eq),
        makeEffect("f5", EffectKind::Reverb),
    });
    CHECK(validateProject(project).empty());
    sortProject(project);
    CHECK(project.tracks[0].effects.size() == 3U);
    CHECK(project.tracks[0].effects[0].id == "f9");
    CHECK(project.tracks[0].effects[1].id == "f3");
    CHECK(project.tracks[0].effects[2].id == "f5");
    CHECK(project.tracks[0].effects[0].kind == EffectKind::Delay);
    CHECK(project.tracks[0].effects[1].kind == EffectKind::Eq);
    CHECK(project.tracks[0].effects[2].kind == EffectKind::Reverb);
    CHECK(validateProject(project).empty());
}

TEST_CASE(effectThousandValidateAndSerializePerformance) {
    Project project = emptyProject();
    Track track;
    track.id = "t1";
    track.name = "T";
    // Start effect sequences at 2 so they do not clash with the track's sequence 1.
    project.nextId = 2;
    track.effects.reserve(1000);
    for (int i = 0; i < 1000; ++i) {
        track.effects.push_back(makeEffect(allocateId(project, IdKind::Effect), EffectKind::Eq));
    }
    project.tracks.push_back(std::move(track));

    const auto validateStart = std::chrono::steady_clock::now();
    const auto issues = validateProject(project);
    const auto validateEnd = std::chrono::steady_clock::now();

    const auto serializeStart = std::chrono::steady_clock::now();
    const std::string text = daw::io::ProjectJson::serialize(project);
    const auto serializeEnd = std::chrono::steady_clock::now();

    const auto ms = [](auto from, auto to) {
        return std::chrono::duration<double, std::milli>(to - from).count();
    };
    const double validateMs = ms(validateStart, validateEnd);
    const double serializeMs = ms(serializeStart, serializeEnd);
    std::cout << "effect perf (1000 effects): validate=" << validateMs
              << "ms serialize=" << serializeMs << "ms\n";

    CHECK(issues.empty());
    CHECK(text.find("\"version\": 5,") != std::string::npos);
    constexpr double kGenerousLimitMs = 100.0;
    CHECK(validateMs < kGenerousLimitMs);
    CHECK(serializeMs < kGenerousLimitMs);
}
