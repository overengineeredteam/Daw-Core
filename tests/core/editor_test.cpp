#include "test_framework.hpp"

#include "daw/core/document.hpp"
#include "daw/core/editor.hpp"
#include "allocation_hook.hpp"

#include <atomic>
#include <cstddef>
#include <new>
#include <stdexcept>
#include <utility>

#include <chrono>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

using namespace daw::core;
using namespace daw::test;

namespace {

EditCommand addTrack(std::string name) {
    return TestCommand{TestCommand::Kind::AddTrack, std::move(name)};
}

template <typename Fn>
bool throwsCommandError(Fn&& fn) {
    try {
        fn();
    } catch (const CommandError&) {
        return true;
    }
    return false;
}

// Undo keeps nextId monotonic, so a restored snapshot differs from the copy taken at the
// time only in nextId when IDs were allocated after it.
bool sameContent(const Project& left, const Project& right) {
    Project a = left;
    Project b = right;
    a.nextId = 0;
    b.nextId = 0;
    return a == b;
}

}  // namespace

TEST_CASE(editorInitialState) {
    Editor editor;
    CHECK(editor.version() == 0U);
    CHECK(!editor.canUndo());
    CHECK(!editor.canRedo());
    CHECK(editor.undoLimit() == 100U);
    CHECK(editor.project().tracks.empty());
    CHECK(!editor.undo());
    CHECK(!editor.redo());
    CHECK(editor.version() == 0U);
}

TEST_CASE(editorSuccessfulTransactionAdvancesVersion) {
    Editor editor;
    const Project before = editor.project();
    const std::vector<EditCommand> commands{addTrack("Lead")};
    const CommandResult result = editor.executeBatch(commands, 0);

    CHECK(editor.version() == 1U);
    CHECK(editor.canUndo());
    CHECK(!editor.canRedo());
    CHECK(editor.project().tracks.size() == 1U);
    CHECK(editor.project().tracks[0].id == "t1");
    CHECK(editor.project().tracks[0].name == "Lead");
    CHECK(editor.project().nextId == 2U);
    CHECK(editor.project() != before);
    CHECK(result.affectedTracks == 1U);
    CHECK(result.affectedClips == 0U);
    CHECK(result.createdIds == std::vector<std::string>{"t1"});
}

TEST_CASE(editorFailedTransactionHasNoSideEffects) {
    Editor editor;
    editor.executeBatch(std::vector<EditCommand>{addTrack("First")}, 0);
    const Project before = editor.project();

    const std::vector<EditCommand> commands{TestCommand{TestCommand::Kind::FailBeforeEdit, "Bad"}};
    CHECK(throwsCommandError([&] { editor.executeBatch(commands, 1); }));

    CHECK(editor.version() == 1U);
    CHECK(editor.project() == before);
    CHECK(editor.canUndo());
    CHECK(!editor.canRedo());

    CHECK(editor.undo());
    CHECK(editor.project().tracks.empty());
    CHECK(!editor.canUndo());
}

TEST_CASE(editorUndoRedoRestoresSnapshotsAndKeepsIds) {
    Editor editor;
    editor.executeBatch(std::vector<EditCommand>{addTrack("One")}, 0);
    const Project afterFirst = editor.project();
    editor.executeBatch(std::vector<EditCommand>{addTrack("Two")}, 1);
    const Project afterSecond = editor.project();
    CHECK(afterSecond.tracks.size() == 2U);
    CHECK(afterSecond.tracks[0].id == "t1");
    CHECK(afterSecond.tracks[1].id == "t2");
    const std::uint64_t nextIdBefore = editor.project().nextId;

    CHECK(editor.undo());
    CHECK(editor.version() == 3U);
    CHECK(sameContent(editor.project(), afterFirst));
    CHECK(editor.project().tracks[0].id == "t1");
    CHECK(editor.project().nextId >= nextIdBefore);
    CHECK(editor.canUndo());
    CHECK(editor.canRedo());

    CHECK(editor.redo());
    CHECK(editor.version() == 4U);
    CHECK(editor.project().tracks.size() == 2U);
    CHECK(editor.project().tracks[0].id == "t1");
    CHECK(editor.project().tracks[1].id == "t2");
    CHECK(editor.project() == afterSecond);
    CHECK(editor.project().nextId >= nextIdBefore);
    CHECK(editor.canUndo());
    CHECK(!editor.canRedo());

    CHECK(editor.undo());
    CHECK(editor.undo());
    CHECK(editor.version() == 6U);
    CHECK(editor.project().tracks.empty());
    CHECK(editor.project().nextId >= nextIdBefore);
    CHECK(!editor.canUndo());
    CHECK(editor.canRedo());
}

