#include "test_framework.hpp"

#include "daw/core/document.hpp"
#include "daw/engine/render_snapshot.hpp"
#include "daw/engine/synth_preset.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace daw::core;
using namespace daw::engine;
using namespace daw::test;

constexpr int kSampleRate = 48000;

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

Clip makeLoopClip(std::string id, Tick startTick, Tick lengthTicks, Tick loopTicks,
                  std::vector<Note> notes = {}) {
    Clip clip = makeClip(std::move(id), startTick, lengthTicks, std::move(notes));
    clip.loopEnabled = true;
    clip.loopTicks = loopTicks;
    return clip;
}

Clip makeAudioClip(std::string id, Tick startTick, Tick lengthTicks, std::string sourceId) {
    Clip clip = makeClip(std::move(id), startTick, lengthTicks);
    clip.kind = ClipKind::Audio;
    clip.sourceId = std::move(sourceId);
    return clip;
}

ControlEvent makeCc(std::string id, Tick tick, int channel, int number, int value) {
    return ControlEvent{std::move(id), tick, ControlEventType::ControlChange, channel,
                        number,        value, 0};
}

ControlEvent makeBend(std::string id, Tick tick, int channel, int value) {
    return ControlEvent{std::move(id), tick, ControlEventType::PitchBend, channel,
                        0,             value, 0};
}

Track makeSamplerTrack(std::string id, std::string sourceId) {
    Track track = makeTrack(std::move(id));
    track.instrument = Instrument{"builtin.sampler", std::move(sourceId)};
    return track;
}

Project makeMidiProject(std::vector<Note> notes) {
    Project project;
    project.tempoMap = {{0, 500000}};
    project.timeSignatures = {{0, 4, 4}};
    Track track = makeTrack("t1");
    track.clips = {makeClip("c2", 0, 960, std::move(notes))};
    project.tracks = {track};
    return project;
}

std::shared_ptr<const std::vector<float>> makePcm(std::vector<float> samples) {
    return std::make_shared<const std::vector<float>>(std::move(samples));
}

AudioSourceBuffer makeBuffer(int sampleRate, std::size_t frameCount) {
    AudioSourceBuffer buffer;
    buffer.sampleRate = sampleRate;
    buffer.frameCount = frameCount;
    buffer.interleaved = makePcm(std::vector<float>(frameCount * 2, 0.5f));
    return buffer;
}

// Builds a project with one audio source `s3` (sampleRate 48000, 4 frames) and one
// audio clip referencing it, plus a matching table entry.
Project makeAudioProject() {
    Project project;
    project.tempoMap = {{0, 500000}};
    project.timeSignatures = {{0, 4, 4}};
    project.audioSources = {AudioSource{"s3", "tone.wav", kSampleRate, 2, 4}};
    Track track = makeTrack("t1");
    track.clips = {makeAudioClip("c4", 0, 4, "s3")};
    project.tracks = {track};
    return project;
}

AudioSourceTable makeAudioTable() {
    AudioSourceTable table;
    table["s3"] = makeBuffer(kSampleRate, 4);
    return table;
}

template <typename Fn>
std::string invalidMessage(Fn&& fn) {
    try {
        fn();
    } catch (const std::invalid_argument& error) {
        return error.what();
    }
    throw Failure("buildRenderSnapshot did not throw std::invalid_argument");
}

std::string buildMessage(const Project& project) {
    return invalidMessage([&] { (void)buildRenderSnapshot(project); });
}

std::string buildMessage(const Project& project, const AudioSourceTable& audio) {
    return invalidMessage([&] { (void)buildRenderSnapshot(project, audio); });
}

std::vector<RenderEvent> noteEvents(const RenderSnapshot& snapshot, RenderEventKind kind) {
    std::vector<RenderEvent> result;
    for (const auto& event : snapshot.events) {
        if (event.kind == kind) result.push_back(event);
    }
    return result;
}

std::vector<RenderEvent> noteOns(const RenderSnapshot& snapshot) {
    return noteEvents(snapshot, RenderEventKind::NoteOn);
}

std::vector<RenderEvent> noteOffs(const RenderSnapshot& snapshot) {
    return noteEvents(snapshot, RenderEventKind::NoteOff);
}

std::vector<RenderEvent> controlEventsOf(const RenderSnapshot& snapshot) {
    std::vector<RenderEvent> result;
    for (const auto& event : snapshot.events) {
        if (event.kind == RenderEventKind::ControlChange ||
            event.kind == RenderEventKind::PitchBend) {
            result.push_back(event);
        }
    }
    return result;
}

}  // namespace

// --- MIDI clip loop expansion (docs/data-models.md 14.5, FR-3 acceptance) ---

TEST_CASE(renderSnapshotLoopShortNoteRepeatsEveryCycle) {
    Project project = makeMidiProject({});
    project.tracks[0].clips = {makeLoopClip("c2", 0, 1920, 480, {
        Note{"n1", 60, 100, 0, 0, 200},
    })};

    const RenderSnapshot snapshot = buildRenderSnapshot(project);
    const auto ons = noteOns(snapshot);
    const auto offs = noteOffs(snapshot);
    CHECK(ons.size() == 4);
    CHECK(offs.size() == 4);
    for (std::size_t i = 0; i < 4; ++i) {
        CHECK(ons[i] == (RenderEvent{static_cast<Tick>(i * 480), RenderEventKind::NoteOn, 0, 60,
                                     100, static_cast<std::uint32_t>(i + 1), 0, 0, 0}));
        CHECK(offs[i] == (RenderEvent{static_cast<Tick>(i * 480 + 200), RenderEventKind::NoteOff,
                                      0, 60, 100, static_cast<std::uint32_t>(i + 1), 0, 0, 0}));
    }
    CHECK(snapshot.endTick == 1640);
}

TEST_CASE(renderSnapshotLoopLongNoteTruncatesAtCycleEnd) {
    Project project = makeMidiProject({});
    project.tracks[0].clips = {makeLoopClip("c2", 0, 1920, 480, {
        Note{"n1", 60, 100, 0, 0, 500},
    })};

    const RenderSnapshot snapshot = buildRenderSnapshot(project);
    const auto ons = noteOns(snapshot);
    const auto offs = noteOffs(snapshot);
    CHECK(ons.size() == 4);
    CHECK(offs.size() == 4);
    for (std::size_t i = 0; i < 4; ++i) {
        CHECK(ons[i].tick == static_cast<Tick>(i * 480));
        CHECK(offs[i].tick == static_cast<Tick>((i + 1) * 480));
        CHECK(ons[i].noteInstance == static_cast<std::uint32_t>(i + 1));
        CHECK(offs[i].noteInstance == static_cast<std::uint32_t>(i + 1));
    }
    CHECK(snapshot.endTick == 1920);
}

