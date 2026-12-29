#include "test_framework.hpp"

#include "daw/core/commands.hpp"
#include "daw/core/document.hpp"
#include "daw/core/editor.hpp"
#include "daw/io/project_json.hpp"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <optional>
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

// Valid project: tempo/4-4 at tick 0, one empty track t1; nextId 2.
Project commandProject(std::uint64_t nextId = 2) {
    Project project = emptyProject();
    project.nextId = nextId;
    Track track;
    track.id = "t1";
    track.name = "T";
    project.tracks.push_back(std::move(track));
    return project;
}

CommandResult execCommand(Editor& editor, EditCommand command) {
    const std::vector<EditCommand> commands{std::move(command)};
    return editor.executeBatch(commands, editor.version());
}

std::string commandError(Editor& editor, EditCommand command) {
    try {
        (void)execCommand(editor, std::move(command));
    } catch (const CommandError& error) {
        return error.what();
    }
    return {};
}

// Direct apply(): a failed command must leave the project untouched even without
// Editor batch rollback.
template <typename Command>
std::string directApplyError(Project& project, const Command& command) {
    CommandResult result;
    try {
        apply(command, project, result);
    } catch (const CommandError& error) {
        return error.what();
    }
    return {};
}

std::vector<std::string> effectIds(const Track& track) {
    std::vector<std::string> ids;
    for (const Effect& effect : track.effects) ids.push_back(effect.id);
    return ids;
}