TEST_CASE(editorBatchFailureRollsBackEarlierCommands) {
    Editor editor;
    const Project initial = editor.project();

    const std::vector<EditCommand> commands{
        addTrack("Kept"),
        TestCommand{TestCommand::Kind::FailAfterEdit, "Partial"},
    };
    CHECK(throwsCommandError([&] { editor.executeBatch(commands, 0); }));

    CHECK(editor.version() == 0U);
    CHECK(editor.project() == initial);
    CHECK(!editor.canUndo());
    CHECK(!editor.canRedo());

    // A failed batch must stay failed even when the failure comes from argument validation
    // after an earlier command already mutated the project.
    const std::vector<EditCommand> invalidSecond{
        addTrack("First"),
        TestCommand{TestCommand::Kind::AddTrack, ""},
    };
    CHECK(throwsCommandError([&] { editor.executeBatch(invalidSecond, 0); }));
    CHECK(editor.project() == initial);
    CHECK(editor.version() == 0U);
}

TEST_CASE(editorBaseVersionMismatchIsRejectedWithoutSideEffects) {
    Editor editor;
    editor.executeBatch(std::vector<EditCommand>{addTrack("One")}, 0);
    editor.executeBatch(std::vector<EditCommand>{addTrack("Two")}, 1);
    editor.undo();
    const Project before = editor.project();

    const std::vector<EditCommand> commands{addTrack("Three")};
    CHECK(throwsCommandError([&] { editor.executeBatch(commands, 0); }));
    CHECK(throwsCommandError([&] { editor.executeBatch(commands, 1); }));
    CHECK(throwsCommandError([&] { editor.executeBatch(commands, 99); }));

    CHECK(editor.version() == 3U);
    CHECK(editor.project() == before);
    CHECK(editor.canUndo());
    CHECK(editor.canRedo());

    const CommandResult result = editor.executeBatch(commands, 3);
    CHECK(editor.version() == 4U);
    CHECK(result.createdIds == std::vector<std::string>{"t3"});
}

TEST_CASE(editorNewTransactionClearsRedoStack) {
    Editor editor;
    editor.executeBatch(std::vector<EditCommand>{addTrack("One")}, 0);
    editor.executeBatch(std::vector<EditCommand>{addTrack("Two")}, 1);
    CHECK(editor.undo());
    CHECK(editor.version() == 3U);
    CHECK(editor.canRedo());

    editor.executeBatch(std::vector<EditCommand>{addTrack("Branch")}, 3);
    CHECK(!editor.canRedo());
    CHECK(editor.version() == 4U);
    CHECK(editor.project().tracks.size() == 2U);
    // nextId stays monotonic, so the new track does not reuse the undone "t2".
    CHECK(editor.project().tracks[0].id == "t1");
    CHECK(editor.project().tracks[1].id == "t3");
    CHECK(!editor.redo());

    // A failed transaction must not clear the redo stack either.
    CHECK(editor.undo());
    CHECK(editor.canRedo());
    const Project before = editor.project();
    CHECK(throwsCommandError([&] {
        editor.executeBatch(std::vector<EditCommand>{TestCommand{TestCommand::Kind::FailAfterEdit, "Fail"}}, 5);
    }));
    CHECK(editor.canRedo());
    CHECK(editor.project() == before);
    CHECK(editor.version() == 5U);
}