TEST_CASE(renderSnapshotLoopHidesNotesAtOrBeyondLoopTicks) {
    Project project = makeMidiProject({});
    project.tracks[0].clips = {makeLoopClip("c2", 0, 1920, 480, {
        Note{"n1", 60, 100, 0, 480, 100},
        Note{"n2", 62, 100, 0, 500, 100},
        Note{"n3", 64, 100, 0, 479, 100},
    })};

    const RenderSnapshot snapshot = buildRenderSnapshot(project);
    const auto ons = noteOns(snapshot);
    CHECK(ons.size() == 4);
    for (const auto& on : ons) {
        CHECK(on.pitch == 64);
        CHECK(on.tick % 480 == 479);
    }
    CHECK(ons[0].tick == 479);
    CHECK(ons[3].tick == 1919);
    // The hidden notes did not consume instance numbers either: 1..4 only.
    for (std::size_t i = 0; i < 4; ++i) {
        CHECK(ons[i].noteInstance == static_cast<std::uint32_t>(i + 1));
    }
}

TEST_CASE(renderSnapshotLoopLastCopyTruncatedAtNonMultipleWindowEnd) {
    Project project = makeMidiProject({});
    // Window end 1001 falls in the middle of cycle k=2 (960..1440).
    project.tracks[0].clips = {makeLoopClip("c2", 0, 1001, 480, {
        Note{"n1", 60, 100, 0, 40, 100},
    })};

    const RenderSnapshot snapshot = buildRenderSnapshot(project);
    const auto ons = noteOns(snapshot);
    const auto offs = noteOffs(snapshot);
    CHECK(ons.size() == 3);
    CHECK(offs.size() == 3);
    // k=0: 40..140, k=1: 520..620, k=2: 1000..1001 (truncated at the window end).
    CHECK(ons[0].tick == 40);
    CHECK(offs[0].tick == 140);
    CHECK(ons[1].tick == 520);
    CHECK(offs[1].tick == 620);
    CHECK(ons[2].tick == 1000);
    CHECK(offs[2].tick == 1001);
    for (std::size_t i = 0; i < 3; ++i) {
        CHECK(ons[i].noteInstance == static_cast<std::uint32_t>(i + 1));
        CHECK(offs[i].noteInstance == static_cast<std::uint32_t>(i + 1));
    }
    CHECK(snapshot.endTick == 1001);
}

TEST_CASE(renderSnapshotLoopNoteInstanceOrderAndCanonicalWithinCycle) {
    // 14.7 example: clip c2 [0, 1920) loop 480; n1 rel 0 dur 200, n2 rel 500 (hidden),
    // n3 rel 400 dur 200; e4 CC7 rel 240, e5 CC7 rel 600 (hidden).
    Project project = makeMidiProject({});
    Clip clip = makeLoopClip("c2", 0, 1920, 480, {
        Note{"n1", 60, 100, 0, 0, 200},
        Note{"n2", 62, 90, 0, 500, 100},
        Note{"n3", 64, 80, 0, 400, 200},
    });
    clip.controlEvents = {
        makeCc("e4", 240, 0, 7, 100),
        makeCc("e5", 600, 0, 7, 0),
    };
    project.tracks[0].clips = {clip};

    const RenderSnapshot snapshot = buildRenderSnapshot(project);
    const auto ons = noteOns(snapshot);
    const auto offs = noteOffs(snapshot);
    CHECK(ons.size() == 8);
    CHECK(offs.size() == 8);

    // Instance order: k ascending, canonical note order (n1 then n3) within each k.
    // k=0: n1 (0..200, #1), n3 (400..480, #2)
    // k=1: n1 (480..680, #3), n3 (880..960, #4)
    // k=2: n1 (960..1160, #5), n3 (1360..1440, #6)
    // k=3: n1 (1440..1640, #7), n3 (1840..1920, #8)
    CHECK((ons[0].pitch == 60 && ons[0].tick == 0 && ons[0].noteInstance == 1));
    CHECK((ons[1].pitch == 64 && ons[1].tick == 400 && ons[1].noteInstance == 2));
    CHECK((ons[2].pitch == 60 && ons[2].tick == 480 && ons[2].noteInstance == 3));
    CHECK((ons[3].pitch == 64 && ons[3].tick == 880 && ons[3].noteInstance == 4));
    CHECK((ons[4].pitch == 60 && ons[4].tick == 960 && ons[4].noteInstance == 5));
    CHECK((ons[5].pitch == 64 && ons[5].tick == 1360 && ons[5].noteInstance == 6));
    CHECK((ons[6].pitch == 60 && ons[6].tick == 1440 && ons[6].noteInstance == 7));
    CHECK((ons[7].pitch == 64 && ons[7].tick == 1840 && ons[7].noteInstance == 8));

    // n1 offs: 200, 680, 1160, 1640; n3 offs: 480, 960, 1440, 1920.
    CHECK(offs[0] == (RenderEvent{200, RenderEventKind::NoteOff, 0, 60, 100, 1, 0, 0, 0}));
    CHECK(offs[1] == (RenderEvent{480, RenderEventKind::NoteOff, 0, 64, 80, 2, 0, 0, 0}));
    CHECK(offs[2] == (RenderEvent{680, RenderEventKind::NoteOff, 0, 60, 100, 3, 0, 0, 0}));
    CHECK(offs[3] == (RenderEvent{960, RenderEventKind::NoteOff, 0, 64, 80, 4, 0, 0, 0}));
    CHECK(offs[4] == (RenderEvent{1160, RenderEventKind::NoteOff, 0, 60, 100, 5, 0, 0, 0}));
    CHECK(offs[5] == (RenderEvent{1440, RenderEventKind::NoteOff, 0, 64, 80, 6, 0, 0, 0}));
    CHECK(offs[6] == (RenderEvent{1640, RenderEventKind::NoteOff, 0, 60, 100, 7, 0, 0, 0}));
    CHECK(offs[7] == (RenderEvent{1920, RenderEventKind::NoteOff, 0, 64, 80, 8, 0, 0, 0}));

    // e4 repeats at 240, 720, 1200, 1680; e5 is hidden (rel 600 >= 480).
    const auto controls = controlEventsOf(snapshot);
    CHECK(controls.size() == 4);
    for (std::size_t i = 0; i < 4; ++i) {
        CHECK(controls[i] == (RenderEvent{static_cast<Tick>(240 + i * 480),
                                          RenderEventKind::ControlChange, 0, 0, 0, 0, 0, 7, 100}));
    }
    CHECK(snapshot.endTick == 1920);
}

