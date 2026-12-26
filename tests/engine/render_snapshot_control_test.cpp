#include "test_framework.hpp"

#include "daw/core/document.hpp"
#include "daw/engine/click_track.hpp"
#include "daw/engine/render_snapshot.hpp"
#include "daw/engine/renderer.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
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

ControlEvent makeCc(std::string id, Tick tick, int channel, int number, int value) {
    return ControlEvent{std::move(id), tick, ControlEventType::ControlChange, channel,
                        number,        value, 0};
}

ControlEvent makeBend(std::string id, Tick tick, int channel, int value) {
    return ControlEvent{std::move(id), tick, ControlEventType::PitchBend, channel,
                        0,             value, 0};
}

Project makeSingleClipProject(std::vector<ControlEvent> controlEvents) {
    Project project;
    project.tempoMap = {{0, 500000}};
    project.timeSignatures = {{0, 4, 4}};
    Track track = makeTrack("t1");
    Clip clip = makeClip("c1", 0, 960);
    clip.controlEvents = std::move(controlEvents);
    track.clips = {clip};
    project.tracks = {track};
    return project;
}

std::string invalidMessage(const Project& project) {
    try {
        buildRenderSnapshot(project);
    } catch (const std::invalid_argument& error) {
        return error.what();
    }
    throw Failure("buildRenderSnapshot did not throw std::invalid_argument");
}

void checkClose(double actual, double expected, double tolerance) {
    if (!(std::fabs(actual - expected) <= tolerance)) {
        throw Failure("expected " + std::to_string(expected) + ", got " +
                      std::to_string(actual) + " (tolerance " + std::to_string(tolerance) + ")");
    }
}

std::vector<float> renderClicks(ClickTrack& click, std::size_t frames,
                                std::size_t windowFrames) {
    std::vector<float> collected(frames * 2, 0.0f);
    std::vector<float> window(windowFrames * 2, 0.0f);
    std::size_t done = 0;
    while (done < frames) {
        const std::size_t count = std::min(windowFrames, frames - done);
        std::fill(window.begin(), window.end(), 0.0f);
        click.mix(window.data(), count, done);
        std::copy(window.begin(), window.begin() + static_cast<std::ptrdiff_t>(count * 2),
                  collected.begin() + static_cast<std::ptrdiff_t>(done * 2));
        done += count;
    }
    return collected;
}

double leftAt(const std::vector<float>& interleaved, std::size_t frame) {
    return static_cast<double>(interleaved[frame * 2]);
}

}  // namespace

TEST_CASE(renderSnapshotControlExpandsFourKindsWithExactFields) {
    Project project;
    project.tempoMap = {{0, 500000}};
    project.timeSignatures = {{0, 4, 4}};

    Track track0 = makeTrack("t1");
    Clip clip0 = makeClip("c1", 0, 1920);
    clip0.controlEvents = {
        makeCc("e1", 0, 0, 7, 0),
        makeCc("e2", 100, 1, 11, 127),
        makeCc("e3", 200, 15, 64, 127),
        makeBend("e4", 300, 15, 0),
        makeBend("e5", 400, 0, 16383),
    };
    track0.clips = {clip0};

    Track track1 = makeTrack("t2");
    Clip clip1 = makeClip("c2", 0, 1920);
    clip1.controlEvents = {
        makeCc("e6", 0, 2, 64, 64),
        makeBend("e7", 100, 3, 8192),
    };
    track1.clips = {clip1};
    project.tracks = {track0, track1};

    const RenderSnapshot snapshot = buildRenderSnapshot(project);
    CHECK(snapshot.events.size() == 7);
    CHECK(snapshot.events[0] ==
          (RenderEvent{0, RenderEventKind::ControlChange, 0, 0, 0, 0, 0, 7, 0}));
    CHECK(snapshot.events[1] ==
          (RenderEvent{0, RenderEventKind::ControlChange, 1, 0, 0, 0, 2, 64, 64}));
    CHECK(snapshot.events[2] ==
          (RenderEvent{100, RenderEventKind::ControlChange, 0, 0, 0, 0, 1, 11, 127}));
    CHECK(snapshot.events[3] ==
          (RenderEvent{100, RenderEventKind::PitchBend, 1, 0, 0, 0, 3, 0, 8192}));
    CHECK(snapshot.events[4] ==
          (RenderEvent{200, RenderEventKind::ControlChange, 0, 0, 0, 0, 15, 64, 127}));
    CHECK(snapshot.events[5] ==
          (RenderEvent{300, RenderEventKind::PitchBend, 0, 0, 0, 0, 15, 0, 0}));
    CHECK(snapshot.events[6] ==
          (RenderEvent{400, RenderEventKind::PitchBend, 0, 0, 0, 0, 0, 0, 16383}));
    CHECK(snapshot.endTick == 400);
}