TEST_CASE(editorUndoStackCapDropsOldestSnapshots) {
    Editor editor({}, 3);
    CHECK(editor.undoLimit() == 3U);
    for (int i = 0; i < 5; ++i) {
        editor.executeBatch(std::vector<EditCommand>{addTrack("Track " + std::to_string(i + 1))},
                            static_cast<std::uint64_t>(i));
    }
    CHECK(editor.project().tracks.size() == 5U);
    CHECK(editor.version() == 5U);

    for (std::size_t remaining = 4; remaining >= 2; --remaining) {
        CHECK(editor.undo());
        CHECK(editor.project().tracks.size() == remaining);
    }
    CHECK(!editor.canUndo());
    CHECK(editor.version() == 8U);
    // Snapshot before the 3rd transaction is the oldest one kept: "t2" is still present.
    CHECK(editor.project().tracks[1].id == "t2");
    CHECK(editor.project().nextId == 6U);

    CHECK(editor.redo());
    CHECK(editor.project().tracks.size() == 3U);
    CHECK(editor.redo());
    CHECK(editor.project().tracks.size() == 4U);
    CHECK(editor.redo());
    CHECK(editor.project().tracks.size() == 5U);
    CHECK(!editor.canRedo());
    // Redo pushes the state it replaced back onto the undo stack.
    CHECK(editor.canUndo());
    CHECK(editor.undo());
    CHECK(editor.project().tracks.size() == 4U);
}

TEST_CASE(editorDefaultUndoStackCapIsOneHundred) {
    Editor editor;
    CHECK(editor.undoLimit() == 100U);
    for (int i = 0; i < 101; ++i) {
        editor.executeBatch(std::vector<EditCommand>{addTrack("T" + std::to_string(i))},
                            static_cast<std::uint64_t>(i));
    }
    int undoCount = 0;
    while (editor.undo()) {
        ++undoCount;
    }
    CHECK(undoCount == 100);
    CHECK(editor.project().tracks.size() == 1U);
    CHECK(editor.version() == 201U);
}

TEST_CASE(editorUndoDoesNotRewindNextId) {
    Editor editor;
    editor.executeBatch(std::vector<EditCommand>{addTrack("One")}, 0);
    editor.executeBatch(std::vector<EditCommand>{addTrack("Two")}, 1);
    const std::uint64_t nextIdBeforeUndo = editor.project().nextId;
    CHECK(nextIdBeforeUndo == 3U);

    CHECK(editor.undo());
    CHECK(editor.project().tracks.size() == 1U);
    CHECK(editor.project().tracks[0].id == "t1");
    CHECK(editor.project().nextId >= nextIdBeforeUndo);
    CHECK(editor.project().nextId == 3U);

    const CommandResult result = editor.executeBatch(std::vector<EditCommand>{addTrack("Three")}, 3);
    CHECK(result.createdIds == std::vector<std::string>{"t3"});
    CHECK(editor.project().nextId == 4U);
    CHECK(editor.project().tracks[1].id == "t3");

    CHECK(editor.undo());
    CHECK(editor.project().nextId == 4U);
    CHECK(editor.redo());
    CHECK(editor.project().nextId == 4U);
    CHECK(editor.project().tracks[1].id == "t3");
}