TEST_CASE(renderSnapshotLoopControlEventsRepeatAndOnlyFourKindsExpand) {
    Project project = makeMidiProject({});
    Clip clip = makeLoopClip("c2", 0, 1000, 480, {});
    clip.controlEvents = {
        makeCc("e1", 240, 0, 7, 100),
        makeCc("e2", 500, 0, 7, 0),  // rel >= loopTicks: hidden
        makeCc("e3", 100, 0, 1, 64),  // not one of the four expanded kinds
        makeBend("e4", 0, 1, 8192),
        ControlEvent{"e5", 50, ControlEventType::ProgramChange, 0, 0, 0, 3},
        ControlEvent{"e6", 60, ControlEventType::ChannelPressure, 0, 0, 64, 0},
        ControlEvent{"e7", 70, ControlEventType::PolyPressure, 60, 64, 64, 0},
        makeCc("e8", 300, 2, 64, 127),
        makeCc("e9", 400, 3, 11, 32),
        makeBend("e10", 300, 3, 0),
    };
    project.tracks[0].clips = {clip};

    const RenderSnapshot snapshot = buildRenderSnapshot(project);
    // Expected:
    // e4 (PitchBend): 0, 480, 960
    // e1 (CC7=100): 240, 720
    // e8 (CC64=127): 300, 780
    // e9 (CC11=32) at 400, 880; e10 (PitchBend=0) at 300, 780
    // hidden: e2 (rel 500)
    // ignored: e3 (CC1), e5, e6, e7
    const auto controls = controlEventsOf(snapshot);
    CHECK(controls.size() == 11);
    CHECK(controls[0] == (RenderEvent{0, RenderEventKind::PitchBend, 0, 0, 0, 0, 1, 0, 8192}));
    CHECK(controls[1] == (RenderEvent{240, RenderEventKind::ControlChange, 0, 0, 0, 0, 0, 7, 100}));
    CHECK(controls[2] == (RenderEvent{300, RenderEventKind::ControlChange, 0, 0, 0, 0, 2, 64, 127}));
    CHECK(controls[3] == (RenderEvent{300, RenderEventKind::PitchBend, 0, 0, 0, 0, 3, 0, 0}));
    CHECK(controls[4] == (RenderEvent{400, RenderEventKind::ControlChange, 0, 0, 0, 0, 3, 11, 32}));
    CHECK(controls[5] == (RenderEvent{480, RenderEventKind::PitchBend, 0, 0, 0, 0, 1, 0, 8192}));
    CHECK(controls[6] == (RenderEvent{720, RenderEventKind::ControlChange, 0, 0, 0, 0, 0, 7, 100}));
    CHECK(controls[7] == (RenderEvent{780, RenderEventKind::ControlChange, 0, 0, 0, 0, 2, 64, 127}));
    CHECK(controls[8] == (RenderEvent{780, RenderEventKind::PitchBend, 0, 0, 0, 0, 3, 0, 0}));
    CHECK(controls[9] == (RenderEvent{880, RenderEventKind::ControlChange, 0, 0, 0, 0, 3, 11, 32}));
    CHECK(controls[10] == (RenderEvent{960, RenderEventKind::PitchBend, 0, 0, 0, 0, 1, 0, 8192}));
    CHECK(snapshot.endTick == 960);
}

TEST_CASE(renderSnapshotLoopZeroLengthClipHasNoCopies) {
    Project project = makeMidiProject({});
    Clip clip = makeLoopClip("c2", 0, 0, 480, {Note{"n1", 60, 100, 0, 0, 100}});
    clip.controlEvents = {makeCc("e1", 0, 0, 7, 100)};
    project.tracks[0].clips = {clip};

    const RenderSnapshot snapshot = buildRenderSnapshot(project);
    CHECK(snapshot.events.empty());
    CHECK(snapshot.endTick == 0);
}

TEST_CASE(renderSnapshotLoopTicksAtLeastLengthTicksGivesOneCopy) {
    {
        Project project = makeMidiProject({});
        project.tracks[0].clips = {makeLoopClip("c2", 0, 480, 960, {
            Note{"n1", 60, 100, 0, 0, 100},
            Note{"n2", 62, 100, 0, 400, 400},
        })};
        const RenderSnapshot snapshot = buildRenderSnapshot(project);
        const auto ons = noteOns(snapshot);
        const auto offs = noteOffs(snapshot);
        CHECK(ons.size() == 2);
        CHECK(offs.size() == 2);
        CHECK(ons[0].tick == 0);
        CHECK(offs[0].tick == 100);
        CHECK(ons[1].tick == 400);
        // Truncated to the window end, not to the (larger) loop period.
        CHECK(offs[1].tick == 480);
        CHECK(ons[0].noteInstance == 1);
        CHECK(ons[1].noteInstance == 2);
    }
    {
        // loopTicks == lengthTicks: exactly one cycle.
        Project project = makeMidiProject({});
        Clip clip = makeLoopClip("c2", 0, 480, 480, {Note{"n1", 60, 100, 0, 400, 100}});
        clip.controlEvents = {makeCc("e1", 400, 0, 7, 64)};
        project.tracks[0].clips = {clip};
        const RenderSnapshot snapshot = buildRenderSnapshot(project);
        CHECK(snapshot.events.size() == 3);
        CHECK(snapshot.endTick == 480);
    }
}

TEST_CASE(renderSnapshotLoopRespectsClipStartTick) {
    Project project = makeMidiProject({});
    project.tracks[0].clips = {makeLoopClip("c2", 960, 960, 480, {
        Note{"n1", 60, 100, 0, 0, 200},
    })};
    Clip& clip = project.tracks[0].clips[0];
    clip.controlEvents = {makeCc("e1", 0, 0, 7, 100)};

    const RenderSnapshot snapshot = buildRenderSnapshot(project);
    const auto ons = noteOns(snapshot);
    CHECK(ons.size() == 2);
    CHECK(ons[0].tick == 960);
    CHECK(ons[1].tick == 1440);
    const auto controls = controlEventsOf(snapshot);
    CHECK(controls.size() == 2);
    CHECK(controls[0].tick == 960);
    CHECK(controls[1].tick == 1440);
    CHECK(snapshot.endTick == 1640);
}