TEST_CASE(renderSnapshotControlIgnoresOtherControlEventTypes) {
    Project project = makeSingleClipProject({
        makeCc("e1", 0, 0, 1, 64),
        makeCc("e2", 0, 0, 74, 100),
        makeCc("e3", 0, 0, 120, 0),
        makeCc("e4", 0, 0, 123, 0),
        ControlEvent{"e5", 0, ControlEventType::ProgramChange, 0, 0, 0, 200},
        ControlEvent{"e6", 0, ControlEventType::PolyPressure, 0, 200, 200, 0},
        ControlEvent{"e7", 0, ControlEventType::ChannelPressure, 0, 0, 999, 0},
        // Ignored types are not validated, even with out-of-range tick/channel/value/program.
        makeCc("e8", -5, 99, 1, 999),
        ControlEvent{"e9", 0, ControlEventType::ProgramChange, 99, 0, 0, 500},
    });

    const RenderSnapshot snapshot = buildRenderSnapshot(project);
    CHECK(snapshot.events.empty());
    CHECK(snapshot.endTick == 0);
}

TEST_CASE(renderSnapshotControlEventsClipWindow) {
    {
        // Window is [960, 1440): relative 0 and 479 stay, 480 and 500 are dropped.
        Project project = makeSingleClipProject({
            makeCc("e1", 0, 0, 7, 100),
            makeCc("e2", 479, 0, 11, 64),
            makeCc("e3", 480, 0, 64, 127),
            makeBend("e4", 500, 0, 8192),
        });
        project.tracks[0].clips[0].startTick = 960;
        project.tracks[0].clips[0].lengthTicks = 480;

        const RenderSnapshot snapshot = buildRenderSnapshot(project);
        CHECK(snapshot.events.size() == 2);
        CHECK(snapshot.events[0] ==
              (RenderEvent{960, RenderEventKind::ControlChange, 0, 0, 0, 0, 0, 7, 100}));
        CHECK(snapshot.events[1] ==
              (RenderEvent{1439, RenderEventKind::ControlChange, 0, 0, 0, 0, 0, 11, 64}));
        CHECK(snapshot.endTick == 1439);
    }
    {
        // A zero-length clip has no playback window and drops every control event.
        Project project = makeSingleClipProject({
            makeCc("e1", 0, 0, 7, 100),
            makeBend("e2", 0, 0, 8192),
        });
        project.tracks[0].clips[0].startTick = 960;
        project.tracks[0].clips[0].lengthTicks = 0;

        const RenderSnapshot snapshot = buildRenderSnapshot(project);
        CHECK(snapshot.events.empty());
        CHECK(snapshot.endTick == 0);
    }
    {
        // Negative clip startTick is allowed: relative tick 0 maps to absolute -100.
        Project project = makeSingleClipProject({
            makeCc("e1", 0, 2, 64, 127),
            makeCc("e2", 1, 2, 7, 32),
        });
        project.tracks[0].clips[0].startTick = -100;
        project.tracks[0].clips[0].lengthTicks = 500;

        const RenderSnapshot snapshot = buildRenderSnapshot(project);
        CHECK(snapshot.events.size() == 2);
        CHECK(snapshot.events[0] ==
              (RenderEvent{-100, RenderEventKind::ControlChange, 0, 0, 0, 0, 2, 64, 127}));
        CHECK(snapshot.events[1] ==
              (RenderEvent{-99, RenderEventKind::ControlChange, 0, 0, 0, 0, 2, 7, 32}));
        CHECK(snapshot.endTick == -99);
    }
}