TEST_CASE(editorTenThousandNoteSnapshotUndoPerformance) {
    Project project;
    project.tempoMap.push_back(TempoEvent{0, 500000});
    project.timeSignatures.push_back(TimeSignatureEvent{0, 4, 4});
    Track track;
    track.id = allocateId(project, IdKind::Track);
    track.name = "Piano";
    Clip clip;
    clip.id = allocateId(project, IdKind::Clip);
    clip.startTick = 0;
    clip.lengthTicks = 10000 * 120;
    clip.notes.reserve(10000);
    for (int i = 0; i < 10000; ++i) {
        Note note;
        note.id = allocateId(project, IdKind::Note);
        note.pitch = 48 + (i % 36);
        note.velocity = 100;
        note.channel = 0;
        note.startTick = static_cast<Tick>(i) * 120;
        note.durationTicks = 240;
        clip.notes.push_back(std::move(note));
    }
    track.clips.push_back(std::move(clip));
    project.tracks.push_back(std::move(track));

    Editor editor(std::move(project));
    const std::vector<EditCommand> commands{addTrack("Other")};

    const auto transactionStart = std::chrono::steady_clock::now();
    editor.executeBatch(commands, 0);
    const auto transactionEnd = std::chrono::steady_clock::now();

    const auto undoStart = std::chrono::steady_clock::now();
    CHECK(editor.undo());
    const auto undoEnd = std::chrono::steady_clock::now();
    CHECK(editor.project().tracks[0].clips[0].notes.size() == 10000U);

    const auto redoStart = std::chrono::steady_clock::now();
    CHECK(editor.redo());
    const auto redoEnd = std::chrono::steady_clock::now();

    const auto ms = [](auto from, auto to) {
        return std::chrono::duration<double, std::milli>(to - from).count();
    };
    const double transactionMs = ms(transactionStart, transactionEnd);
    const double undoMs = ms(undoStart, undoEnd);
    const double redoMs = ms(redoStart, redoEnd);
    std::cout << "editor snapshot perf (10000 notes): transaction=" << transactionMs
              << "ms undo=" << undoMs << "ms redo=" << redoMs << "ms\n";

    // Target is 100ms per transaction (docs/requirements.md v0.2.0 NFR-5); the bound here is
    // deliberately loose so slow CI machines do not fail, the printed numbers are the real check.
    constexpr double kGenerousLimitMs = 1000.0;
    CHECK(transactionMs < kGenerousLimitMs);
    CHECK(undoMs < kGenerousLimitMs);
    CHECK(redoMs < kGenerousLimitMs);
    CHECK(editor.version() == 3U);
}

TEST_CASE(editorDepthGettersTrackStacks) {
    Editor editor;
    CHECK(editor.undoDepth() == 0U);
    CHECK(editor.redoDepth() == 0U);

    editor.executeBatch(std::vector<EditCommand>{addTrack("One")}, 0);
    CHECK(editor.undoDepth() == 1U);
    CHECK(editor.redoDepth() == 0U);

    CHECK(editor.undo());
    CHECK(editor.undoDepth() == 0U);
    CHECK(editor.redoDepth() == 1U);

    CHECK(editor.redo());
    CHECK(editor.undoDepth() == 1U);
    CHECK(editor.redoDepth() == 0U);

    editor.executeBatch(std::vector<EditCommand>{addTrack("Two")}, 3);
    CHECK(editor.undoDepth() == 2U);
    CHECK(editor.redoDepth() == 0U);
    CHECK(editor.undo());
    CHECK(editor.undoDepth() == 1U);
    CHECK(editor.redoDepth() == 1U);

    // A new successful batch clears the redo stack.
    editor.executeBatch(std::vector<EditCommand>{addTrack("Three")}, 5);
    CHECK(editor.undoDepth() == 2U);
    CHECK(editor.redoDepth() == 0U);

    // Undo stack cap: after more transactions than the limit, undoDepth stays at the limit.
    Editor capped({}, 3);
    for (int i = 0; i < 5; ++i) {
        capped.executeBatch(std::vector<EditCommand>{addTrack("T" + std::to_string(i))},
                            static_cast<std::uint64_t>(i));
    }
    CHECK(capped.undoDepth() == 3U);
    CHECK(capped.redoDepth() == 0U);
    while (capped.undo()) {
    }
    CHECK(capped.undoDepth() == 0U);
    CHECK(capped.redoDepth() == 3U);
}