// t1 carries f2 (eq), f3 (delay), f4 (delay); nextId 5.
Project threeEffectProject() {
    Project project = commandProject(5);
    project.tracks[0].effects = {
        makeEffect("f2", EffectKind::Eq),
        makeEffect("f3", EffectKind::Delay),
        makeEffect("f4", EffectKind::Delay),
    };
    return project;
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

TEST_CASE(effectCommandsAddEffectDefaultParameters) {
    const AddEffectCommand defaults;
    CHECK(defaults.trackId.empty());
    CHECK(defaults.kind == "eq");
    CHECK(!defaults.parameters.has_value());
    CHECK(CommandResult{}.affectedEffects == 0U);

    for (const EffectKind kind : {EffectKind::Eq, EffectKind::Compressor, EffectKind::Delay,
                                  EffectKind::Reverb}) {
        const Project base = commandProject();
        Editor editor(base);
        const CommandResult result =
            execCommand(editor, AddEffectCommand{"t1", std::string(effectKindName(kind))});
        CHECK(result.createdIds == (std::vector<std::string>{"f2"}));
        CHECK(result.affectedEffects == 1U);
        // Only the effect counter moves; other CommandResult counters stay at zero.
        CHECK(result.affectedTracks == 0U);
        CHECK(result.affectedClips == 0U);
        CHECK(result.affectedNotes == 0U);
        CHECK(result.affectedControlEvents == 0U);
        CHECK(result.affectedAutomationLanes == 0U);
        CHECK(result.affectedAutomationPoints == 0U);
        CHECK(result.affectedMarkers == 0U);
        CHECK(result.affectedAudioSources == 0U);
        CHECK(editor.version() == 1U);
        CHECK(editor.project().nextId == 3U);
        CHECK(validateProject(editor.project()).empty());

        const std::vector<Effect>& effects = editor.project().tracks[0].effects;
        CHECK(effects.size() == 1U);
        CHECK(effects[0].id == "f2");
        CHECK(effects[0].kind == kind);
        CHECK(effects[0].enabled);
        CHECK(effects[0].parameters == makeEffect("f2", kind).parameters);
        const auto& specs = effectParameterSpecs(kind);
        CHECK(effects[0].parameters.size() == specs.size());
        for (std::size_t i = 0; i < specs.size(); ++i) {
            CHECK(effects[0].parameters[i].name == specs[i].name);
            CHECK(effects[0].parameters[i].value == specs[i].defaultValue);
        }

        // Undo/redo: nextId keeps the allocated f2 sequence after undo.
        const Project after = editor.project();
        CHECK(editor.undo());
        CHECK(editor.project().tracks == base.tracks);
        CHECK(editor.project().nextId == 3U);
        CHECK(editor.redo());
        CHECK(editor.project() == after);
    }

    // Direct apply appends to the chain tail without reordering or sorting.
    Project project = commandProject();
    CommandResult result;
    apply(AddEffectCommand{"t1", "delay"}, project, result);
    apply(AddEffectCommand{"t1", "eq"}, project, result);
    apply(AddEffectCommand{"t1", "reverb"}, project, result);
    CHECK((result.createdIds == std::vector<std::string>{"f2", "f3", "f4"}));
    CHECK(result.affectedEffects == 3U);
    const Track& track = project.tracks[0];
    CHECK((effectIds(track) == std::vector<std::string>{"f2", "f3", "f4"}));
    CHECK(track.effects[0].kind == EffectKind::Delay);
    CHECK(track.effects[1].kind == EffectKind::Eq);
    CHECK(track.effects[2].kind == EffectKind::Reverb);
    CHECK(track.effects[0].enabled);
    CHECK(track.effects[1].enabled);
    CHECK(track.effects[2].enabled);
    CHECK(validateProject(project).empty());
    // sortProject leaves the chain order alone.
    const Project beforeSort = project;
    sortProject(project);
    CHECK(project == beforeSort);

    // Appends to the track that owns trackId, not to another track.
    Project twoTracks = threeEffectProject();
    Track second;
    second.id = "t6";
    second.name = "Other";
    twoTracks.tracks.push_back(second);
    twoTracks.nextId = 7;
    CommandResult multi;
    apply(AddEffectCommand{"t6", "compressor"}, twoTracks, multi);
    CHECK(multi.createdIds == (std::vector<std::string>{"f7"}));
    CHECK((effectIds(twoTracks.tracks[0]) == std::vector<std::string>{"f2", "f3", "f4"}));
    CHECK((effectIds(twoTracks.tracks[1]) == std::vector<std::string>{"f7"}));
    CHECK(twoTracks.tracks[1].effects[0].kind == EffectKind::Compressor);
    CHECK(validateProject(twoTracks).empty());
}

TEST_CASE(effectCommandsAddEffectPartialAndDuplicateParameters) {
    // Omitted parameters use defaults; given ones override and output follows table order.
    {
        const Project base = commandProject();
        Editor editor(base);
        const CommandResult result = execCommand(
            editor, AddEffectCommand{"t1", "eq",
                                     std::vector<EffectParameter>{{"midQ", 0.9}, {"lowGainDb", 3.0}}});
        CHECK(result.createdIds == (std::vector<std::string>{"f2"}));
        CHECK(result.affectedEffects == 1U);
        const Effect& effect = editor.project().tracks[0].effects[0];
        CHECK(effect.id == "f2");
        CHECK(effect.kind == EffectKind::Eq);
        CHECK(effect.enabled);
        const auto& specs = effectParameterSpecs(EffectKind::Eq);
        CHECK(effect.parameters.size() == specs.size());
        for (std::size_t i = 0; i < specs.size(); ++i) {
            CHECK(effect.parameters[i].name == specs[i].name);
            const double expected = specs[i].name == "midQ"        ? 0.9
                                    : specs[i].name == "lowGainDb" ? 3.0
                                                                   : specs[i].defaultValue;
            CHECK(effect.parameters[i].value == expected);
        }
        CHECK(validateProject(editor.project()).empty());
    }
    // Same name repeated in one command: the later entry wins.
    {
        Project project = commandProject();
        CommandResult result;
        apply(AddEffectCommand{"t1", "delay",
                               std::vector<EffectParameter>{
                                   {"feedback", 0.1}, {"mix", 0.25}, {"feedback", 0.75}}},
              project, result);
        const Effect& effect = project.tracks[0].effects[0];
        CHECK((effect.parameters ==
               std::vector<EffectParameter>{{"delayMs", 250.0}, {"feedback", 0.75}, {"mix", 0.25}}));
        CHECK(validateProject(project).empty());
    }
    // An explicit empty array means "all defaults" and still counts as provided.
    {
        Project withEmpty = commandProject();
        Project withNullopt = commandProject();
        CommandResult r1;
        CommandResult r2;
        apply(AddEffectCommand{"t1", "reverb", std::vector<EffectParameter>{}}, withEmpty, r1);
        apply(AddEffectCommand{"t1", "reverb"}, withNullopt, r2);
        CHECK(withEmpty == withNullopt);
        CHECK(r1.createdIds == r2.createdIds);
        CHECK(r1.affectedEffects == r2.affectedEffects);
    }
    // Boundary values are accepted for every parameter.
    {
        Project project = commandProject();
        CommandResult result;
        std::vector<EffectParameter> edges;
        for (const EffectParameterSpec& spec : effectParameterSpecs(EffectKind::Eq)) {
            edges.push_back(EffectParameter{std::string(spec.name), spec.minValue});
        }
        apply(AddEffectCommand{"t1", "eq", edges}, project, result);
        edges.clear();
        for (const EffectParameterSpec& spec : effectParameterSpecs(EffectKind::Eq)) {
            edges.push_back(EffectParameter{std::string(spec.name), spec.maxValue});
        }
        apply(AddEffectCommand{"t1", "eq", edges}, project, result);
        CHECK(project.tracks[0].effects.size() == 2U);
        CHECK(validateProject(project).empty());
    }
}

TEST_CASE(effectCommandsAddEffectValidation) {
    const Project base = commandProject();
    Editor editor(base);
    const auto error = [&](EditCommand command) { return commandError(editor, std::move(command)); };

    CHECK(error(AddEffectCommand{"t9", "eq"}) == "track 't9' does not exist");
    CHECK(error(AddEffectCommand{"", "eq"}) == "track '' does not exist");
    CHECK(error(AddEffectCommand{"t1", "flanger"}) == "unknown effect kind 'flanger'");
    CHECK(error(AddEffectCommand{"t1", ""}) == "unknown effect kind ''");
    CHECK(error(AddEffectCommand{"t1", "EQ"}) == "unknown effect kind 'EQ'");
    CHECK(error(AddEffectCommand{"t1", "eq",
                                 std::vector<EffectParameter>{{"bogus", 1.0}}}) ==
          "effect parameter 'bogus' is not valid for eq");
    CHECK(error(AddEffectCommand{"t1", "eq", std::vector<EffectParameter>{{"", 1.0}}}) ==
          "effect parameter '' is not valid for eq");
    CHECK(error(AddEffectCommand{"t1", "delay",
                                 std::vector<EffectParameter>{{"highFreqHz", 6000.0}}}) ==
          "effect parameter 'highFreqHz' is not valid for delay");
    CHECK(error(AddEffectCommand{"t1", "eq",
                                 std::vector<EffectParameter>{
                                     {"lowGainDb", std::numeric_limits<double>::quiet_NaN()}}}) ==
          "effect parameter 'lowGainDb' must be finite");
    CHECK(error(AddEffectCommand{"t1", "eq",
                                 std::vector<EffectParameter>{
                                     {"lowGainDb", std::numeric_limits<double>::infinity()}}}) ==
          "effect parameter 'lowGainDb' must be finite");
    CHECK(error(AddEffectCommand{"t1", "eq",
                                 std::vector<EffectParameter>{
                                     {"lowGainDb", -std::numeric_limits<double>::infinity()}}}) ==
          "effect parameter 'lowGainDb' must be finite");
    CHECK(error(AddEffectCommand{"t1", "eq",
                                 std::vector<EffectParameter>{{"lowGainDb", 99.0}}}) ==
          "effect parameter 'lowGainDb' out of range -18..18");
    CHECK(error(AddEffectCommand{"t1", "eq",
                                 std::vector<EffectParameter>{{"lowGainDb", -18.5}}}) ==
          "effect parameter 'lowGainDb' out of range -18..18");
    CHECK(error(AddEffectCommand{"t1", "eq",
                                 std::vector<EffectParameter>{{"highFreqHz", 999.0}}}) ==
          "effect parameter 'highFreqHz' out of range 1000..16000");
    CHECK(error(AddEffectCommand{"t1", "eq",
                                 std::vector<EffectParameter>{{"midQ", 0.09}}}) ==
          "effect parameter 'midQ' out of range 0.1..10");
    CHECK(error(AddEffectCommand{"t1", "compressor",
                                 std::vector<EffectParameter>{{"thresholdDb", -61.0}}}) ==
          "effect parameter 'thresholdDb' out of range -60..0");
    CHECK(error(AddEffectCommand{"t1", "delay",
                                 std::vector<EffectParameter>{{"feedback", 0.96}}}) ==
          "effect parameter 'feedback' out of range 0..0.95");
    CHECK(error(AddEffectCommand{"t1", "delay",
                                 std::vector<EffectParameter>{{"delayMs", 0.5}}}) ==
          "effect parameter 'delayMs' out of range 1..2000");
    CHECK(error(AddEffectCommand{"t1", "reverb",
                                 std::vector<EffectParameter>{{"roomSize", 0.99}}}) ==
          "effect parameter 'roomSize' out of range 0..0.98");

    // Entries are checked in input order: the first bad entry decides the message.
    CHECK(error(AddEffectCommand{"t1", "eq",
                                 std::vector<EffectParameter>{{"bogus", 1.0}, {"lowGainDb", 99.0}}}) ==
          "effect parameter 'bogus' is not valid for eq");
    CHECK(error(AddEffectCommand{"t1", "eq",
                                 std::vector<EffectParameter>{{"lowGainDb", 99.0}, {"bogus", 1.0}}}) ==
          "effect parameter 'lowGainDb' out of range -18..18");
    // Name is checked before value on the same entry.
    CHECK(error(AddEffectCommand{"t1", "eq",
                                 std::vector<EffectParameter>{
                                     {"bogus", std::numeric_limits<double>::infinity()}}}) ==
          "effect parameter 'bogus' is not valid for eq");
    // A bad entry is rejected even when a later entry with the same name would overwrite it.
    CHECK(error(AddEffectCommand{"t1", "eq",
                                 std::vector<EffectParameter>{{"lowGainDb", 99.0}, {"lowGainDb", 3.0}}}) ==
          "effect parameter 'lowGainDb' out of range -18..18");
    CHECK(error(AddEffectCommand{"t1", "eq",
                                 std::vector<EffectParameter>{
                                     {"lowGainDb", 3.0},
                                     {"lowGainDb", std::numeric_limits<double>::quiet_NaN()}}}) ==
          "effect parameter 'lowGainDb' must be finite");

    CHECK(editor.project() == base);
    CHECK(editor.version() == 0U);
    CHECK(!editor.canUndo());
    CHECK(editor.project().nextId == 2U);

    // Direct apply leaves no partial changes and allocates no ID on any failure shape.
    Project direct = commandProject();
    const AddEffectCommand failing{"t1", "eq",
                                   std::vector<EffectParameter>{{"lowGainDb", 3.0}, {"bogus", 1.0}}};
    CommandResult result;
    CHECK(directApplyError(direct, failing) == "effect parameter 'bogus' is not valid for eq");
    CHECK(direct == base);
    CHECK(result.createdIds.empty());
    CHECK(directApplyError(direct, AddEffectCommand{"t1", "flanger"}) ==
          "unknown effect kind 'flanger'");
    CHECK(direct == base);
}

TEST_CASE(effectCommandsSetEffectParam) {
    const Project base = threeEffectProject();
    Editor editor(base);
    const Project& start = editor.project();
    const Effect before = start.tracks[0].effects[0];
    CHECK(before.kind == EffectKind::Eq);

    const CommandResult set = execCommand(editor, SetEffectParamCommand{"f2", "highGainDb", 6.0});
    CHECK(set.affectedEffects == 1U);
    CHECK(set.createdIds.empty());
    CHECK(set.affectedTracks == 0U);
    CHECK(set.affectedClips == 0U);
    CHECK(set.affectedNotes == 0U);
    CHECK(set.affectedControlEvents == 0U);
    CHECK(set.affectedAutomationLanes == 0U);
    CHECK(set.affectedAutomationPoints == 0U);
    CHECK(set.affectedMarkers == 0U);
    CHECK(set.affectedAudioSources == 0U);
    CHECK(editor.version() == 1U);
    CHECK(editor.project().tracks[0].effects.size() == 3U);
    CHECK((effectIds(editor.project().tracks[0]) == std::vector<std::string>{"f2", "f3", "f4"}));
    const Effect& after = editor.project().tracks[0].effects[0];
    CHECK(after.id == "f2");
    CHECK(after.kind == before.kind);
    CHECK(after.enabled == before.enabled);
    CHECK(after.parameters.size() == before.parameters.size());
    for (std::size_t i = 0; i < before.parameters.size(); ++i) {
        CHECK(after.parameters[i].name == before.parameters[i].name);
        const double expected = after.parameters[i].name == "highGainDb" ? 6.0
                                                                        : before.parameters[i].value;
        CHECK(after.parameters[i].value == expected);
    }
    CHECK(editor.project().tracks[0].effects[1] == start.tracks[0].effects[1]);
    CHECK(editor.project().tracks[0].effects[2] == start.tracks[0].effects[2]);
    CHECK(validateProject(editor.project()).empty());

    // Setting the same value still counts once and changes nothing.
    const Project beforeSame = editor.project();
    const CommandResult same = execCommand(editor, SetEffectParamCommand{"f2", "highGainDb", 6.0});
    CHECK(same.affectedEffects == 1U);
    CHECK(editor.project() == beforeSame);

    // undo / redo round trip.
    const Project afterSet = editor.project();
    CHECK(editor.undo());
    CHECK(editor.project() == beforeSame);
    CHECK(editor.redo());
    CHECK(editor.project() == afterSet);

    // A delay effect accepts its own parameters and rejects eq parameter names.
    const CommandResult delaySet = execCommand(editor, SetEffectParamCommand{"f3", "feedback", 0.5});
    CHECK(delaySet.affectedEffects == 1U);
    const Effect& delay = editor.project().tracks[0].effects[1];
    CHECK((delay.parameters ==
           std::vector<EffectParameter>{{"delayMs", 250.0}, {"feedback", 0.5}, {"mix", 0.5}}));

    const Project beforeErrors = editor.project();
    const std::uint64_t versionBeforeErrors = editor.version();
    CHECK(commandError(editor, SetEffectParamCommand{"f99", "highGainDb", 1.0}) ==
          "effect 'f99' does not exist");
    CHECK(commandError(editor, SetEffectParamCommand{"", "highGainDb", 1.0}) ==
          "effect '' does not exist");
    CHECK(commandError(editor, SetEffectParamCommand{"f3", "highGainDb", 1.0}) ==
          "effect parameter 'highGainDb' is not valid for delay");
    CHECK(commandError(editor, SetEffectParamCommand{"f2", "bogus", 1.0}) ==
          "effect parameter 'bogus' is not valid for eq");
    CHECK(commandError(editor, SetEffectParamCommand{"f2", "", 1.0}) ==
          "effect parameter '' is not valid for eq");
    CHECK(commandError(editor, SetEffectParamCommand{
                                 "f2", "highGainDb", std::numeric_limits<double>::quiet_NaN()}) ==
          "effect parameter 'highGainDb' must be finite");
    CHECK(commandError(editor, SetEffectParamCommand{
                                 "f2", "highGainDb", -std::numeric_limits<double>::infinity()}) ==
          "effect parameter 'highGainDb' must be finite");
    CHECK(commandError(editor, SetEffectParamCommand{"f2", "highGainDb", 19.0}) ==
          "effect parameter 'highGainDb' out of range -18..18");
    CHECK(commandError(editor, SetEffectParamCommand{"f2", "midQ", 0.0}) ==
          "effect parameter 'midQ' out of range 0.1..10");
    CHECK(commandError(editor, SetEffectParamCommand{"f3", "feedback", 0.951}) ==
          "effect parameter 'feedback' out of range 0..0.95");
    CHECK(editor.project() == beforeErrors);
    CHECK(editor.version() == versionBeforeErrors);

    // Direct apply failure leaves the project untouched.
    Project direct = threeEffectProject();
    CHECK(directApplyError(direct, SetEffectParamCommand{"f2", "highGainDb", 19.0}) ==
          "effect parameter 'highGainDb' out of range -18..18");
    CHECK(direct == base);
    CHECK(directApplyError(direct, SetEffectParamCommand{"f2", "bogus", 0.0}) ==
          "effect parameter 'bogus' is not valid for eq");
    CHECK(direct == base);

    // Effects on a second track are found too.
    Project twoTracks = threeEffectProject();
    Track second;
    second.id = "t6";
    second.name = "Other";
    second.effects = {makeEffect("f7", EffectKind::Reverb)};
    twoTracks.tracks.push_back(second);
    twoTracks.nextId = 8;
    CommandResult multi;
    apply(SetEffectParamCommand{"f7", "mix", 0.25}, twoTracks, multi);
    CHECK(multi.affectedEffects == 1U);
    CHECK(twoTracks.tracks[1].effects[0].parameters ==
          (std::vector<EffectParameter>{{"damping", 0.2}, {"mix", 0.25}, {"roomSize", 0.5},
                                        {"width", 1.0}}));
    CHECK(validateProject(twoTracks).empty());
}

TEST_CASE(effectCommandsSetEffectEnabled) {
    const SetEffectEnabledCommand defaults;
    CHECK(defaults.effectId.empty());
    CHECK(!defaults.enabled);

    const Project base = threeEffectProject();
    Editor editor(base);
    const CommandResult disabled = execCommand(editor, SetEffectEnabledCommand{"f3", false});
    CHECK(disabled.affectedEffects == 1U);
    CHECK(disabled.createdIds.empty());
    CHECK(disabled.affectedTracks == 0U);
    CHECK(disabled.affectedClips == 0U);
    CHECK(disabled.affectedNotes == 0U);
    CHECK(disabled.affectedControlEvents == 0U);
    CHECK(disabled.affectedAutomationLanes == 0U);
    CHECK(disabled.affectedAutomationPoints == 0U);
    CHECK(disabled.affectedMarkers == 0U);
    CHECK(disabled.affectedAudioSources == 0U);
    CHECK(!editor.project().tracks[0].effects[1].enabled);
    CHECK(editor.project().tracks[0].effects[0].enabled);
    CHECK(editor.project().tracks[0].effects[2].enabled);
    Effect expected = makeEffect("f3", EffectKind::Delay);
    expected.enabled = false;
    CHECK(editor.project().tracks[0].effects[1] == expected);
    CHECK(validateProject(editor.project()).empty());

    const Project afterDisable = editor.project();
    CHECK(afterDisable.tracks[0].effects[1] == expected);
    CHECK(editor.undo());
    CHECK(editor.project() == base);
    CHECK(editor.redo());
    CHECK(editor.project() == afterDisable);

    // Setting the same value still counts once.
    const CommandResult same = execCommand(editor, SetEffectEnabledCommand{"f3", false});
    CHECK(same.affectedEffects == 1U);
    CHECK(editor.project() == afterDisable);

    const CommandResult enabled = execCommand(editor, SetEffectEnabledCommand{"f3", true});
    CHECK(enabled.affectedEffects == 1U);
    CHECK(editor.project() == base);

    CHECK(commandError(editor, SetEffectEnabledCommand{"f99", false}) ==
          "effect 'f99' does not exist");
    CHECK(commandError(editor, SetEffectEnabledCommand{"", true}) ==
          "effect '' does not exist");
    CHECK(editor.project() == base);
    // disabled, undo, redo, same, enabled.
    CHECK(editor.version() == 5U);

    Project direct = threeEffectProject();
    CHECK(directApplyError(direct, SetEffectEnabledCommand{"f99", true}) ==
          "effect 'f99' does not exist");
    CHECK(direct == base);
}

TEST_CASE(effectCommandsMoveEffect) {
    const MoveEffectCommand defaults;
    CHECK(defaults.effectId.empty());
    CHECK(defaults.index == 0);

    // FR-2 example: [a,b,c] with a=f2, b=f3, c=f4.
    {
        Project project = threeEffectProject();
        CommandResult result;
        apply(MoveEffectCommand{"f2", 2}, project, result);
        CHECK(result.affectedEffects == 1U);
        CHECK(result.createdIds.empty());
        CHECK(result.affectedTracks == 0U);
        CHECK(result.affectedClips == 0U);
        CHECK(result.affectedNotes == 0U);
        CHECK(result.affectedControlEvents == 0U);
        CHECK(result.affectedAutomationLanes == 0U);
        CHECK(result.affectedAutomationPoints == 0U);
        CHECK(result.affectedMarkers == 0U);
        CHECK(result.affectedAudioSources == 0U);
        CHECK((effectIds(project.tracks[0]) == std::vector<std::string>{"f3", "f4", "f2"}));
        CHECK(validateProject(project).empty());

        apply(MoveEffectCommand{"f4", 0}, project, result);
        CHECK(result.affectedEffects == 2U);
        CHECK((effectIds(project.tracks[0]) == std::vector<std::string>{"f4", "f3", "f2"}));
    }
    // [a,b,c]: move c to 0 gives [c,a,b]; move a to 1 gives [b,a,c]; move c to 1 gives [a,c,b].
    {
        Project project = threeEffectProject();
        CommandResult result;
        apply(MoveEffectCommand{"f4", 0}, project, result);
        CHECK((effectIds(project.tracks[0]) == std::vector<std::string>{"f4", "f2", "f3"}));
    }
    {
        Project project = threeEffectProject();
        CommandResult result;
        apply(MoveEffectCommand{"f2", 1}, project, result);
        CHECK((effectIds(project.tracks[0]) == std::vector<std::string>{"f3", "f2", "f4"}));
    }
    {
        Project project = threeEffectProject();
        CommandResult result;
        apply(MoveEffectCommand{"f4", 1}, project, result);
        CHECK((effectIds(project.tracks[0]) == std::vector<std::string>{"f2", "f4", "f3"}));
    }
    // Moving to its current index leaves the array unchanged but still counts once.
    {
        Project project = threeEffectProject();
        CommandResult result;
        apply(MoveEffectCommand{"f3", 1}, project, result);
        CHECK(result.affectedEffects == 1U);
        CHECK(project == threeEffectProject());
        apply(MoveEffectCommand{"f4", 2}, project, result);
        CHECK(result.affectedEffects == 2U);
        CHECK(project == threeEffectProject());
    }
    // Single effect: index 0 is the only legal index.
    {
        Project project = commandProject();
        project.tracks[0].effects = {makeEffect("f2", EffectKind::Eq)};
        const Project base = project;
        CommandResult result;
        apply(MoveEffectCommand{"f2", 0}, project, result);
        CHECK(result.affectedEffects == 1U);
        CHECK(project == base);
        CHECK(directApplyError(project, MoveEffectCommand{"f2", -1}) ==
              "effect index out of range 0..0");
        CHECK(directApplyError(project, MoveEffectCommand{"f2", 1}) ==
              "effect index out of range 0..0");
        CHECK(project == base);
    }
    // Out of range indices report the count before the move and change nothing.
    {
        Project project = threeEffectProject();
        CHECK(directApplyError(project, MoveEffectCommand{"f2", -1}) ==
              "effect index out of range 0..2");
        CHECK(directApplyError(project, MoveEffectCommand{"f2", 3}) ==
              "effect index out of range 0..2");
        CHECK(project == threeEffectProject());
        CHECK(directApplyError(project, MoveEffectCommand{"f99", 0}) ==
              "effect 'f99' does not exist");
        CHECK(project == threeEffectProject());
    }
    // Editor: undo/redo round trip, error keeps version and project.
    {
        const Project base = threeEffectProject();
        Editor editor(base);
        const CommandResult moved = execCommand(editor, MoveEffectCommand{"f2", 2});
        CHECK(moved.affectedEffects == 1U);
        CHECK(editor.version() == 1U);
        const Project after = editor.project();
        CHECK(editor.undo());
        CHECK(editor.project() == base);
        CHECK(editor.redo());
        CHECK(editor.project() == after);
        const Project beforeError = editor.project();
        CHECK(commandError(editor, MoveEffectCommand{"f2", 3}) ==
              "effect index out of range 0..2");
        CHECK(commandError(editor, MoveEffectCommand{"f2", -1}) ==
              "effect index out of range 0..2");
        CHECK(commandError(editor, MoveEffectCommand{"f9", 0}) ==
              "effect 'f9' does not exist");
        CHECK(editor.project() == beforeError);
        // moved, undo, redo.
        CHECK(editor.version() == 3U);
    }
    // Moving an effect on a second track leaves the first track's chain alone.
    {
        Project project = threeEffectProject();
        Track second;
        second.id = "t6";
        second.name = "Other";
        second.effects = {makeEffect("f7", EffectKind::Reverb),
                          makeEffect("f8", EffectKind::Compressor)};
        project.tracks.push_back(second);
        project.nextId = 9;
        CommandResult result;
        apply(MoveEffectCommand{"f8", 0}, project, result);
        CHECK(result.affectedEffects == 1U);
        CHECK((effectIds(project.tracks[0]) == std::vector<std::string>{"f2", "f3", "f4"}));
        CHECK((effectIds(project.tracks[1]) == std::vector<std::string>{"f8", "f7"}));
        CHECK(validateProject(project).empty());
    }
}

TEST_CASE(effectCommandsRemoveEffect) {
    const RemoveEffectCommand defaults;
    CHECK(defaults.effectId.empty());

    const Project base = threeEffectProject();
    Editor editor(base);
    const CommandResult removed = execCommand(editor, RemoveEffectCommand{"f3"});
    CHECK(removed.affectedEffects == 1U);
    CHECK(removed.createdIds.empty());
    CHECK(removed.affectedTracks == 0U);
    CHECK(removed.affectedClips == 0U);
    CHECK(removed.affectedNotes == 0U);
    CHECK(removed.affectedControlEvents == 0U);
    CHECK(removed.affectedAutomationLanes == 0U);
    CHECK(removed.affectedAutomationPoints == 0U);
    CHECK(removed.affectedMarkers == 0U);
    CHECK(removed.affectedAudioSources == 0U);
    CHECK((effectIds(editor.project().tracks[0]) == std::vector<std::string>{"f2", "f4"}));
    CHECK(editor.project().tracks[0].effects[0].kind == EffectKind::Eq);
    CHECK(editor.project().tracks[0].effects[1].kind == EffectKind::Delay);
    CHECK(editor.project().nextId == 5U);
    CHECK(validateProject(editor.project()).empty());

    const Project afterRemove = editor.project();
    CHECK(editor.undo());
    CHECK(editor.project() == base);
    CHECK(editor.redo());
    CHECK(editor.project() == afterRemove);

    // Removing the last remaining effect leaves an empty chain.
    (void)execCommand(editor, RemoveEffectCommand{"f2"});
    (void)execCommand(editor, RemoveEffectCommand{"f4"});
    CHECK(editor.project().tracks[0].effects.empty());
    CHECK(validateProject(editor.project()).empty());

    const Project beforeErrors = editor.project();
    CHECK(commandError(editor, RemoveEffectCommand{"f2"}) == "effect 'f2' does not exist");
    CHECK(commandError(editor, RemoveEffectCommand{"f99"}) == "effect 'f99' does not exist");
    CHECK(commandError(editor, RemoveEffectCommand{""}) == "effect '' does not exist");
    CHECK(editor.project() == beforeErrors);
    // removed, undo, redo, remove f2, remove f4.
    CHECK(editor.version() == 5U);

    // Direct apply failure leaves the project untouched.
    Project direct = threeEffectProject();
    CHECK(directApplyError(direct, RemoveEffectCommand{"f99"}) ==
          "effect 'f99' does not exist");
    CHECK(direct == base);

    // Effects on a second track are found and removed there.
    Project twoTracks = threeEffectProject();
    Track second;
    second.id = "t6";
    second.name = "Other";
    second.effects = {makeEffect("f7", EffectKind::Reverb)};
    twoTracks.tracks.push_back(second);
    twoTracks.nextId = 8;
    CommandResult result;
    apply(RemoveEffectCommand{"f7"}, twoTracks, result);
    CHECK(result.affectedEffects == 1U);
    CHECK(twoTracks.tracks[1].effects.empty());
    CHECK((effectIds(twoTracks.tracks[0]) == std::vector<std::string>{"f2", "f3", "f4"}));
    CHECK(validateProject(twoTracks).empty());
}

TEST_CASE(effectCommandsBatchRollbackAndTrackCounts) {
    // One transaction with all five effect commands accumulates createdIds and counters.
    {
        const Project base = commandProject();
        Editor editor(base);
        const std::vector<EditCommand> batch{
            AddEffectCommand{"t1", "eq"},
            AddEffectCommand{"t1", "delay", std::vector<EffectParameter>{{"mix", 0.25}}},
            SetEffectParamCommand{"f2", "lowGainDb", 4.0},
            SetEffectEnabledCommand{"f3", false},
            MoveEffectCommand{"f3", 0},
            RemoveEffectCommand{"f2"},
        };
        const CommandResult result = editor.executeBatch(batch, 0);
        CHECK((result.createdIds == std::vector<std::string>{"f2", "f3"}));
        // add, add, set_param, set_enabled, move, remove.
        CHECK(result.affectedEffects == 6U);
        CHECK(result.affectedTracks == 0U);
        CHECK(result.affectedClips == 0U);
        CHECK(result.affectedNotes == 0U);
        CHECK(result.affectedControlEvents == 0U);
        CHECK(result.affectedAutomationLanes == 0U);
        CHECK(result.affectedAutomationPoints == 0U);
        CHECK(result.affectedMarkers == 0U);
        CHECK(result.affectedAudioSources == 0U);
        CHECK(editor.version() == 1U);
        CHECK(editor.project().nextId == 4U);
        CHECK(validateProject(editor.project()).empty());

        const Track& track = editor.project().tracks[0];
        CHECK(track.effects.size() == 1U);
        CHECK(track.effects[0].id == "f3");
        CHECK(track.effects[0].kind == EffectKind::Delay);
        CHECK(!track.effects[0].enabled);
        CHECK((track.effects[0].parameters ==
               std::vector<EffectParameter>{{"delayMs", 250.0}, {"feedback", 0.3}, {"mix", 0.25}}));

        const Project after = editor.project();
        CHECK(editor.undo());
        CHECK(editor.project().tracks == base.tracks);
        CHECK(editor.project().nextId == 4U);  // f2/f3 stay allocated across undo
        CHECK(editor.redo());
        CHECK(editor.project() == after);
    }
    // A failing batch (failure after earlier commands succeeded) rolls everything back.
    {
        const Project base = threeEffectProject();
        Editor editor(base);
        const std::vector<EditCommand> failing{
            AddEffectCommand{"t1", "reverb"},
            SetEffectParamCommand{"f2", "lowGainDb", 1.0},
            SetEffectParamCommand{"f2", "lowGainDb", 99.0},
        };
        bool threw = false;
        try {
            (void)editor.executeBatch(failing, 0);
        } catch (const CommandError& error) {
            threw = std::string(error.what()) ==
                    "effect parameter 'lowGainDb' out of range -18..18";
        }
        CHECK(threw);
        CHECK(editor.project() == base);
        CHECK(editor.project().nextId == 5U);
        CHECK(editor.version() == 0U);
        CHECK(!editor.canUndo());
        CHECK(!editor.canRedo());
    }
    // remove_track counts the removed track's effects alongside its other objects.
    {
        Project project = threeEffectProject();
        Track second;
        second.id = "t6";
        second.name = "Other";
        Clip clip;
        clip.id = "c7";
        clip.notes = {Note{"n8", 60, 100, 0, 0, 10}};
        second.clips = {clip};
        second.effects = {makeEffect("f9", EffectKind::Reverb),
                          makeEffect("f10", EffectKind::Compressor),
                          makeEffect("f11", EffectKind::Delay)};
        project.tracks.push_back(second);
        project.nextId = 12;
        CHECK(validateProject(project).empty());

        Editor editor(project);
        const CommandResult removed = execCommand(editor, RemoveTrackCommand{"t6"});
        CHECK(removed.affectedTracks == 1U);
        CHECK(removed.affectedClips == 1U);
        CHECK(removed.affectedNotes == 1U);
        CHECK(removed.affectedEffects == 3U);
        const CommandResult removedFirst = execCommand(editor, RemoveTrackCommand{"t1"});
        CHECK(removedFirst.affectedTracks == 1U);
        CHECK(removedFirst.affectedEffects == 3U);
        CHECK(removedFirst.affectedClips == 0U);
        CHECK(editor.project().tracks.empty());

        // Undo restores the effects counted by the removals.
        CHECK(editor.undo());
        CHECK(editor.project().tracks.size() == 1U);
        CHECK(effectIds(editor.project().tracks[0]) == (std::vector<std::string>{"f2", "f3", "f4"}));
    }
    // add_track creates an empty effects chain and still works with existing tracks that
    // carry effects.
    {
        Project project = threeEffectProject();
        Editor editor(project);
        const CommandResult added = execCommand(editor, AddTrackCommand{"New"});
        CHECK(added.affectedTracks == 1U);
        CHECK(added.affectedEffects == 0U);
        CHECK(added.createdIds == (std::vector<std::string>{"t5"}));
        CHECK(editor.project().tracks.size() == 2U);
        CHECK(editor.project().tracks[1].effects.empty());
        CHECK((effectIds(editor.project().tracks[0]) == std::vector<std::string>{"f2", "f3", "f4"}));
        CHECK(validateProject(editor.project()).empty());
    }
}