TEST_CASE(renderSnapshotControlValidationRejectsInvalidFields) {
    {
        Project project = makeSingleClipProject({makeCc("e1", -1, 0, 7, 64)});
        CHECK(invalidMessage(project) == "render snapshot: control event tick out of range");
    }
    {
        Project project = makeSingleClipProject({makeCc("e1", 11, 0, 7, 64)});
        project.tracks[0].clips[0].startTick = kMaxTick - 10;
        CHECK(invalidMessage(project) == "render snapshot: control event tick out of range");
    }
    {
        Project project = makeSingleClipProject({makeCc("e1", 1, 0, 7, 64)});
        project.tracks[0].clips[0].startTick = kMaxTick;
        CHECK(invalidMessage(project) == "render snapshot: control event tick out of range");
    }
    {
        // Absolute tick exactly at kMaxTick is still valid.
        Project project = makeSingleClipProject({makeCc("e1", 10, 0, 7, 64)});
        project.tracks[0].clips[0].startTick = kMaxTick - 10;
        const RenderSnapshot snapshot = buildRenderSnapshot(project);
        CHECK(snapshot.events.size() == 1);
        CHECK(snapshot.events[0].tick == kMaxTick);
        CHECK(snapshot.endTick == kMaxTick);
    }
    {
        // A clip starting at kMaxTick keeps an event at relative tick 0.
        Project project = makeSingleClipProject({makeBend("e1", 0, 0, 8192)});
        project.tracks[0].clips[0].startTick = kMaxTick;
        const RenderSnapshot snapshot = buildRenderSnapshot(project);
        CHECK(snapshot.events.size() == 1);
        CHECK(snapshot.events[0].tick == kMaxTick);
        CHECK(snapshot.endTick == kMaxTick);
    }
    {
        // Out-of-window events are still validated before the window check.
        Project project = makeSingleClipProject({makeCc("e1", 1060, 0, 7, 128)});
        CHECK(invalidMessage(project) == "render snapshot: control event value out of range");
    }
    {
        Project project = makeSingleClipProject({makeCc("e1", 1060, 16, 7, 64)});
        CHECK(invalidMessage(project) == "render snapshot: control event channel out of range");
    }
    {
        Project project = makeSingleClipProject({makeCc("e1", 0, -1, 7, 64)});
        CHECK(invalidMessage(project) == "render snapshot: control event channel out of range");
    }
    {
        Project project = makeSingleClipProject({makeCc("e1", 0, 16, 7, 64)});
        CHECK(invalidMessage(project) == "render snapshot: control event channel out of range");
    }
    {
        Project project = makeSingleClipProject({makeBend("e1", 0, -1, 8192)});
        CHECK(invalidMessage(project) == "render snapshot: control event channel out of range");
    }
    {
        Project project = makeSingleClipProject({makeBend("e1", 0, 16, 8192)});
        CHECK(invalidMessage(project) == "render snapshot: control event channel out of range");
    }
    for (const int number : {7, 11, 64}) {
        for (const int value : {-1, 128}) {
            Project project =
                makeSingleClipProject({makeCc("e1", 0, 0, number, value)});
            CHECK(invalidMessage(project) == "render snapshot: control event value out of range");
        }
    }
    for (const int value : {-1, 16384}) {
        Project project = makeSingleClipProject({makeBend("e1", 0, 0, value)});
        CHECK(invalidMessage(project) == "render snapshot: control event value out of range");
    }
}