TEST_CASE(editorSetUndoLimitTrimsOldestSnapshots) {
    Editor editor({}, 3);
    editor.executeBatch(std::vector<EditCommand>{addTrack("One")}, 0);
    editor.executeBatch(std::vector<EditCommand>{addTrack("Two")}, 1);
    editor.executeBatch(std::vector<EditCommand>{addTrack("Three")}, 2);
    const Project beforeLimit = editor.project();
    const std::uint64_t versionBeforeLimit = editor.version();
    CHECK(editor.undoDepth() == 3U);
    CHECK(versionBeforeLimit == 3U);

    editor.setUndoLimit(1);
    CHECK(editor.undoLimit() == 1U);
    CHECK(editor.undoDepth() == 1U);
    CHECK(editor.canUndo());
    CHECK(editor.project() == beforeLimit);
    CHECK(editor.version() == versionBeforeLimit);

    // The surviving snapshot is the most recent one (after "Two"), not the oldest.
    CHECK(editor.undo());
    CHECK(editor.version() == 4U);
    CHECK(editor.project().tracks.size() == 2U);
    CHECK(editor.project().tracks[0].name == "One");
    CHECK(editor.project().tracks[1].name == "Two");
    CHECK(!editor.canUndo());
    CHECK(editor.undoDepth() == 0U);
    CHECK(!editor.undo());
    CHECK(editor.canRedo());
    CHECK(editor.redoDepth() == 1U);

    // redo_ is untouched by setUndoLimit, so redo still works and pushes the replaced
    // state back onto the capped undo stack.
    CHECK(editor.redo());
    CHECK(editor.version() == 5U);
    CHECK(editor.project().tracks.size() == 3U);
    CHECK(editor.project().tracks[2].name == "Three");
    CHECK(!editor.canRedo());
    CHECK(editor.undoDepth() == 1U);
    CHECK(editor.canUndo());

    // Each further transaction keeps applying the new cap and drops the oldest.
    editor.executeBatch(std::vector<EditCommand>{addTrack("Four")}, 5);
    CHECK(editor.version() == 6U);
    CHECK(editor.undoDepth() == 1U);
    editor.executeBatch(std::vector<EditCommand>{addTrack("Five")}, 6);
    CHECK(editor.version() == 7U);
    CHECK(editor.undoDepth() == 1U);
    CHECK(editor.undo());
    CHECK(editor.project().tracks.size() == 4U);
    CHECK(editor.project().tracks[3].name == "Four");
    CHECK(!editor.canUndo());
    CHECK(editor.version() == 8U);
}

TEST_CASE(editorSetUndoLimitZeroClearsUndoStack) {
    Editor editor;
    editor.executeBatch(std::vector<EditCommand>{addTrack("One")}, 0);
    editor.executeBatch(std::vector<EditCommand>{addTrack("Two")}, 1);
    const Project before = editor.project();
    const std::uint64_t versionBefore = editor.version();
    CHECK(editor.undoDepth() == 2U);

    editor.setUndoLimit(0);
    CHECK(editor.undoLimit() == 0U);
    CHECK(editor.undoDepth() == 0U);
    CHECK(!editor.canUndo());
    CHECK(!editor.undo());
    CHECK(editor.project() == before);
    CHECK(editor.version() == versionBefore);

    // New transactions still succeed but keep no undo history under a zero cap.
    const CommandResult result =
        editor.executeBatch(std::vector<EditCommand>{addTrack("Three")}, versionBefore);
    CHECK(result.createdIds == std::vector<std::string>{"t3"});
    CHECK(editor.version() == versionBefore + 1U);
    CHECK(editor.project().tracks.size() == 3U);
    CHECK(editor.undoDepth() == 0U);
    CHECK(!editor.canUndo());
    CHECK(!editor.undo());
    CHECK(editor.project().tracks.size() == 3U);
}

