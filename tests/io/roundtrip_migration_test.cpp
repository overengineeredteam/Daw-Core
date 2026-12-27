#include "test_framework.hpp"

#include "daw/io/midi_importer.hpp"
#include "daw/io/project_json.hpp"
#include "daw/io/smf_reader.hpp"

#include <cstdint>
#include <string>
#include <vector>

using namespace daw::core;
using namespace daw::io;
using namespace daw::test;

// "鸟之诗.mid 往返：v1 JSON 迁移后导出再导入，两次 v2 JSON 文本一致" with a multi-track
// v1 document (the CLI test covers the single-track shape).
TEST_CASE(roundTripV1MigrationExportReimportKeepsV2TextMultiTrack) {
    const std::string v1 = R"({
        "format": "daw.project",
        "version": 1,
        "ppq": 960,
        "tempoMap": [{"tick": 0, "microsecondsPerQuarter": 500000}],
        "timeSignatures": [{"tick": 0, "numerator": 4, "denominator": 4}],
        "tracks": [
            {"name": "Piano", "notes": [
                {"pitch": 60, "velocity": 100, "channel": 0, "startTick": 480, "durationTicks": 480},
                {"pitch": 64, "velocity": 90, "channel": 0, "startTick": 0, "durationTicks": 240}
            ], "controlEvents": []},
            {"name": "Bass", "notes": [
                {"pitch": 36, "velocity": 100, "channel": 1, "startTick": 960, "durationTicks": 960}
            ], "controlEvents": [
                {"tick": 0, "type": "control_change", "channel": 1, "number": 7, "value": 100}
            ]}
        ]
    })";
    const LoadResult loaded = ProjectJson::read(v1);
    CHECK(loaded.sourceVersion == 1);
    // Migration assigns IDs track by track: t1 c2 n3 n4 t5 c6 n7 e8.
    CHECK(loaded.project.nextId == 9U);
    const std::string firstV2 = ProjectJson::serialize(loaded.project);

    ExportReport report;
    const std::vector<std::uint8_t> midi = exportSmf(loaded.project, report);
    const ImportResult imported = importSmf(SmfReader::parse(midi));
    const std::string secondV2 = ProjectJson::serialize(imported.project);
    CHECK(secondV2 == firstV2);
}