TEST_CASE(renderSnapshotNonLoopClipOutputMatchesV07Behavior) {
    // Non-looped clip uses exactly the pre-v0.8 expansion: no hidden region, notes at
    // rel >= anything still play, and zero duration/velocity notes are dropped.
    Project project = makeMidiProject({});
    Clip clip = makeClip("c2", 0, 960, {
        Note{"n1", 60, 100, 0, 0, 200},
        Note{"n2", 62, 100, 0, 500, 100},
        Note{"n3", 64, 0, 0, 0, 100},
        Note{"n4", 65, 100, 0, 0, 0},
        Note{"n5", 67, 80, 1, 400, 700},
    });
    clip.controlEvents = {makeCc("e1", 500, 0, 7, 100), makeCc("e2", 960, 0, 7, 0)};
    project.tracks[0].clips = {clip};

    const RenderSnapshot snapshot = buildRenderSnapshot(project);
    const auto ons = noteOns(snapshot);
    const auto offs = noteOffs(snapshot);
    CHECK(ons.size() == 3);
    CHECK(offs.size() == 3);
    // Instances: n1 #1, n5 #2, n2 #3 (zero duration/velocity notes take no number).
    CHECK(ons[0] == (RenderEvent{0, RenderEventKind::NoteOn, 0, 60, 100, 1, 0, 0, 0}));
    CHECK(ons[1] == (RenderEvent{400, RenderEventKind::NoteOn, 0, 67, 80, 2, 1, 0, 0}));
    CHECK(ons[2] == (RenderEvent{500, RenderEventKind::NoteOn, 0, 62, 100, 3, 0, 0, 0}));
    CHECK(offs[0] == (RenderEvent{200, RenderEventKind::NoteOff, 0, 60, 100, 1, 0, 0, 0}));
    CHECK(offs[1] == (RenderEvent{600, RenderEventKind::NoteOff, 0, 62, 100, 3, 0, 0, 0}));
    CHECK(offs[2] == (RenderEvent{960, RenderEventKind::NoteOff, 0, 67, 80, 2, 1, 0, 0}));
    const auto controls = controlEventsOf(snapshot);
    CHECK(controls.size() == 1);
    CHECK(controls[0] == (RenderEvent{500, RenderEventKind::ControlChange, 0, 0, 0, 0, 0, 7, 100}));
    CHECK(snapshot.endTick == 960);
    CHECK(snapshot.audioSources.empty());
    CHECK(snapshot.audioClips.empty());
    CHECK(snapshot.tracks[0].samplerSourceIndex == -1);
}

TEST_CASE(renderSnapshotLoopUnvalidatedFieldsFallBackToNonLoop) {
    {
        // loopEnabled true but loopTicks == 0: treated as non-looped, no throw.
        Project project = makeMidiProject({Note{"n1", 60, 100, 0, 500, 100}});
        Clip clip = makeClip("c2", 0, 960, project.tracks[0].clips[0].notes);
        clip.loopEnabled = true;
        clip.loopTicks = 0;
        clip.controlEvents = {makeCc("e1", 500, 0, 7, 100)};
        project.tracks[0].clips = {clip};

        const RenderSnapshot snapshot = buildRenderSnapshot(project);
        CHECK(snapshot.events.size() == 3);
        CHECK(noteOns(snapshot)[0].tick == 500);
        CHECK(controlEventsOf(snapshot)[0].tick == 500);
    }
    {
        // loopEnabled false but loopTicks != 0: also non-looped.
        Project project = makeMidiProject({Note{"n1", 60, 100, 0, 500, 100}});
        Clip clip = project.tracks[0].clips[0];
        clip.loopEnabled = false;
        clip.loopTicks = 480;
        project.tracks[0].clips = {clip};

        const RenderSnapshot snapshot = buildRenderSnapshot(project);
        CHECK(snapshot.events.size() == 2);
        CHECK(noteOns(snapshot)[0].tick == 500);
    }
    {
        // Negative loopTicks with loopEnabled true: non-looped too.
        Project project = makeMidiProject({Note{"n1", 60, 100, 0, 500, 100}});
        Clip clip = makeClip("c2", 0, 960, project.tracks[0].clips[0].notes);
        clip.loopEnabled = true;
        clip.loopTicks = -10;
        project.tracks[0].clips = {clip};

        const RenderSnapshot snapshot = buildRenderSnapshot(project);
        CHECK(snapshot.events.size() == 2);
        CHECK(noteOns(snapshot)[0].tick == 500);
    }
}

// --- Table-less overload ---

TEST_CASE(renderSnapshotWithoutAudioDataMatchesV07ForPlainProjects) {
    const Project project = makeMidiProject({Note{"n1", 60, 100, 0, 0, 480}});
    const RenderSnapshot snapshot = buildRenderSnapshot(project);
    CHECK(snapshot.audioSources.empty());
    CHECK(snapshot.audioClips.empty());
    CHECK(snapshot.tracks.size() == 1);
    CHECK(snapshot.tracks[0].samplerSourceIndex == -1);
    CHECK(snapshot.events.size() == 2);
    CHECK(snapshot.endTick == 480);
}

TEST_CASE(renderSnapshotWithoutAudioDataRejectsAudioClipsAndSamplerTracks) {
    {
        const Project project = makeAudioProject();
        CHECK(buildMessage(project) == "render snapshot: audio data is required for 's3'");
    }
    {
        Project project = makeMidiProject({Note{"n1", 60, 100, 0, 0, 480}});
        project.tracks[0] = makeSamplerTrack("t1", "s7");
        project.tracks[0].clips = {makeClip("c2", 0, 960, {Note{"n1", 60, 100, 0, 0, 480}})};
        CHECK(buildMessage(project) == "render snapshot: audio data is required for 's7'");
    }
    {
        // Even if Project.audioSources does not define the source, the message still
        // names the referenced sourceId.
        Project project = makeAudioProject();
        project.audioSources.clear();
        CHECK(buildMessage(project) == "render snapshot: audio data is required for 's3'");
    }
}

TEST_CASE(renderSnapshotWithoutAudioDataReportsFirstSourceInTrackOrder) {
    {
        // Track 0 synthesizer with audio clip, track 1 sampler: clip source wins first.
        Project project = makeAudioProject();
        Track synth = makeTrack("t2");
        synth.clips = {makeAudioClip("c1", 0, 10, "s1")};
        Track sampler = makeSamplerTrack("t3", "s2");
        project.tracks = {synth, sampler};
        CHECK(buildMessage(project) == "render snapshot: audio data is required for 's1'");
    }
    {
        // Track 0 sampler, track 1 audio clip: the earlier track's instrument wins.
        Project project = makeAudioProject();
        Track sampler = makeSamplerTrack("t1", "s2");
        Track synth = makeTrack("t2");
        synth.clips = {makeAudioClip("c1", 0, 10, "s1")};
        project.tracks = {sampler, synth};
        CHECK(buildMessage(project) == "render snapshot: audio data is required for 's2'");
    }
    {
        // Same track with sampler instrument and an audio clip: instrument first.
        Project project = makeAudioProject();
        Track sampler = makeSamplerTrack("t1", "s2");
        sampler.clips = {
            makeAudioClip("c10", 0, 10, "s1"),
            makeAudioClip("c11", 10, 10, "s9"),
        };
        project.tracks = {sampler};
        CHECK(buildMessage(project) == "render snapshot: audio data is required for 's2'");
    }
    {
        // Within a track, clips are visited in canonical order (startTick then id).
        Project project = makeAudioProject();
        Track track = makeTrack("t1");
        track.clips = {
            makeAudioClip("c9", 100, 10, "s8"),
            makeAudioClip("c10", 100, 10, "s7"),
            makeAudioClip("c2", 0, 10, "s1"),
        };
        project.tracks = {track};
        CHECK(buildMessage(project) == "render snapshot: audio data is required for 's1'");
    }
}