TEST_CASE(editorSetUndoLimitZeroPreservesRedoStack) {
    Editor editor;
    editor.executeBatch(std::vector<EditCommand>{addTrack("One")}, 0);
    editor.executeBatch(std::vector<EditCommand>{addTrack("Two")}, 1);
    CHECK(editor.undo());
    const Project before = editor.project();
    const std::uint64_t versionBefore = editor.version();
    CHECK(editor.undoDepth() == 1U);
    CHECK(editor.redoDepth() == 1U);

    editor.setUndoLimit(0);
    CHECK(editor.undoDepth() == 0U);
    CHECK(editor.redoDepth() == 1U);
    CHECK(!editor.canUndo());
    CHECK(editor.canRedo());
    CHECK(editor.project() == before);
    CHECK(editor.version() == versionBefore);
    CHECK(!editor.undo());

    CHECK(editor.redo());
    CHECK(editor.version() == versionBefore + 1U);
    CHECK(editor.project().tracks.size() == 2U);
    CHECK(editor.project().tracks[1].name == "Two");
    CHECK(editor.redoDepth() == 0U);
    // redo pushes the replaced state into the undo stack, which keeps nothing at limit 0.
    CHECK(editor.undoDepth() == 0U);
    CHECK(!editor.canUndo());
    CHECK(!editor.undo());
    CHECK(editor.project().tracks.size() == 2U);
}

TEST_CASE(editorSetUndoLimitRaisesCapForFutureTransactions) {
    Editor editor;
    for (int i = 0; i < 5; ++i) {
        editor.executeBatch(std::vector<EditCommand>{addTrack("T" + std::to_string(i))},
                            static_cast<std::uint64_t>(i));
    }
    const Project before = editor.project();
    CHECK(editor.version() == 5U);
    CHECK(editor.undoDepth() == 5U);

    editor.setUndoLimit(10);
    CHECK(editor.undoLimit() == 10U);
    CHECK(editor.undoDepth() == 5U);
    CHECK(editor.canUndo());
    CHECK(editor.project() == before);
    CHECK(editor.version() == 5U);

    for (int i = 5; i < 10; ++i) {
        editor.executeBatch(std::vector<EditCommand>{addTrack("T" + std::to_string(i))},
                            static_cast<std::uint64_t>(i));
    }
    CHECK(editor.undoDepth() == 10U);
    CHECK(editor.project().tracks.size() == 10U);

    // The 11th transaction drops the oldest snapshot (the empty state before "T0").
    editor.executeBatch(std::vector<EditCommand>{addTrack("T10")}, 10);
    CHECK(editor.undoDepth() == 10U);
    CHECK(editor.project().tracks.size() == 11U);

    for (int i = 0; i < 10; ++i) {
        CHECK(editor.undo());
    }
    CHECK(!editor.canUndo());
    CHECK(editor.undoDepth() == 0U);
    CHECK(editor.project().tracks.size() == 1U);
    CHECK(editor.project().tracks[0].name == "T0");
    CHECK(editor.version() == 21U);
}

TEST_CASE(editorZeroLimitConstructorRecoversHistoryAfterSetUndoLimit) {
    Editor editor({}, 0);
    CHECK(editor.undoLimit() == 0U);
    editor.executeBatch(std::vector<EditCommand>{addTrack("One")}, 0);
    CHECK(editor.version() == 1U);
    CHECK(editor.project().tracks.size() == 1U);
    CHECK(editor.undoDepth() == 0U);
    CHECK(!editor.canUndo());
    CHECK(!editor.undo());
    CHECK(editor.project().tracks.size() == 1U);
    CHECK(editor.version() == 1U);

    editor.setUndoLimit(5);
    CHECK(editor.undoLimit() == 5U);
    CHECK(editor.undoDepth() == 0U);
    CHECK(!editor.canUndo());

    // History pushes now follow the new limit.
    editor.executeBatch(std::vector<EditCommand>{addTrack("Two")}, 1);
    CHECK(editor.version() == 2U);
    CHECK(editor.undoDepth() == 1U);
    CHECK(editor.canUndo());
    CHECK(editor.undo());
    CHECK(editor.version() == 3U);
    CHECK(editor.project().tracks.size() == 1U);
    CHECK(editor.project().tracks[0].name == "One");
    CHECK(editor.undoDepth() == 0U);
    CHECK(!editor.canUndo());
    CHECK(editor.canRedo());
}

