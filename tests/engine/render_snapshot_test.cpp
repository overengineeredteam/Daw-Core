#include "test_framework.hpp"

#include "daw/core/document.hpp"
#include "daw/engine/render_snapshot.hpp"
#include "daw/engine/synth_preset.hpp"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

using namespace daw::core;
using namespace daw::engine;
using namespace daw::test;

namespace {

template <typename Fn>
bool throwsInvalidArgument(Fn&& fn) {
    try {
        fn();
    } catch (const std::invalid_argument&) {
        return true;
    }
    return false;
}

Track makeTrack(std::string id) {
    Track track;
    track.id = std::move(id);
    track.name = "Track";
    return track;
}

Clip makeClip(std::string id, Tick startTick, Tick lengthTicks, std::vector<Note> notes = {}) {
    Clip clip;
    clip.id = std::move(id);
    clip.startTick = startTick;
    clip.lengthTicks = lengthTicks;
    clip.notes = std::move(notes);
    return clip;
}

Project makeExampleProject() {
    Project project;
    project.tempoMap = {{0, 500000}};
    project.timeSignatures = {{0, 4, 4}};
    Track track = makeTrack("t1");
    track.clips = {makeClip("c2", 0, 960, {Note{"n3", 60, 100, 0, 0, 480}})};
    project.tracks = {track};
    return project;
}

std::vector<bool> audibleFlags(const Project& project) {
    const RenderSnapshot snapshot = buildRenderSnapshot(project);
    std::vector<bool> flags;
    for (const auto& track : snapshot.tracks) flags.push_back(track.audible);
    return flags;
}

std::vector<RenderEvent> noteOns(const RenderSnapshot& snapshot) {
    std::vector<RenderEvent> result;
    for (const auto& event : snapshot.events) {
        if (event.kind == RenderEventKind::NoteOn) result.push_back(event);
    }
    return result;
}

std::vector<RenderEvent> noteOffs(const RenderSnapshot& snapshot) {
    std::vector<RenderEvent> result;
    for (const auto& event : snapshot.events) {
        if (event.kind == RenderEventKind::NoteOff) result.push_back(event);
    }
    return result;
}

}  // namespace

TEST_CASE(renderSnapshotEventKindValuesAreSortSemantics) {
    CHECK(static_cast<int>(RenderEventKind::ControlChange) == 0);
    CHECK(static_cast<int>(RenderEventKind::PitchBend) == 1);
    CHECK(static_cast<int>(RenderEventKind::NoteOff) == 2);
    CHECK(static_cast<int>(RenderEventKind::NoteOn) == 3);
}

TEST_CASE(renderSnapshotExampleProject) {
    const Project project = makeExampleProject();
    const RenderSnapshot snapshot = buildRenderSnapshot(project);

    CHECK(snapshot.ppq == 960);
    CHECK(snapshot.endTick == 480);
    CHECK((snapshot.tempoMap == std::vector<TempoEvent>{{0, 500000}}));
    CHECK((snapshot.timeSignatures == std::vector<TimeSignatureEvent>{{0, 4, 4}}));

    CHECK(snapshot.tracks.size() == 1);
    CHECK(snapshot.tracks[0].gain == 1.0);
    CHECK(snapshot.tracks[0].pan == 0.0);
    CHECK(snapshot.tracks[0].audible);
    CHECK(snapshot.tracks[0].preset ==
          (SynthPreset{Waveform::Sine, 0.005, 0.080, 0.70, 0.050, 0.0}));
    CHECK(snapshot.tracks[0].automation.empty());

    CHECK(snapshot.events.size() == 2);
    const RenderEvent& on = snapshot.events[0];
    CHECK(on.tick == 0);
    CHECK(on.kind == RenderEventKind::NoteOn);
    CHECK(on.trackIndex == 0);
    CHECK(on.pitch == 60);
    CHECK(on.velocity == 100);
    CHECK(on.noteInstance == 1);
    CHECK(on.channel == 0);
    CHECK(on.controller == 0);
    CHECK(on.value == 0);

    const RenderEvent& off = snapshot.events[1];
    CHECK(off.tick == 480);
    CHECK(off.kind == RenderEventKind::NoteOff);
    CHECK(off.trackIndex == 0);
    CHECK(off.pitch == 60);
    CHECK(off.velocity == 100);
    CHECK(off.noteInstance == 1);
    CHECK(off.channel == 0);
    CHECK(off.controller == 0);
    CHECK(off.value == 0);
}