// --- Table overload: audio model, ordering, validation ---

TEST_CASE(renderSnapshotWithAudioTablePopulatesSourcesAndClips) {
    Project project;
    project.tempoMap = {{0, 500000}};
    project.timeSignatures = {{0, 4, 4}};
    project.audioSources = {
        AudioSource{"s10", "b.wav", kSampleRate, 2, 2},
        AudioSource{"s2", "a.wav", 44100, 2, 3},
    };

    Track track0 = makeTrack("t1");
    Clip c1 = makeAudioClip("c9", 0, 4, "s10");
    c1.sourceOffsetTicks = 5;
    c1.gain = 0.25;
    c1.fadeInTicks = 1;
    c1.fadeOutTicks = 2;
    c1.loopEnabled = true;
    c1.loopTicks = 2;
    Clip c2 = makeAudioClip("c10", 100, 20, "s2");
    track0.clips = {c1, c2};

    Track track1 = makeTrack("t2");
    track1.clips = {makeAudioClip("c3", 50, 6, "s10")};
    project.tracks = {track0, track1};

    AudioSourceTable table;
    auto pcmS10 = makePcm({1.0f, 0.5f, 0.25f, 0.125f});
    table["s10"] = AudioSourceBuffer{kSampleRate, 2, pcmS10};
    auto pcmS2 = makePcm({0.1f, 0.2f, 0.3f, 0.4f, 0.5f, 0.6f});
    table["s2"] = AudioSourceBuffer{44100, 3, pcmS2};

    const RenderSnapshot snapshot = buildRenderSnapshot(project, table);
    // audioSources: only referenced sources, sorted by id ("s10" < "s2").
    CHECK(snapshot.audioSources.size() == 2);
    CHECK(snapshot.audioSources[0].id == "s10");
    CHECK(snapshot.audioSources[0].sampleRate == kSampleRate);
    CHECK(snapshot.audioSources[0].frameCount == 2);
    CHECK(snapshot.audioSources[0].interleaved == pcmS10);
    CHECK(snapshot.audioSources[1].id == "s2");
    CHECK(snapshot.audioSources[1].sampleRate == 44100);
    CHECK(snapshot.audioSources[1].frameCount == 3);
    CHECK(snapshot.audioSources[1].interleaved == pcmS2);

    // audioClips: track order then canonical clip order (c10 before c9 at same start).
    CHECK(snapshot.audioClips.size() == 3);
    CHECK(snapshot.audioClips[0] ==
          (RenderAudioClip{0, 4, 0, 0, 5, 0.25, 1, 2, true, 2}));
    CHECK(snapshot.audioClips[1] ==
          (RenderAudioClip{100, 20, 0, 1, 0, 1.0, 0, 0, false, 0}));
    CHECK(snapshot.audioClips[2] ==
          (RenderAudioClip{50, 6, 1, 0, 0, 1.0, 0, 0, false, 0}));
    CHECK(snapshot.tracks[0].samplerSourceIndex == -1);
    CHECK(snapshot.tracks[1].samplerSourceIndex == -1);
    CHECK(snapshot.events.empty());
    CHECK(snapshot.endTick == 120);
}

TEST_CASE(renderSnapshotAudioSourceReferencedOnceEvenFromMultipleClips) {
    Project project = makeAudioProject();
    project.tracks[0].clips.push_back(makeAudioClip("c5", 10, 4, "s3"));
    const AudioSourceTable table = makeAudioTable();

    const RenderSnapshot snapshot = buildRenderSnapshot(project, table);
    CHECK(snapshot.audioSources.size() == 1);
    CHECK(snapshot.audioClips.size() == 2);
    CHECK(snapshot.audioClips[0].sourceIndex == 0);
    CHECK(snapshot.audioClips[1].sourceIndex == 0);
}

TEST_CASE(renderSnapshotUnreferencedTableEntriesAreIgnoredAndNotValidated) {
    Project project = makeAudioProject();
    AudioSourceTable table = makeAudioTable();
    AudioSourceBuffer bogus;
    bogus.sampleRate = -5;
    bogus.frameCount = 999;
    bogus.interleaved = nullptr;
    table["zz"] = bogus;
    table["s99"] = AudioSourceBuffer{12345, 1, makePcm({0.0f})};

    const RenderSnapshot snapshot = buildRenderSnapshot(project, table);
    CHECK(snapshot.audioSources.size() == 1);
    CHECK(snapshot.audioSources[0].id == "s3");
}

TEST_CASE(renderSnapshotSamplerTrackUsesAudioSourceIndex) {
    Project project;
    project.tempoMap = {{0, 500000}};
    project.timeSignatures = {{0, 4, 4}};
    project.audioSources = {
        AudioSource{"s3", "tone.wav", kSampleRate, 2, 4},
        AudioSource{"s1", "other.wav", kSampleRate, 2, 2},
    };
    Track sampler = makeSamplerTrack("t1", "s3");
    sampler.clips = {makeClip("c2", 0, 960, {Note{"n1", 60, 100, 0, 0, 240}})};
    Track synth = makeTrack("t2");
    synth.clips = {makeAudioClip("c5", 0, 10, "s1")};
    project.tracks = {sampler, synth};

    AudioSourceTable table;
    table["s3"] = makeBuffer(kSampleRate, 4);
    table["s1"] = makeBuffer(kSampleRate, 2);

    const RenderSnapshot snapshot = buildRenderSnapshot(project, table);
    CHECK(snapshot.audioSources.size() == 2);
    CHECK(snapshot.audioSources[0].id == "s1");
    CHECK(snapshot.audioSources[1].id == "s3");
    CHECK(snapshot.tracks[0].samplerSourceIndex == 1);
    CHECK(snapshot.tracks[1].samplerSourceIndex == -1);
    // Sampler track keeps the default SynthPreset{} and still expands its notes.
    CHECK(snapshot.tracks[0].preset == SynthPreset{});
    CHECK(snapshot.tracks[1].preset ==
          (SynthPreset{Waveform::Sine, 0.005, 0.080, 0.70, 0.050, 0.0}));
    CHECK(snapshot.events.size() == 2);
    CHECK(snapshot.events[0] ==
          (RenderEvent{0, RenderEventKind::NoteOn, 0, 60, 100, 1, 0, 0, 0}));
    CHECK(snapshot.events[1] ==
          (RenderEvent{240, RenderEventKind::NoteOff, 0, 60, 100, 1, 0, 0, 0}));
    CHECK(snapshot.audioClips.size() == 1);
    CHECK(snapshot.audioClips[0].sourceIndex == 0);
    CHECK(snapshot.endTick == 240);
}