namespace {

// Clears any active allocation-failure injection when leaving scope, so a failing CHECK
// (which throws) cannot leak an enabled hook into later test cases.
struct AllocationFailureGuard {
    AllocationFailureGuard() noexcept { clearAllocationFailure(); }
    ~AllocationFailureGuard() { clearAllocationFailure(); }
    AllocationFailureGuard(const AllocationFailureGuard&) = delete;
    AllocationFailureGuard& operator=(const AllocationFailureGuard&) = delete;
};

// One track with one clip holding one note; the ids are t1, c2, n3 and nextId is 4.
Project historyTestProject() {
    Project project;
    project.tempoMap = {TempoEvent{0, 500000}};
    project.timeSignatures = {TimeSignatureEvent{0, 4, 4}};
    Track track;
    track.id = allocateId(project, IdKind::Track);
    track.name = "Track";
    Clip clip;
    clip.id = allocateId(project, IdKind::Clip);
    clip.startTick = 0;
    clip.lengthTicks = 1920;
    Note note;
    note.id = allocateId(project, IdKind::Note);
    note.pitch = 60;
    note.velocity = 100;
    note.channel = 0;
    note.startTick = 0;
    note.durationTicks = 480;
    clip.notes.push_back(std::move(note));
    track.clips.push_back(std::move(clip));
    project.tracks.push_back(std::move(track));
    return project;
}

enum class HistoryOp { ExecuteRename, ExecuteAddTrack, Undo, Redo };

// Runs `renames` rename transactions; for Redo a normal undo follows so the redo stack is
// non-empty. Injection is off while this runs.
void setUpHistory(Editor& editor, HistoryOp op, std::size_t renames) {
    for (std::size_t i = 0; i < renames; ++i) {
        editor.executeBatch(
            std::vector<EditCommand>{SetTrackNameCommand{"t1", "Renamed " + std::to_string(i)}},
            editor.version());
    }
    if (op == HistoryOp::Redo) {
        CHECK(editor.undo());
    }
}

struct HistoryState {
    Project project;
    std::uint64_t version = 0;
    std::size_t undoDepth = 0;
    std::size_t redoDepth = 0;
};

HistoryState snapshot(const Editor& editor) {
    return HistoryState{editor.project(), editor.version(), editor.undoDepth(), editor.redoDepth()};
}

}  // namespace