TEST_CASE(renderSnapshotClipWindowFiltersAndTruncates) {
    Project project = makeExampleProject();
    // Window is [960, 1440).
    project.tracks[0].clips = {makeClip("c1", 960, 480, {
        Note{"n1", 64, 80, 0, -1, 100},    // absolute start 959: before window
        Note{"n2", 60, 90, 0, 0, 100},     // 960..1060
        Note{"n3", 67, 70, 2, 400, 200},   // 1360..1560, truncated to 1440
        Note{"n4", 69, 60, 1, 480, 100},   // absolute start 1440: at window end
        Note{"n5", 55, 60, 0, 100, 0},     // zero duration
        Note{"n6", 70, 0, 0, 200, 100},    // zero velocity
        Note{"n7", 72, 50, 3, 479, 1},     // 1439..1440, ends exactly at window end
    })};

    const RenderSnapshot snapshot = buildRenderSnapshot(project);
    CHECK(snapshot.events.size() == 6);
    CHECK(snapshot.endTick == 1440);

    // Canonical note order: n2 (0), n6 (200, skipped), n3 (400), n7 (479), n4 (480, skipped).
    CHECK(snapshot.events[0] == (RenderEvent{960, RenderEventKind::NoteOn, 0, 60, 90, 1, 0, 0, 0}));
    CHECK(snapshot.events[1] == (RenderEvent{1060, RenderEventKind::NoteOff, 0, 60, 90, 1, 0, 0, 0}));
    CHECK(snapshot.events[2] == (RenderEvent{1360, RenderEventKind::NoteOn, 0, 67, 70, 2, 2, 0, 0}));
    CHECK(snapshot.events[3] == (RenderEvent{1439, RenderEventKind::NoteOn, 0, 72, 50, 3, 3, 0, 0}));
    CHECK(snapshot.events[4] == (RenderEvent{1440, RenderEventKind::NoteOff, 0, 67, 70, 2, 2, 0, 0}));
    CHECK(snapshot.events[5] == (RenderEvent{1440, RenderEventKind::NoteOff, 0, 72, 50, 3, 3, 0, 0}));
}

TEST_CASE(renderSnapshotZeroLengthClipWindowDropsEveryNote) {
    Project project = makeExampleProject();
    project.tracks[0].clips = {makeClip("c1", 0, 0, {
        Note{"n1", 60, 100, 0, 0, 100},
        Note{"n2", 62, 100, 0, 0, 480},
    })};
    const RenderSnapshot snapshot = buildRenderSnapshot(project);
    CHECK(snapshot.events.empty());
    CHECK(snapshot.endTick == 0);
}

TEST_CASE(renderSnapshotNoteStartingBeforeZeroIsDropped) {
    Project project = makeExampleProject();
    project.tracks[0].clips = {makeClip("c1", 0, 960, {
        Note{"n1", 60, 100, 0, -10, 100},
        Note{"n2", 62, 100, 0, -10, 20},
    })};
    // Both notes start before the window start, even though n2 crosses into it.
    const RenderSnapshot snapshot = buildRenderSnapshot(project);
    CHECK(snapshot.events.empty());
    CHECK(snapshot.endTick == 0);
}

TEST_CASE(renderSnapshotNoteStartingBeforeClipStartWithNegativeClipStart) {
    Project project = makeExampleProject();
    project.tracks[0].clips = {makeClip("c1", -100, 500, {
        Note{"n1", 60, 100, 0, 0, 100},   // absolute start -100: at window start
        Note{"n2", 62, 100, 0, -1, 100},  // absolute start -101: before window
        Note{"n3", 64, 100, 0, 50, 200},  // -50..150
    })};
    const RenderSnapshot snapshot = buildRenderSnapshot(project);
    CHECK(snapshot.events.size() == 4);
    CHECK(snapshot.events[0] == (RenderEvent{-100, RenderEventKind::NoteOn, 0, 60, 100, 1, 0, 0, 0}));
    CHECK(snapshot.events[1] == (RenderEvent{-50, RenderEventKind::NoteOn, 0, 64, 100, 2, 0, 0, 0}));
    CHECK(snapshot.events[2] == (RenderEvent{0, RenderEventKind::NoteOff, 0, 60, 100, 1, 0, 0, 0}));
    CHECK(snapshot.events[3] == (RenderEvent{150, RenderEventKind::NoteOff, 0, 64, 100, 2, 0, 0, 0}));
    CHECK(snapshot.endTick == 150);
}