TEST_CASE(renderSnapshotUnknownInstrumentMessagesUnchanged) {
    {
        Project project = makeMidiProject({});
        project.tracks[0].instrument = Instrument{"builtin.synths", "default"};
        CHECK(buildMessage(project) ==
              "track 0 uses unknown instrument 'builtin.synths' / preset 'default'");
    }
    {
        Project project = makeMidiProject({});
        project.tracks[0].instrument = Instrument{"builtin.synth", "pad"};
        CHECK(buildMessage(project) ==
              "track 0 uses unknown instrument 'builtin.synth' / preset 'pad'");
    }
    {
        // Even with a table present the instrument still has to be known.
        Project project = makeMidiProject({});
        project.audioSources = {AudioSource{"s3", "tone.wav", kSampleRate, 2, 4}};
        project.tracks[0].instrument = Instrument{"builtin.synths", "default"};
        const AudioSourceTable table = makeAudioTable();
        CHECK(buildMessage(project, table) ==
              "track 0 uses unknown instrument 'builtin.synths' / preset 'default'");
    }
}

TEST_CASE(renderSnapshotWithTableMissingSourceMessages) {
    {
        // Audio clip source missing from the PCM table.
        Project project = makeAudioProject();
        AudioSourceTable table;
        CHECK(buildMessage(project, table) == "render snapshot: audio data is missing for 's3'");
    }
    {
        // Sampler preset missing from the PCM table.
        Project project;
        project.audioSources = {AudioSource{"s3", "tone.wav", kSampleRate, 2, 4}};
        Track sampler = makeSamplerTrack("t1", "s3");
        project.tracks = {sampler};
        AudioSourceTable table;
        CHECK(buildMessage(project, table) == "render snapshot: audio data is missing for 's3'");
    }
    {
        // Sampler preset missing from Project.audioSources (table entry present or not).
        Project project;
        Track sampler = makeSamplerTrack("t1", "s7");
        project.tracks = {sampler};
        AudioSourceTable table;
        CHECK(buildMessage(project, table) == "render snapshot: audio data is missing for 's7'");
        table["s7"] = makeBuffer(kSampleRate, 4);
        CHECK(buildMessage(project, table) == "render snapshot: audio data is missing for 's7'");
    }
    {
        // Audio clip source missing from Project.audioSources even if the table has it.
        Project project = makeAudioProject();
        project.audioSources.clear();
        AudioSourceTable table = makeAudioTable();
        CHECK(buildMessage(project, table) ==
              "render snapshot: audio clip source 's3' does not exist");
    }
    {
        // Empty sourceId is reported with the same message.
        Project project = makeAudioProject();
        project.audioSources.clear();
        project.tracks[0].clips = {makeAudioClip("c4", 0, 4, "")};
        const AudioSourceTable table = makeAudioTable();
        CHECK(buildMessage(project, table) == "render snapshot: audio clip source '' does not exist");
    }
}

TEST_CASE(renderSnapshotWithTableSourceMetadataValidation) {
    {
        Project project = makeAudioProject();
        project.audioSources[0].sampleRate = 0;
        AudioSourceTable table = makeAudioTable();
        CHECK(buildMessage(project, table) ==
              "render snapshot: audio source 's3' has invalid sample rate");
    }
    {
        Project project = makeAudioProject();
        project.audioSources[0].sampleRate = -1;
        AudioSourceTable table = makeAudioTable();
        CHECK(buildMessage(project, table) ==
              "render snapshot: audio source 's3' has invalid sample rate");
    }
    {
        Project project = makeAudioProject();
        project.audioSources[0].sampleRate = 0x7FFFFFFF;
        AudioSourceTable table = makeAudioTable();
        // Metadata validation runs before the buffer comparison.
        CHECK(buildMessage(project, table) ==
              "render snapshot: audio data for 's3' does not match the project");
    }
    {
        Project project = makeAudioProject();
        project.audioSources[0].channels = 1;
        AudioSourceTable table = makeAudioTable();
        CHECK(buildMessage(project, table) ==
              "render snapshot: audio source 's3' channels must be 2");
    }
    {
        Project project = makeAudioProject();
        project.audioSources[0].channels = 3;
        AudioSourceTable table = makeAudioTable();
        CHECK(buildMessage(project, table) ==
              "render snapshot: audio source 's3' channels must be 2");
    }
    {
        // Source metadata is validated for sampler references too.
        Project project;
        project.audioSources = {AudioSource{"s3", "tone.wav", kSampleRate, 1, 4}};
        project.tracks = {makeSamplerTrack("t1", "s3")};
        AudioSourceTable table = makeAudioTable();
        CHECK(buildMessage(project, table) ==
              "render snapshot: audio source 's3' channels must be 2");
    }
}

TEST_CASE(renderSnapshotWithTableBufferMismatchMessages) {
    {
        // sampleRate mismatch.
        Project project = makeAudioProject();
        AudioSourceTable table = makeAudioTable();
        table["s3"].sampleRate = 44100;
        CHECK(buildMessage(project, table) ==
              "render snapshot: audio data for 's3' does not match the project");
    }
    {
        // frameCount mismatch (buffer side).
        Project project = makeAudioProject();
        AudioSourceTable table = makeAudioTable();
        table["s3"].frameCount = 5;
        table["s3"].interleaved = makePcm(std::vector<float>(10, 0.25f));
        CHECK(buildMessage(project, table) ==
              "render snapshot: audio data for 's3' does not match the project");
    }
    {
        // frameCount differs between Project and table even when sizes align.
        Project project = makeAudioProject();
        project.audioSources[0].frameCount = 2;
        AudioSourceTable table = makeAudioTable();
        CHECK(buildMessage(project, table) ==
              "render snapshot: audio data for 's3' does not match the project");
    }
    {
        // Null interleaved buffer.
        Project project = makeAudioProject();
        AudioSourceTable table = makeAudioTable();
        table["s3"].interleaved = nullptr;
        CHECK(buildMessage(project, table) ==
              "render snapshot: audio data for 's3' does not match the project");
    }
    {
        // Wrong interleaved size (too small).
        Project project = makeAudioProject();
        AudioSourceTable table = makeAudioTable();
        table["s3"].interleaved = makePcm(std::vector<float>(7, 0.25f));
        CHECK(buildMessage(project, table) ==
              "render snapshot: audio data for 's3' does not match the project");
    }
    {
        // Wrong interleaved size (too big).
        Project project = makeAudioProject();
        AudioSourceTable table = makeAudioTable();
        table["s3"].interleaved = makePcm(std::vector<float>(9, 0.25f));
        CHECK(buildMessage(project, table) ==
              "render snapshot: audio data for 's3' does not match the project");
    }
    {
        // Zero-frame source: empty interleaved is valid, null is not.
        Project project = makeAudioProject();
        project.audioSources[0].frameCount = 0;
        AudioSourceTable table = makeAudioTable();
        table["s3"].frameCount = 0;
        table["s3"].interleaved = makePcm({});
        const RenderSnapshot snapshot = buildRenderSnapshot(project, table);
        CHECK(snapshot.audioSources.size() == 1);
        CHECK(snapshot.audioSources[0].frameCount == 0);
        table["s3"].interleaved = nullptr;
        CHECK(buildMessage(project, table) ==
              "render snapshot: audio data for 's3' does not match the project");
    }
}