TEST_CASE(editorHistoryAllocationFailureLeavesStateUnchanged) {
    AllocationFailureGuard outerGuard;
    const std::vector<EditCommand> renameCommands{SetTrackNameCommand{"t1", "RenamedFinal"}};
    const std::vector<EditCommand> addTrackCommands{AddTrackCommand{"Added"}};
    const std::vector<EditCommand> followUpRename{SetTrackNameCommand{"t1", "After"}};
    const std::vector<EditCommand> followUpAddTrack{AddTrackCommand{"AfterTrack"}};

    std::size_t totalFailures = 0;
    std::size_t treatedSignatures = 0;
    for (const HistoryOp op : {HistoryOp::ExecuteRename, HistoryOp::ExecuteAddTrack, HistoryOp::Undo,
                               HistoryOp::Redo}) {
        const std::size_t firstRenames = (op == HistoryOp::Undo || op == HistoryOp::Redo) ? 1 : 0;
        for (std::size_t renames = firstRenames; renames <= 6; ++renames) {
            bool sawFailure = false;
            bool followUpChecked = false;
            for (std::size_t allowed = 0;; ++allowed) {
                Editor editor(historyTestProject());
                setUpHistory(editor, op, renames);
                const HistoryState before = snapshot(editor);

                bool threwBadAlloc = false;
                bool threwOther = false;
                {
                    AllocationFailureGuard guard;
                    failAllocationsAfter(allowed);
                    // Nothing between failAllocationsAfter and the try may allocate.
                    try {
                        switch (op) {
                            case HistoryOp::ExecuteRename:
                                editor.executeBatch(renameCommands, editor.version());
                                break;
                            case HistoryOp::ExecuteAddTrack:
                                editor.executeBatch(addTrackCommands, editor.version());
                                break;
                            case HistoryOp::Undo:
                                (void)editor.undo();
                                break;
                            case HistoryOp::Redo:
                                (void)editor.redo();
                                break;
                        }
                    } catch (const std::bad_alloc&) {
                        // Only scalars and clearAllocationFailure() here: no allocation.
                        clearAllocationFailure();
                        threwBadAlloc = true;
                    } catch (...) {
                        clearAllocationFailure();
                        threwOther = true;
                    }
                }
                CHECK(!threwOther);
                if (threwBadAlloc) {
                    ++totalFailures;
                    sawFailure = true;
                    CHECK(editor.project() == before.project);
                    CHECK(editor.version() == before.version);
                    CHECK(editor.undoDepth() == before.undoDepth);
                    CHECK(editor.redoDepth() == before.redoDepth);

                    if (!followUpChecked) {
                        // After the injected failures, normal edits and undo/redo keep
                        // working and match a control editor that was never injected.
                        Editor control(historyTestProject());
                        setUpHistory(control, op, renames);
                        auto step = [&](auto&& action) {
                            action(editor);
                            action(control);
                            CHECK(editor.project() == control.project());
                            CHECK(editor.version() == control.version());
                            CHECK(editor.undoDepth() == control.undoDepth());
                            CHECK(editor.redoDepth() == control.redoDepth());
                        };
                        step([&](Editor& e) { e.executeBatch(followUpRename, e.version()); });
                        step([](Editor& e) { CHECK(e.undo()); });
                        step([](Editor& e) { CHECK(e.redo()); });
                        step([&](Editor& e) { e.executeBatch(followUpAddTrack, e.version()); });
                        step([](Editor& e) { CHECK(e.undo()); });
                        step([](Editor& e) { CHECK(e.redo()); });
                        step([](Editor& e) { e.undo(); });
                        step([](Editor& e) { e.undo(); });
                        step([](Editor& e) { e.redo(); });
                        followUpChecked = true;
                    }
                    continue;
                }
                // Success: `allowed` covered every allocation and the operation committed.
                CHECK(editor.project() != before.project);
                ++treatedSignatures;
                break;
            }
            CHECK(sawFailure);
        }
    }
    CHECK(totalFailures > 0);
    CHECK(treatedSignatures > 0);
}

TEST_CASE(editorZeroUndoLimitExecuteBatchClearsRedo) {
    Editor editor(historyTestProject(), 5);
    editor.executeBatch(std::vector<EditCommand>{SetTrackNameCommand{"t1", "First"}}, 0);
    editor.executeBatch(std::vector<EditCommand>{SetTrackNameCommand{"t1", "Second"}}, 1);
    CHECK(editor.undo());
    CHECK(editor.undoDepth() == 1U);
    CHECK(editor.redoDepth() == 1U);
    editor.setUndoLimit(0);
    CHECK(editor.undoDepth() == 0U);
    CHECK(editor.redoDepth() == 1U);

    const Project before = editor.project();
    const std::vector<EditCommand> commands{SetTrackNameCommand{"t1", "Third"}};
    editor.executeBatch(commands, editor.version());
    // A successful transaction clears the redo stack even with undo history disabled.
    CHECK(editor.redoDepth() == 0U);
    CHECK(!editor.canRedo());
    CHECK(!editor.redo());
    CHECK(editor.undoDepth() == 0U);
    CHECK(!editor.canUndo());
    CHECK(!editor.undo());
    CHECK(editor.version() == 4U);
    CHECK(editor.project() != before);
    CHECK(editor.project().tracks[0].name == "Third");
}

TEST_CASE(editorZeroUndoLimitConstructorExecuteBatchClearsRedo) {
    Editor editor(historyTestProject(), 0);
    editor.executeBatch(std::vector<EditCommand>{SetTrackNameCommand{"t1", "First"}}, 0);
    CHECK(editor.redoDepth() == 0U);
    CHECK(editor.undoDepth() == 0U);
    CHECK(editor.version() == 1U);
    CHECK(editor.project().tracks[0].name == "First");
    CHECK(!editor.redo());
    CHECK(!editor.undo());
    CHECK(editor.project().tracks[0].name == "First");
}