TEST_CASE(renderSnapshotAudibleRules) {
    // No mute, no solo.
    {
        Project project = makeExampleProject();
        project.tracks.push_back(makeTrack("t2"));
        CHECK((audibleFlags(project) == std::vector<bool>{true, true}));
    }
    // Single muted track.
    {
        Project project = makeExampleProject();
        project.tracks[0].mute = true;
        CHECK((audibleFlags(project) == std::vector<bool>{false}));
    }
    // No solo: muted tracks drop, others stay.
    {
        Project project = makeExampleProject();
        project.tracks.push_back(makeTrack("t2"));
        project.tracks.push_back(makeTrack("t3"));
        project.tracks[0].mute = true;
        project.tracks[2].mute = true;
        CHECK((audibleFlags(project) == std::vector<bool>{false, true, false}));
    }
    // Any solo: only solo && !mute stays.
    {
        Project project = makeExampleProject();
        project.tracks.push_back(makeTrack("t2"));
        project.tracks.push_back(makeTrack("t3"));
        project.tracks[1].solo = true;
        project.tracks[1].mute = true;
        CHECK((audibleFlags(project) == std::vector<bool>{false, false, false}));
    }
    {
        Project project = makeExampleProject();
        project.tracks.push_back(makeTrack("t2"));
        project.tracks.push_back(makeTrack("t3"));
        project.tracks[0].solo = true;
        project.tracks[0].mute = true;
        project.tracks[1].solo = true;
        CHECK((audibleFlags(project) == std::vector<bool>{false, true, false}));
    }
    {
        Project project = makeExampleProject();
        project.tracks.push_back(makeTrack("t2"));
        project.tracks.push_back(makeTrack("t3"));
        project.tracks[0].mute = true;
        project.tracks[2].solo = true;
        CHECK((audibleFlags(project) == std::vector<bool>{false, false, true}));
    }
}

TEST_CASE(renderSnapshotUnknownInstrumentThrows) {
    {
        Project project = makeExampleProject();
        project.tracks[0].instrument = Instrument{"builtin.unknown", "default"};
        CHECK(throwsInvalidArgument([&] { buildRenderSnapshot(project); }));
    }
    {
        Project project = makeExampleProject();
        project.tracks[0].instrument = Instrument{"builtin.synth", "pad"};
        CHECK(throwsInvalidArgument([&] { buildRenderSnapshot(project); }));
    }
    {
        Project project = makeExampleProject();
        project.tracks[0].instrument = Instrument{"", ""};
        CHECK(throwsInvalidArgument([&] { buildRenderSnapshot(project); }));
    }
    {
        // Muted tracks are still validated.
        Project project = makeExampleProject();
        project.tracks[0].mute = true;
        project.tracks[0].instrument = Instrument{"builtin.synth", "lead"};
        CHECK(throwsInvalidArgument([&] { buildRenderSnapshot(project); }));
    }
}

TEST_CASE(renderSnapshotInvalidGainOrPanThrows) {
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    for (const double gain : {nan, inf, -inf}) {
        Project project = makeExampleProject();
        project.tracks[0].gain = gain;
        CHECK(throwsInvalidArgument([&] { buildRenderSnapshot(project); }));
    }
    for (const double pan : {nan, inf, -inf, -1.0001, 1.0001, -2.0, 2.0}) {
        Project project = makeExampleProject();
        project.tracks[0].pan = pan;
        CHECK(throwsInvalidArgument([&] { buildRenderSnapshot(project); }));
    }
}