TEST_CASE(renderSnapshotWithTableAudioClipGainValidation) {
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    for (const double gain : {nan, inf, -inf}) {
        Project project = makeAudioProject();
        project.tracks[0].clips[0].gain = gain;
        const AudioSourceTable table = makeAudioTable();
        CHECK(buildMessage(project, table) == "render snapshot: audio clip gain must be finite");
    }
    for (const double gain : {-0.001, -1.0}) {
        Project project = makeAudioProject();
        project.tracks[0].clips[0].gain = gain;
        const AudioSourceTable table = makeAudioTable();
        CHECK(buildMessage(project, table) ==
              "render snapshot: audio clip gain must not be negative");
    }
    {
        // gain 0 is allowed and copied.
        Project project = makeAudioProject();
        project.tracks[0].clips[0].gain = 0.0;
        const AudioSourceTable table = makeAudioTable();
        const RenderSnapshot snapshot = buildRenderSnapshot(project, table);
        CHECK(snapshot.audioClips.size() == 1);
        CHECK(snapshot.audioClips[0].gain == 0.0);
    }
}

TEST_CASE(renderSnapshotWithTableValidationFollowsTrackThenClipOrder) {
    {
        // Two bad sources: the earlier one in track order is reported.
        Project project;
        project.audioSources = {
            AudioSource{"s1", "a.wav", kSampleRate, 2, 4},
            AudioSource{"s2", "b.wav", kSampleRate, 2, 4},
        };
        Track track0 = makeTrack("t1");
        track0.clips = {makeAudioClip("c2", 0, 4, "s2")};
        Track track1 = makeTrack("t2");
        track1.clips = {makeAudioClip("c3", 0, 4, "s1")};
        project.tracks = {track0, track1};
        AudioSourceTable table;
        table["s2"] = makeBuffer(kSampleRate, 4);
        // s1 missing from the table.
        CHECK(buildMessage(project, table) == "render snapshot: audio data is missing for 's1'");
    }
    {
        // Sampler instrument on track 0 is validated before track 1's clips.
        Project project;
        project.audioSources = {AudioSource{"s3", "tone.wav", kSampleRate, 2, 4}};
        Track sampler = makeSamplerTrack("t1", "s3");
        Track other = makeTrack("t2");
        other.clips = {makeAudioClip("c4", 0, 4, "s3")};
        project.tracks = {sampler, other};
        AudioSourceTable table = makeAudioTable();
        table["s3"].frameCount = 99;
        // s3 is resolved once at the sampler track; the mismatch is reported there.
        CHECK(buildMessage(project, table) ==
              "render snapshot: audio data for 's3' does not match the project");
    }
    {
        // Audio clip gain is validated in canonical clip order: c10 precedes c9 at the
        // same startTick, so its negative gain is reported before c9's non-finite gain.
        Project project = makeAudioProject();
        Clip late = makeAudioClip("c9", 0, 4, "s3");
        late.gain = std::numeric_limits<double>::quiet_NaN();
        Clip early = makeAudioClip("c10", 0, 4, "s3");
        early.gain = -1.0;
        project.tracks[0].clips = {late, early};
        const AudioSourceTable table = makeAudioTable();
        CHECK(buildMessage(project, table) ==
              "render snapshot: audio clip gain must not be negative");
    }
}

// --- endTick ---

TEST_CASE(renderSnapshotEndTickIncludesAudioClips) {
    {
        // Only audio clips: max(startTick + lengthTicks).
        Project project = makeAudioProject();
        project.tracks[0].clips = {
            makeAudioClip("c4", 0, 50, "s3"),
            makeAudioClip("c5", 200, 120, "s3"),
            makeAudioClip("c6", 100, 20, "s3"),
        };
        const AudioSourceTable table = makeAudioTable();
        const RenderSnapshot snapshot = buildRenderSnapshot(project, table);
        CHECK(snapshot.events.empty());
        CHECK(snapshot.endTick == 320);
    }
    {
        // Zero-length audio clips do not affect endTick at all.
        Project project = makeAudioProject();
        project.tracks[0].clips = {makeAudioClip("c4", 500, 0, "s3")};
        const AudioSourceTable table = makeAudioTable();
        const RenderSnapshot snapshot = buildRenderSnapshot(project, table);
        CHECK(snapshot.audioClips.size() == 1);
        CHECK(snapshot.endTick == 0);
    }
    {
        // Events and audio clips: take the larger end.
        Project project = makeAudioProject();
        Track midi = makeTrack("t2");
        midi.clips = {makeClip("c1", 0, 960, {Note{"n1", 60, 100, 0, 0, 300}})};
        Track audio = makeTrack("t3");
        audio.clips = {
            makeAudioClip("c4", 1000, 500, "s3"),
            makeAudioClip("c5", 2000, 0, "s3"),
        };
        project.tracks = {midi, audio};
        const AudioSourceTable table = makeAudioTable();
        const RenderSnapshot snapshot = buildRenderSnapshot(project, table);
        CHECK(snapshot.endTick == 1500);
    }
    {
        // Audio earlier than the last event does not shrink endTick.
        Project project = makeAudioProject();
        Track midi = makeTrack("t2");
        midi.clips = {makeClip("c1", 0, 960, {Note{"n1", 60, 100, 0, 0, 480}})};
        Track audio = makeTrack("t3");
        audio.clips = {makeAudioClip("c4", 0, 10, "s3")};
        project.tracks = {midi, audio};
        const AudioSourceTable table = makeAudioTable();
        const RenderSnapshot snapshot = buildRenderSnapshot(project, table);
        CHECK(snapshot.endTick == 480);
    }
    {
        // No audio: unchanged from v0.7.
        Project project = makeMidiProject({Note{"n1", 60, 100, 0, 0, 480}});
        const RenderSnapshot snapshot = buildRenderSnapshot(project);
        CHECK(snapshot.endTick == 480);
    }
}