TEST_CASE(renderSnapshotControlSameTickOrder) {
    Project project;
    project.tempoMap = {{0, 500000}};
    project.timeSignatures = {{0, 4, 4}};
    Track track = makeTrack("t1");
    Clip clip = makeClip("c1", 0, 1920, {
        Note{"n1", 60, 100, 0, 0, 480},
        Note{"n2", 62, 100, 0, 480, 240},
    });
    // Deliberately non-canonical array order: CC7=64 before CC7=0 must stay that way.
    clip.controlEvents = {
        makeCc("e1", 0, 0, 64, 127),
        makeCc("e2", 480, 0, 7, 64),
        makeCc("e3", 480, 0, 7, 0),
        makeBend("e4", 480, 0, 8192),
    };
    track.clips = {clip};
    project.tracks = {track};

    const RenderSnapshot snapshot = buildRenderSnapshot(project);
    CHECK(snapshot.events.size() == 8);
    CHECK(snapshot.events[0] ==
          (RenderEvent{0, RenderEventKind::ControlChange, 0, 0, 0, 0, 0, 64, 127}));
    CHECK(snapshot.events[1] ==
          (RenderEvent{0, RenderEventKind::NoteOn, 0, 60, 100, 1, 0, 0, 0}));
    CHECK(snapshot.events[2] ==
          (RenderEvent{480, RenderEventKind::ControlChange, 0, 0, 0, 0, 0, 7, 64}));
    CHECK(snapshot.events[3] ==
          (RenderEvent{480, RenderEventKind::ControlChange, 0, 0, 0, 0, 0, 7, 0}));
    CHECK(snapshot.events[4] ==
          (RenderEvent{480, RenderEventKind::PitchBend, 0, 0, 0, 0, 0, 0, 8192}));
    CHECK(snapshot.events[5] ==
          (RenderEvent{480, RenderEventKind::NoteOff, 0, 60, 100, 1, 0, 0, 0}));
    CHECK(snapshot.events[6] ==
          (RenderEvent{480, RenderEventKind::NoteOn, 0, 62, 100, 2, 0, 0, 0}));
    CHECK(snapshot.events[7] ==
          (RenderEvent{720, RenderEventKind::NoteOff, 0, 62, 100, 2, 0, 0, 0}));
    CHECK(snapshot.endTick == 720);
}

TEST_CASE(renderSnapshotControlCrossClipInsertionOrder) {
    Project project;
    project.tempoMap = {{0, 500000}};
    project.timeSignatures = {{0, 4, 4}};

    Track track0 = makeTrack("t1");
    Clip c9 = makeClip("c9", 0, 960);
    c9.controlEvents = {makeCc("e1", 0, 0, 7, 10), makeBend("e2", 0, 0, 200)};
    Clip c10 = makeClip("c10", 0, 960);
    c10.controlEvents = {makeCc("e3", 0, 0, 7, 20), makeBend("e4", 0, 0, 100)};
    // Same startTick: canonical clip order puts c10 before c9.
    track0.clips = {c9, c10};

    Track track1 = makeTrack("t2");
    Clip c1 = makeClip("c1", 0, 960);
    c1.controlEvents = {makeCc("e5", 0, 0, 7, 30), makeBend("e6", 0, 0, 300)};
    track1.clips = {c1};
    project.tracks = {track0, track1};

    const RenderSnapshot snapshot = buildRenderSnapshot(project);
    CHECK(snapshot.events.size() == 6);
    CHECK(snapshot.events[0] ==
          (RenderEvent{0, RenderEventKind::ControlChange, 0, 0, 0, 0, 0, 7, 20}));
    CHECK(snapshot.events[1] ==
          (RenderEvent{0, RenderEventKind::ControlChange, 0, 0, 0, 0, 0, 7, 10}));
    CHECK(snapshot.events[2] ==
          (RenderEvent{0, RenderEventKind::ControlChange, 1, 0, 0, 0, 0, 7, 30}));
    CHECK(snapshot.events[3] ==
          (RenderEvent{0, RenderEventKind::PitchBend, 0, 0, 0, 0, 0, 0, 100}));
    CHECK(snapshot.events[4] ==
          (RenderEvent{0, RenderEventKind::PitchBend, 0, 0, 0, 0, 0, 0, 200}));
    CHECK(snapshot.events[5] ==
          (RenderEvent{0, RenderEventKind::PitchBend, 1, 0, 0, 0, 0, 0, 300}));
}