TEST_CASE(renderSnapshotValidGainAndPanCopiedAsIs) {
    Project project = makeExampleProject();
    project.tracks[0].gain = -2.5;
    project.tracks[0].pan = -1.0;
    project.tracks.push_back(makeTrack("t2"));
    project.tracks[1].gain = 0.0;
    project.tracks[1].pan = 1.0;
    project.tracks.push_back(makeTrack("t3"));
    project.tracks[2].gain = 1e6;
    project.tracks[2].pan = 0.25;

    const RenderSnapshot snapshot = buildRenderSnapshot(project);
    CHECK(snapshot.tracks.size() == 3);
    CHECK(snapshot.tracks[0].gain == -2.5);
    CHECK(snapshot.tracks[0].pan == -1.0);
    CHECK(snapshot.tracks[1].gain == 0.0);
    CHECK(snapshot.tracks[1].pan == 1.0);
    CHECK(snapshot.tracks[2].gain == 1e6);
    CHECK(snapshot.tracks[2].pan == 0.25);
}

TEST_CASE(renderSnapshotMultiTrackMultiClipTrackIndexAndTicks) {
    Project project;
    project.tempoMap = {{0, 500000}};
    project.timeSignatures = {{0, 4, 4}};

    Track track0 = makeTrack("t1");
    track0.gain = 0.8;
    track0.pan = -0.5;
    track0.clips = {
        makeClip("c1", 0, 960, {Note{"n2", 60, 100, 0, 480, 240}}),
        makeClip("c3", 960, 960, {Note{"n4", 64, 80, 1, 0, 480}}),
    };
    Track track1 = makeTrack("t2");
    track1.gain = 0.5;
    track1.pan = 0.5;
    track1.clips = {
        makeClip("c5", 480, 960, {Note{"n6", 67, 70, 2, 240, 240}}),
    };
    project.tracks = {track0, track1};

    const RenderSnapshot snapshot = buildRenderSnapshot(project);
    CHECK(snapshot.tracks.size() == 2);
    CHECK(snapshot.tracks[0].gain == 0.8);
    CHECK(snapshot.tracks[0].pan == -0.5);
    CHECK(snapshot.tracks[1].gain == 0.5);
    CHECK(snapshot.tracks[1].pan == 0.5);

    // n2: 480..720 track 0 instance 1; n4: 960..1440 track 0 instance 2;
    // n6: 720..960 track 1 instance 3.
    CHECK(snapshot.events.size() == 6);
    CHECK(snapshot.events[0] == (RenderEvent{480, RenderEventKind::NoteOn, 0, 60, 100, 1, 0, 0, 0}));
    CHECK(snapshot.events[1] == (RenderEvent{720, RenderEventKind::NoteOff, 0, 60, 100, 1, 0, 0, 0}));
    CHECK(snapshot.events[2] == (RenderEvent{720, RenderEventKind::NoteOn, 1, 67, 70, 3, 2, 0, 0}));
    CHECK(snapshot.events[3] == (RenderEvent{960, RenderEventKind::NoteOff, 1, 67, 70, 3, 2, 0, 0}));
    CHECK(snapshot.events[4] == (RenderEvent{960, RenderEventKind::NoteOn, 0, 64, 80, 2, 1, 0, 0}));
    CHECK(snapshot.events[5] == (RenderEvent{1440, RenderEventKind::NoteOff, 0, 64, 80, 2, 1, 0, 0}));
    CHECK(snapshot.endTick == 1440);
}

TEST_CASE(renderSnapshotAutomationKeepsOnlyGainAndPan) {
    Project project = makeExampleProject();
    project.tracks[0].automation = {
        AutomationLane{"a1", "pan", {{0, -1.0}, {960, 1.0}}},
        AutomationLane{"a2", "vibrato", {{0, 0.5}}},
        AutomationLane{"a3", "gain", {{480, 0.25}}},
        AutomationLane{"a4", "pan", {}},
        AutomationLane{"a5", "Gain", {{0, 0.1}}},
        AutomationLane{"a6", "gainx", {{0, 0.2}}},
    };

    const RenderSnapshot snapshot = buildRenderSnapshot(project);
    const auto& lanes = snapshot.tracks[0].automation;
    CHECK(lanes.size() == 3);
    CHECK(lanes[0].parameter == "pan");
    CHECK(lanes[0].points == (std::vector<AutomationPoint>{{0, -1.0}, {960, 1.0}}));
    CHECK(lanes[1].parameter == "gain");
    CHECK(lanes[1].points == (std::vector<AutomationPoint>{{480, 0.25}}));
    CHECK(lanes[2].parameter == "pan");
    CHECK(lanes[2].points.empty());
}