TEST_CASE(renderSnapshotWithTableDoesNotMutateProjectOrTables) {
    Project project = makeAudioProject();
    Track sampler = makeSamplerTrack("t2", "s3");
    project.tracks.push_back(sampler);
    AudioSourceTable table = makeAudioTable();
    const Project originalProject = project;
    const AudioSourceTable originalTable = table;
    const std::vector<float> originalPcm = *table["s3"].interleaved;

    const RenderSnapshot snapshot = buildRenderSnapshot(project, table);
    CHECK(project == originalProject);
    CHECK(table.size() == originalTable.size());
    CHECK(*table["s3"].interleaved == originalPcm);
    CHECK(snapshot.audioSources.size() == 1);
    CHECK(snapshot.audioSources[0].interleaved == table["s3"].interleaved);
    CHECK(snapshot.tracks[1].samplerSourceIndex == 0);
}

TEST_CASE(renderSnapshotWithTableAudioClipZeroLengthStillListedAndValidated) {
    Project project = makeAudioProject();
    project.tracks[0].clips[0].lengthTicks = 0;
    AudioSourceTable table = makeAudioTable();
    const RenderSnapshot snapshot = buildRenderSnapshot(project, table);
    CHECK(snapshot.audioClips.size() == 1);
    CHECK(snapshot.audioClips[0].lengthTicks == 0);
    CHECK(snapshot.endTick == 0);
    // A zero-length clip still references its source, so the source is validated.
    table["s3"].sampleRate = 22050;
    CHECK(buildMessage(project, table) ==
          "render snapshot: audio data for 's3' does not match the project");
}

TEST_CASE(renderSnapshotWithTableAudioClipTrackOrderAcrossTracks) {
    Project project = makeAudioProject();
    project.tempoMap = {{0, 500000}};
    project.timeSignatures = {{0, 4, 4}};
    project.audioSources = {
        AudioSource{"s3", "tone.wav", kSampleRate, 2, 4},
        AudioSource{"s1", "other.wav", kSampleRate, 2, 4},
    };
    Track track0 = makeTrack("t1");
    track0.clips = {makeAudioClip("c9", 20, 4, "s1"), makeAudioClip("c10", 20, 4, "s3")};
    Track track1 = makeTrack("t2");
    track1.clips = {makeAudioClip("c2", 0, 4, "s1")};
    project.tracks = {track0, track1};
    AudioSourceTable table;
    table["s1"] = makeBuffer(kSampleRate, 4);
    table["s3"] = makeBuffer(kSampleRate, 4);

    const RenderSnapshot snapshot = buildRenderSnapshot(project, table);
    CHECK(snapshot.audioSources.size() == 2);
    CHECK(snapshot.audioSources[0].id == "s1");
    CHECK(snapshot.audioSources[1].id == "s3");
    CHECK(snapshot.audioClips.size() == 3);
    CHECK(snapshot.audioClips[0] ==
          (RenderAudioClip{20, 4, 0, 1, 0, 1.0, 0, 0, false, 0}));
    CHECK(snapshot.audioClips[1] ==
          (RenderAudioClip{20, 4, 0, 0, 0, 1.0, 0, 0, false, 0}));
    CHECK(snapshot.audioClips[2] ==
          (RenderAudioClip{0, 4, 1, 0, 0, 1.0, 0, 0, false, 0}));
}

TEST_CASE(renderSnapshotLoopedControlEventValidationAndOverflow) {
    {
        // Validation happens before the loop-region filter: a hidden but invalid event
        // still throws the same messages as the non-looped path.
        Project project = makeMidiProject({});
        Clip clip = makeLoopClip("c2", 0, 1920, 480, {});
        clip.controlEvents = {makeCc("e1", 600, 0, 7, 128)};
        project.tracks[0].clips = {clip};
        CHECK(buildMessage(project) == "render snapshot: control event value out of range");
    }
    {
        Project project = makeMidiProject({});
        Clip clip = makeLoopClip("c2", 0, 1920, 480, {});
        clip.controlEvents = {makeCc("e1", 600, 16, 7, 64)};
        project.tracks[0].clips = {clip};
        CHECK(buildMessage(project) == "render snapshot: control event channel out of range");
    }
    {
        // A repeated copy that would land beyond kMaxTick is rejected, even though it is
        // also beyond the clip window end.
        Project project = makeMidiProject({});
        Clip clip = makeLoopClip("c2", kMaxTick - 100, 200, 100, {});
        clip.controlEvents = {makeCc("e1", 50, 0, 7, 64)};
        project.tracks[0].clips = {clip};
        CHECK(buildMessage(project) == "render snapshot: control event tick out of range");
    }
    {
        // Non-expanded event kinds at rel >= loopTicks stay ignored without validation.
        Project project = makeMidiProject({});
        Clip clip = makeLoopClip("c2", 0, 1920, 480, {});
        clip.controlEvents = {makeCc("e1", 600, 99, 1, 999)};
        project.tracks[0].clips = {clip};
        const RenderSnapshot snapshot = buildRenderSnapshot(project);
        CHECK(snapshot.events.empty());
    }
}

TEST_CASE(renderSnapshotLoopedNoteEdgeCases) {
    {
        // Note ending exactly on the cycle end is not truncated; note at rel loopTicks-1
        // with duration 1 ends at the cycle end and is kept.
        Project project = makeMidiProject({});
        project.tracks[0].clips = {makeLoopClip("c2", 0, 960, 480, {
            Note{"n1", 60, 100, 0, 479, 1},
            Note{"n2", 62, 100, 0, 0, 0},
            Note{"n3", 64, 0, 0, 0, 100},
        })};
        const RenderSnapshot snapshot = buildRenderSnapshot(project);
        const auto ons = noteOns(snapshot);
        const auto offs = noteOffs(snapshot);
        CHECK(ons.size() == 2);
        CHECK(ons[0].tick == 479);
        CHECK(offs[0].tick == 480);
        CHECK(ons[1].tick == 959);
        CHECK(offs[1].tick == 960);
        CHECK(ons[0].noteInstance == 1);
        CHECK(ons[1].noteInstance == 2);
    }
    {
        // Non-zero clip startTick with multiple cycles and a looped control event.
        Project project = makeMidiProject({});
        Clip clip = makeLoopClip("c2", 100, 700, 300, {
            Note{"n1", 60, 100, 0, 0, 100},
        });
        clip.controlEvents = {makeCc("e1", 300, 0, 7, 1)};  // hidden, rel == loopTicks
        project.tracks[0].clips = {clip};
        const RenderSnapshot snapshot = buildRenderSnapshot(project);
        const auto ons = noteOns(snapshot);
        CHECK(ons.size() == 3);
        CHECK(ons[0].tick == 100);
        CHECK(ons[1].tick == 400);
        CHECK(ons[2].tick == 700);
        CHECK(controlEventsOf(snapshot).empty());
        CHECK(snapshot.endTick == 800);
    }
}
