#include "test_framework.hpp"

#include "daw/core/document.hpp"

#include <string>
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

bool hasIssue(const Project& project, const std::string& expected) {
    for (const auto& issue : validateProject(project)) {
        if (issue == expected) return true;
    }
    return false;
}

}  // namespace

TEST_CASE(markerDefaultsMatchModel) {
    const Marker marker;
    CHECK(marker.id.empty());
    CHECK(marker.tick == 0);
    CHECK(marker.name.empty());

    const Marker intro{"m5", 960, "Verse"};
    CHECK(intro == (Marker{"m5", 960, "Verse"}));
    CHECK(!(intro == Marker{"m5", 961, "Verse"}));
    CHECK(!(intro == Marker{"m5", 960, "Chorus"}));
    CHECK(!(intro == Marker{"m6", 960, "Verse"}));

    const Project project;
    CHECK(project.markers.empty());
}

TEST_CASE(markerIdKindUsesMPrefix) {
    CHECK(parseId("m5", IdKind::Marker) == (ParsedId{IdKind::Marker, 5}));
    CHECK(formatId(IdKind::Marker, 5) == "m5");
    CHECK(!parseId("m5", IdKind::Note).has_value());
    CHECK(!parseId("n5", IdKind::Marker).has_value());
    CHECK(!parseId("m0", IdKind::Marker).has_value());
    CHECK(!parseId("m05", IdKind::Marker).has_value());
    CHECK(!parseId("m", IdKind::Marker).has_value());
    CHECK(!parseId("m5x", IdKind::Marker).has_value());

    Project project;
    CHECK(allocateId(project, IdKind::Marker) == "m1");
    CHECK(project.nextId == 2U);
}

TEST_CASE(markerLessOrdersByTickThenIdString) {
    const Marker early{"m9", 0, "A"};
    const Marker later{"m1", 960, "B"};
    CHECK(markerLess(early, later));
    CHECK(!markerLess(later, early));
    CHECK(!markerLess(early, early));

    // "m10" sorts before "m9": lexicographic string order at the same tick.
    const Marker m9{"m9", 960, "Nine"};
    const Marker m10{"m10", 960, "Ten"};
    CHECK(markerLess(m10, m9));
    CHECK(!markerLess(m9, m10));
}

TEST_CASE(sortMarkersUsesCanonicalOrder) {
    std::vector<Marker> markers = {
        Marker{"m6", 960, "Verse"},
        Marker{"m9", 960, "B"},
        Marker{"m10", 960, "A"},
        Marker{"m5", 0, "Intro"},
    };
    sortMarkers(markers);
    CHECK((markers[0] == Marker{"m5", 0, "Intro"}));
    CHECK((markers[1] == Marker{"m10", 960, "A"}));
    CHECK((markers[2] == Marker{"m6", 960, "Verse"}));
    CHECK((markers[3] == Marker{"m9", 960, "B"}));
}

TEST_CASE(sortProjectSortsMarkers) {
    Project project;
    project.markers = {
        Marker{"m3", 480, "B"},
        Marker{"m1", 480, "A"},
        Marker{"m2", 0, "Intro"},
    };
    sortProject(project);
    CHECK(project.markers[0].id == "m2");
    CHECK(project.markers[1].id == "m1");
    CHECK(project.markers[2].id == "m3");
}

TEST_CASE(markerValidationAcceptsValidMarkers) {
    Project project = emptyProject();
    CHECK(validateProject(project).empty());

    project.markers = {
        Marker{"m1", 0, "Intro"},
        Marker{"m2", 0, "Also at zero"},
        Marker{"m3", kMaxTick, "End"},
    };
    project.nextId = 4;
    CHECK(validateProject(project).empty());
}

TEST_CASE(markerValidationRejectsBadId) {
    {
        Project project = emptyProject();
        project.markers = {Marker{"", 0, "Intro"}};
        project.nextId = 2;
        CHECK(hasIssue(project, "ID must not be empty at /markers/0/id"));
    }
    {
        Project project = emptyProject();
        project.markers = {Marker{"n5", 0, "Intro"}};
        project.nextId = 6;
        CHECK(hasIssue(project, "invalid ID 'n5' at /markers/0/id"));
    }
}