TEST_CASE(renderSnapshotNormalizationEmptyTablesUseDefaults) {
    Project project = makeExampleProject();
    project.tempoMap.clear();
    project.timeSignatures.clear();
    const RenderSnapshot snapshot = buildRenderSnapshot(project);
    CHECK((snapshot.tempoMap == std::vector<TempoEvent>{{0, 500000}}));
    CHECK((snapshot.timeSignatures == std::vector<TimeSignatureEvent>{{0, 4, 4}}));
}

TEST_CASE(renderSnapshotNormalizationValidTablesAreCopiedAsIs) {
    Project project = makeExampleProject();
    project.tempoMap = {{0, 500000}, {960, 400000}, {1920, 750000}};
    project.timeSignatures = {{0, 4, 4}, {960, 3, 4}, {2880, 6, 8}};
    const RenderSnapshot snapshot = buildRenderSnapshot(project);
    CHECK(snapshot.tempoMap == project.tempoMap);
    CHECK(snapshot.timeSignatures == project.timeSignatures);
}

TEST_CASE(renderSnapshotNormalizationPrependsTickZeroWhenFirstTickPositive) {
    Project project = makeExampleProject();
    project.tempoMap = {{960, 600000}};
    project.timeSignatures = {{480, 3, 4}};
    const RenderSnapshot snapshot = buildRenderSnapshot(project);
    CHECK(snapshot.tempoMap == (std::vector<TempoEvent>{{0, 500000}, {960, 600000}}));
    CHECK(snapshot.timeSignatures ==
          (std::vector<TimeSignatureEvent>{{0, 4, 4}, {480, 3, 4}}));
}

TEST_CASE(renderSnapshotNormalizationSortsAndKeepsLastPerTick) {
    {
        Project project = makeExampleProject();
        project.tempoMap = {{0, 500000}, {480, 600000}, {0, 700000}};
        project.timeSignatures = {{480, 3, 4}, {480, 6, 8}, {960, 2, 2}};
        const RenderSnapshot snapshot = buildRenderSnapshot(project);
        CHECK(snapshot.tempoMap == (std::vector<TempoEvent>{{0, 700000}, {480, 600000}}));
        CHECK(snapshot.timeSignatures ==
              (std::vector<TimeSignatureEvent>{{0, 4, 4}, {480, 6, 8}, {960, 2, 2}}));
    }
    {
        // Unsorted input with no duplicates.
        Project project = makeExampleProject();
        project.tempoMap = {{1920, 600000}, {0, 400000}, {960, 500000}};
        project.timeSignatures = {{960, 3, 4}, {0, 4, 4}};
        const RenderSnapshot snapshot = buildRenderSnapshot(project);
        CHECK(snapshot.tempoMap ==
              (std::vector<TempoEvent>{{0, 400000}, {960, 500000}, {1920, 600000}}));
        CHECK(snapshot.timeSignatures ==
              (std::vector<TimeSignatureEvent>{{0, 4, 4}, {960, 3, 4}}));
    }
    {
        // Duplicate tick 0 keeps the entry that came last in the original array.
        Project project = makeExampleProject();
        project.tempoMap = {{0, 300000}, {0, 400000}, {960, 500000}};
        const RenderSnapshot snapshot = buildRenderSnapshot(project);
        CHECK(snapshot.tempoMap == (std::vector<TempoEvent>{{0, 400000}, {960, 500000}}));
    }
}