TEST_CASE(renderSnapshotControlEventExtendsEndTickAndClickRange) {
    Project project;
    project.tempoMap = {{0, 500000}};
    project.timeSignatures = {{0, 4, 4}};
    Track track = makeTrack("t1");
    Clip clip = makeClip("c2", 0, 1920, {Note{"n3", 60, 100, 0, 0, 960}});
    clip.controlEvents = {makeCc("e1", 1500, 0, 64, 127)};
    track.clips = {clip};
    project.tracks = {track};

    // The note ends at tick 960; the control event at 1500 pushes endTick past 960.
    const RenderSnapshot snapshot = buildRenderSnapshot(project);
    CHECK(snapshot.events.size() == 3);
    CHECK(snapshot.events[2] ==
          (RenderEvent{1500, RenderEventKind::ControlChange, 0, 0, 0, 0, 0, 64, 127}));
    CHECK(snapshot.endTick == 1500);

    Renderer renderer(snapshot);
    renderer.prepare({kSampleRate, 512});
    CHECK(renderer.frameForTick(960) == 24000);

    // 4/4 extends the beat table to tick 960: strong at frame 0, weak at frame 24000.
    ClickTrack click;
    click.prepare(snapshot, renderer, kSampleRate);
    click.reset(0);
    const std::vector<float> out = renderClicks(click, 24000 + 1000, 512);
    checkClose(leftAt(out, 8), kClickAmplitude * (1.0 - 8.0 / 960.0), 1e-6);
    checkClose(leftAt(out, 24000 + 12), kClickAmplitude * (1.0 - 12.0 / 960.0), 1e-6);
    checkClose(static_cast<double>(out[(24000 + 12) * 2]),
               static_cast<double>(out[(24000 + 12) * 2 + 1]), 0.0);

    // Without the control event endTick is 960, so the beat table stops at tick 0.
    project.tracks[0].clips[0].controlEvents.clear();
    const RenderSnapshot shortSnapshot = buildRenderSnapshot(project);
    CHECK(shortSnapshot.events.size() == 2);
    CHECK(shortSnapshot.endTick == 960);

    Renderer shortRenderer(shortSnapshot);
    shortRenderer.prepare({kSampleRate, 512});
    ClickTrack shortClick;
    shortClick.prepare(shortSnapshot, shortRenderer, kSampleRate);
    shortClick.reset(0);
    const std::vector<float> shortOut = renderClicks(shortClick, 24000 + 1000, 512);
    checkClose(leftAt(shortOut, 8), kClickAmplitude * (1.0 - 8.0 / 960.0), 1e-6);
    for (std::size_t frame = 960; frame < shortOut.size() / 2; ++frame) {
        CHECK(shortOut[frame * 2] == 0.0f);
    }
}

TEST_CASE(renderSnapshotControlAbsentLeavesEventsAndEndTickUnchanged) {
    Project project;
    project.tempoMap = {{0, 500000}};
    project.timeSignatures = {{0, 4, 4}};
    Track track = makeTrack("t1");
    track.clips = {makeClip("c2", 0, 960, {Note{"n3", 60, 100, 0, 0, 480}})};
    project.tracks = {track};

    const RenderSnapshot snapshot = buildRenderSnapshot(project);
    CHECK(snapshot.events.size() == 2);
    CHECK(snapshot.events[0] ==
          (RenderEvent{0, RenderEventKind::NoteOn, 0, 60, 100, 1, 0, 0, 0}));
    CHECK(snapshot.events[1] ==
          (RenderEvent{480, RenderEventKind::NoteOff, 0, 60, 100, 1, 0, 0, 0}));
    CHECK(snapshot.endTick == 480);
}