TEST_CASE(markerValidationRejectsDuplicateSequences) {
    {
        Project project = emptyProject();
        project.markers = {Marker{"m5", 0, "A"}, Marker{"m5", 0, "B"}};
        project.nextId = 6;
        CHECK(hasIssue(project, "duplicate ID sequence in 'm5' at /markers/1/id"));
    }
    {
        // Markers are visited before tracks, so a marker/track clash is reported on the track.
        Project project = emptyProject();
        project.markers = {Marker{"m5", 0, "A"}};
        Track track;
        track.id = "t5";
        track.name = "T";
        project.tracks.push_back(track);
        project.nextId = 6;
        CHECK(hasIssue(project, "duplicate ID sequence in 't5' at /tracks/0/id"));
    }
    {
        Project project = emptyProject();
        project.markers = {Marker{"m3", 0, "A"}};
        Track track;
        track.id = "t1";
        track.name = "T";
        Clip clip;
        clip.id = "c2";
        clip.notes = {Note{"n3", 60, 100, 0, 0, 10}};
        track.clips.push_back(clip);
        project.tracks.push_back(track);
        project.nextId = 4;
        CHECK(hasIssue(project, "duplicate ID sequence in 'n3' at /tracks/0/clips/0/notes/0/id"));
    }
}

TEST_CASE(markerValidationCountsMarkerSequencesInNextId) {
    {
        Project project = emptyProject();
        project.markers = {Marker{"m5", 0, "A"}};
        project.nextId = 5;
        CHECK(hasIssue(project, "nextId must be greater than the largest assigned ID sequence (5) at /nextId"));
    }
    {
        Project project = emptyProject();
        project.markers = {Marker{"m4294967295", 0, "A"}};
        project.nextId = kMaxIdSequence;
        CHECK(hasIssue(project,
                       "nextId must be greater than the largest assigned ID sequence (4294967295) at /nextId"));
    }
    {
        Project project = emptyProject();
        project.markers = {Marker{"m1", 0, "A"}};
        project.nextId = kMaxIdSequence + 1;
        CHECK(hasIssue(project, "nextId must not exceed the maximum ID sequence (4294967295) at /nextId"));
    }
}

TEST_CASE(markerValidationRejectsOutOfRangeTick) {
    {
        Project project = emptyProject();
        project.markers = {Marker{"m1", -1, "A"}};
        project.nextId = 2;
        CHECK(hasIssue(project, "marker tick out of range at /markers/0/tick"));
    }
    {
        Project project = emptyProject();
        project.markers = {Marker{"m1", kMaxTick + 1, "A"}};
        project.nextId = 2;
        CHECK(hasIssue(project, "marker tick out of range at /markers/0/tick"));
    }
}

TEST_CASE(markerValidationRejectsEmptyName) {
    Project project = emptyProject();
    project.markers = {Marker{"m1", 0, ""}};
    project.nextId = 2;
    CHECK(hasIssue(project, "marker name must not be empty at /markers/0/name"));
}

TEST_CASE(markerValidationRejectsUnsortedMarkers) {
    {
        Project project = emptyProject();
        project.markers = {Marker{"m1", 960, "B"}, Marker{"m2", 0, "A"}};
        project.nextId = 3;
        CHECK(hasIssue(project, "markers must be sorted by tick then id at /markers/1"));
    }
    {
        Project project = emptyProject();
        project.markers = {Marker{"m9", 0, "Nine"}, Marker{"m10", 0, "Ten"}};
        project.nextId = 11;
        // "m10" sorts before "m9" at the same tick.
        CHECK(hasIssue(project, "markers must be sorted by tick then id at /markers/1"));
        project.markers = {Marker{"m10", 0, "Ten"}, Marker{"m9", 0, "Nine"}};
        CHECK(validateProject(project).empty());
    }
}