TEST_CASE(renderSnapshotNormalizationLeavesNegativeFirstTickUnchanged) {
    {
        Project project = makeExampleProject();
        project.tempoMap = {{960, 400000}, {-480, 600000}};
        project.timeSignatures = {{0, 4, 4}, {-1, 3, 4}};
        const RenderSnapshot snapshot = buildRenderSnapshot(project);
        // buildRenderSnapshot does not reject negative ticks; Renderer::prepare does.
        CHECK(snapshot.tempoMap == (std::vector<TempoEvent>{{-480, 600000}, {960, 400000}}));
        CHECK(snapshot.timeSignatures ==
              (std::vector<TimeSignatureEvent>{{-1, 3, 4}, {0, 4, 4}}));
    }
    {
        // Duplicates are collapsed before the negative-first check.
        Project project = makeExampleProject();
        project.tempoMap = {{0, 500000}, {-10, 600000}, {-10, 700000}};
        const RenderSnapshot snapshot = buildRenderSnapshot(project);
        CHECK(snapshot.tempoMap == (std::vector<TempoEvent>{{-10, 700000}, {0, 500000}}));
    }
}

TEST_CASE(renderSnapshotNoteInstanceNumberingFollowsCanonicalOrder) {
    Project project;
    project.tempoMap = {{0, 500000}};
    project.timeSignatures = {{0, 4, 4}};

    Track track0 = makeTrack("t1");
    // Input arrays are deliberately out of canonical order: clips c9, c10 (same start)
    // sort as c10, c9; notes are numbered in canonical note order, skipping ineligible ones.
    track0.clips = {
        makeClip("c9", 0, 960, {
            Note{"n1", 64, 90, 0, 480, 100},
            Note{"n2", 60, 80, 0, 0, 100},
            Note{"n3", 60, 80, 0, 0, 50},
        }),
        makeClip("c10", 0, 960, {
            Note{"n4", 72, 70, 1, 0, 100},
            Note{"n5", 67, 70, 0, 960, 50},   // out of window
            Note{"n6", 62, 70, 0, 0, 0},      // zero duration
            Note{"n7", 65, 0, 0, 0, 100},     // zero velocity
            Note{"n8", 60, 70, 0, 0, 100},
        }),
        makeClip("c2", 960, 480, {
            Note{"n9", 60, 60, 4, 0, 100},
        }),
    };

    Track track1 = makeTrack("t2");
    track1.clips = {
        makeClip("c1", 0, 960, {Note{"n10", 48, 50, 5, 0, 240}}),
    };
    project.tracks = {track0, track1};

    const RenderSnapshot snapshot = buildRenderSnapshot(project);
    CHECK(snapshot.events.size() == 14);
    CHECK(snapshot.endTick == 1060);

    // Canonical traversal: track0 c10 (n8, n4), c9 (n3, n2, n1), c2 (n9), then track1 c1 (n10).
    const auto ons = noteOns(snapshot);
    CHECK(ons.size() == 7);
    CHECK(ons[0] == (RenderEvent{0, RenderEventKind::NoteOn, 0, 60, 70, 1, 0, 0, 0}));
    CHECK(ons[1] == (RenderEvent{0, RenderEventKind::NoteOn, 0, 72, 70, 2, 1, 0, 0}));
    CHECK(ons[2] == (RenderEvent{0, RenderEventKind::NoteOn, 0, 60, 80, 3, 0, 0, 0}));
    CHECK(ons[3] == (RenderEvent{0, RenderEventKind::NoteOn, 0, 60, 80, 4, 0, 0, 0}));
    CHECK(ons[4] == (RenderEvent{0, RenderEventKind::NoteOn, 1, 48, 50, 7, 5, 0, 0}));
    CHECK(ons[5] == (RenderEvent{480, RenderEventKind::NoteOn, 0, 64, 90, 5, 0, 0, 0}));
    CHECK(ons[6] == (RenderEvent{960, RenderEventKind::NoteOn, 0, 60, 60, 6, 4, 0, 0}));

    const auto offs = noteOffs(snapshot);
    CHECK(offs.size() == 7);
    CHECK(offs[0] == (RenderEvent{50, RenderEventKind::NoteOff, 0, 60, 80, 3, 0, 0, 0}));
    CHECK(offs[1] == (RenderEvent{100, RenderEventKind::NoteOff, 0, 60, 70, 1, 0, 0, 0}));
    CHECK(offs[2] == (RenderEvent{100, RenderEventKind::NoteOff, 0, 72, 70, 2, 1, 0, 0}));
    CHECK(offs[3] == (RenderEvent{100, RenderEventKind::NoteOff, 0, 60, 80, 4, 0, 0, 0}));
    CHECK(offs[4] == (RenderEvent{240, RenderEventKind::NoteOff, 1, 48, 50, 7, 5, 0, 0}));
    CHECK(offs[5] == (RenderEvent{580, RenderEventKind::NoteOff, 0, 64, 90, 5, 0, 0, 0}));
    CHECK(offs[6] == (RenderEvent{1060, RenderEventKind::NoteOff, 0, 60, 60, 6, 4, 0, 0}));
}

