#pragma once

#include "daw/core/document.hpp"
#include "daw/io/smf_reader.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace daw::io {

struct ImportReport {
    int sourceFormat = 0;
    int sourcePpq = 0;
    int projectPpq = 0;
    int smfTracks = 0;
    int dawTracks = 0;
    int notes = 0;
    int controlEvents = 0;
    int skippedTracks = 0;
    int unmatchedNoteOffs = 0;
    int unmatchedNoteOns = 0;
    int sysexEvents = 0;
    int unknownMetaEvents = 0;
    std::vector<std::string> warnings;
};

struct ImportResult {
    core::Project project;
    ImportReport report;
};

struct ExportReport {
    int tracks = 0;
    int notes = 0;
    int controlEvents = 0;
    int skippedAudioClips = 0;
};

ImportResult importSmf(const SmfFile& smf);

// Serializes to SMF format 1 bytes.
std::vector<std::uint8_t> exportSmf(const core::Project& project, ExportReport& report);

}  // namespace daw::io