TEST_CASE(renderSnapshotEventSortOrder) {
    Project project = makeExampleProject();
    project.tracks[0].clips = {makeClip("c1", 0, 960, {
        Note{"n1", 60, 100, 0, 0, 480},
        Note{"n2", 62, 100, 0, 0, 480},
        Note{"n3", 64, 100, 0, 0, 240},
        Note{"n4", 65, 100, 0, 480, 100},
    })};

    const RenderSnapshot snapshot = buildRenderSnapshot(project);
    // Instances: n1=1, n2=2, n3=3, n4=4.
    CHECK(snapshot.events.size() == 8);
    CHECK(snapshot.events[0] == (RenderEvent{0, RenderEventKind::NoteOn, 0, 60, 100, 1, 0, 0, 0}));
    CHECK(snapshot.events[1] == (RenderEvent{0, RenderEventKind::NoteOn, 0, 62, 100, 2, 0, 0, 0}));
    CHECK(snapshot.events[2] == (RenderEvent{0, RenderEventKind::NoteOn, 0, 64, 100, 3, 0, 0, 0}));
    CHECK(snapshot.events[3] == (RenderEvent{240, RenderEventKind::NoteOff, 0, 64, 100, 3, 0, 0, 0}));
    CHECK(snapshot.events[4] == (RenderEvent{480, RenderEventKind::NoteOff, 0, 60, 100, 1, 0, 0, 0}));
    CHECK(snapshot.events[5] == (RenderEvent{480, RenderEventKind::NoteOff, 0, 62, 100, 2, 0, 0, 0}));
    CHECK(snapshot.events[6] == (RenderEvent{480, RenderEventKind::NoteOn, 0, 65, 100, 4, 0, 0, 0}));
    CHECK(snapshot.events[7] == (RenderEvent{580, RenderEventKind::NoteOff, 0, 65, 100, 4, 0, 0, 0}));
    CHECK(snapshot.endTick == 580);
}

TEST_CASE(renderSnapshotExpandsSelectedControlEvents) {
    Project project = makeExampleProject();
    Clip clip = makeClip("c2", 0, 960, {Note{"n3", 60, 100, 0, 0, 480}});
    clip.controlEvents = {
        ControlEvent{"e1", 0, ControlEventType::ControlChange, 0, 7, 100, 0},
        ControlEvent{"e2", 0, ControlEventType::ControlChange, 0, 11, 64, 0},
        ControlEvent{"e3", 0, ControlEventType::ControlChange, 0, 64, 127, 0},
        ControlEvent{"e4", 0, ControlEventType::PitchBend, 0, 0, 8192, 0},
        ControlEvent{"e5", 0, ControlEventType::ControlChange, 0, 1, 64, 0},
        ControlEvent{"e6", 0, ControlEventType::ProgramChange, 0, 0, 0, 5},
        ControlEvent{"e7", 0, ControlEventType::PolyPressure, 0, 60, 64, 0},
        ControlEvent{"e8", 0, ControlEventType::ChannelPressure, 0, 0, 64, 0},
        ControlEvent{"e9", 480, ControlEventType::ControlChange, 0, 64, 0, 0},
    };
    project.tracks[0].clips = {clip};

    const RenderSnapshot snapshot = buildRenderSnapshot(project);
    CHECK(snapshot.events.size() == 7);
    CHECK(snapshot.events[0] ==
          (RenderEvent{0, RenderEventKind::ControlChange, 0, 0, 0, 0, 0, 7, 100}));
    CHECK(snapshot.events[1] ==
          (RenderEvent{0, RenderEventKind::ControlChange, 0, 0, 0, 0, 0, 11, 64}));
    CHECK(snapshot.events[2] ==
          (RenderEvent{0, RenderEventKind::ControlChange, 0, 0, 0, 0, 0, 64, 127}));
    CHECK(snapshot.events[3] ==
          (RenderEvent{0, RenderEventKind::PitchBend, 0, 0, 0, 0, 0, 0, 8192}));
    CHECK(snapshot.events[4] ==
          (RenderEvent{0, RenderEventKind::NoteOn, 0, 60, 100, 1, 0, 0, 0}));
    CHECK(snapshot.events[5] ==
          (RenderEvent{480, RenderEventKind::ControlChange, 0, 0, 0, 0, 0, 64, 0}));
    CHECK(snapshot.events[6] ==
          (RenderEvent{480, RenderEventKind::NoteOff, 0, 60, 100, 1, 0, 0, 0}));
    CHECK(snapshot.endTick == 480);
}

TEST_CASE(renderSnapshotControlEventsOutsideWindowAreDropped) {
    // A CC7 outside the clip window [0, 960) is still excluded, so it produces no events.
    Project project = makeExampleProject();
    Clip clip = makeClip("c2", 0, 960, {});
    clip.controlEvents = {
        ControlEvent{"e1", 960 + 100, ControlEventType::ControlChange, 0, 7, 100, 0},
    };
    project.tracks[0].clips = {clip};
    const RenderSnapshot snapshot = buildRenderSnapshot(project);
    CHECK(snapshot.events.empty());
    CHECK(snapshot.endTick == 0);
}

TEST_CASE(renderSnapshotEmptyProject) {
    Project project;
    const RenderSnapshot snapshot = buildRenderSnapshot(project);
    CHECK(snapshot.ppq == project.ppq);
    CHECK(snapshot.endTick == 0);
    CHECK((snapshot.tempoMap == std::vector<TempoEvent>{{0, 500000}}));
    CHECK((snapshot.timeSignatures == std::vector<TimeSignatureEvent>{{0, 4, 4}}));
    CHECK(snapshot.tracks.empty());
    CHECK(snapshot.events.empty());
}

TEST_CASE(renderSnapshotValidationStopsAtFirstInvalidTrack) {
    {
        Project project = makeExampleProject();
        project.tracks[0].gain = std::numeric_limits<double>::infinity();
        project.tracks[0].instrument = Instrument{"builtin.unknown", "default"};
        CHECK(throwsInvalidArgument([&] { buildRenderSnapshot(project); }));
    }
    {
        // A later invalid track still rejects the whole snapshot.
        Project project = makeExampleProject();
        project.tracks.push_back(makeTrack("t2"));
        project.tracks[1].automation = {AutomationLane{"a1", "vibrato", {{0, 0.5}}}};
        project.tracks[1].instrument = Instrument{"builtin.synth", "unknown"};
        CHECK(throwsInvalidArgument([&] { buildRenderSnapshot(project); }));
    }
}

TEST_CASE(renderSnapshotDoesNotReferenceOrMutateProject) {
    Project project = makeExampleProject();
    project.tracks[0].automation = {AutomationLane{"a1", "gain", {{0, 0.5}}}};
    const Project original = project;

    RenderSnapshot snapshot = buildRenderSnapshot(project);
    CHECK(project == original);

    // Mutating the project after the fact must not affect the snapshot copies.
    project.tempoMap[0].microsecondsPerQuarter = 250000;
    project.timeSignatures.clear();
    project.tracks[0].gain = 0.1;
    project.tracks[0].automation[0].points[0].value = 0.9;
    project.tracks[0].clips[0].notes[0].pitch = 72;
    project.tracks.clear();

    CHECK((snapshot.tempoMap == std::vector<TempoEvent>{{0, 500000}}));
    CHECK((snapshot.timeSignatures == std::vector<TimeSignatureEvent>{{0, 4, 4}}));
    CHECK(snapshot.tracks.size() == 1);
    CHECK(snapshot.tracks[0].gain == 1.0);
    CHECK(snapshot.tracks[0].automation[0].points[0].value == 0.5);
    CHECK(snapshot.events.size() == 2);
    CHECK(snapshot.events[0].pitch == 60);
}
