#include "cli_app.hpp"

#include "daw/core/editor.hpp"
#include "daw/core/query.hpp"
#include "daw/engine/render_snapshot.hpp"
#include "daw/engine/renderer.hpp"
#include "daw/io/command_json.hpp"
#include "daw/io/midi_importer.hpp"
#include "daw/io/project_json.hpp"
#include "daw/io/query_json.hpp"
#include "daw/io/smf_reader.hpp"
#include "daw/io/wav_writer.hpp"

#include <exception>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>


namespace daw::cli {
namespace {

std::string pathToUtf8(const std::filesystem::path& path) {
    const std::u8string utf8 = path.u8string();
    return std::string(reinterpret_cast<const char*>(utf8.data()), utf8.size());
}

std::filesystem::path pathFromUtf8(std::string_view text) {
    const auto* begin = reinterpret_cast<const char8_t*>(text.data());
    return std::filesystem::path(std::u8string(begin, begin + text.size()));
}

void printUsage(std::ostream& out) {
    out << "usage:\n"
        << "  daw_cli midi2json <in.mid> <out.json>\n"
        << "  daw_cli json2midi <in.json> <out.mid>\n"
        << "  daw_cli edit <project.json> <commands.json> <output.json>\n"
        << "  daw_cli show <project.json>\n"
        << "  daw_cli notes <project.json> <clipId>\n"
        << "  daw_cli controls <project.json> <clipId>\n"
        << "  daw_cli render <project.json> <out.wav>\n";
}

// Every command that reads a project goes through loadProject so the v1 migration notice
// (docs/decisions/0001-model-v2-decisions.md decision 5) is printed consistently.
daw::core::Project loadProject(const std::filesystem::path& path) {
    daw::io::LoadResult loaded = daw::io::ProjectJson::loadFile(path);
    if (loaded.migratedFromV1) {
        std::cerr << "note: migrated project from version 1 to version 2\n";
    }
    return std::move(loaded.project);
}

// Paths are constructed from UTF-8 so non-ASCII names survive on any code page.
int midiToJson(const std::filesystem::path& inPath, const std::filesystem::path& outPath) {
    const daw::io::SmfFile smfFile = daw::io::SmfReader::readFile(inPath);
    const daw::io::ImportResult imported = daw::io::importSmf(smfFile);
    daw::io::ProjectJson::save(imported.project, outPath);

    std::cout << "tracks=" << imported.report.dawTracks
              << " notes=" << imported.report.notes
              << " controlEvents=" << imported.report.controlEvents << '\n';
    for (const auto& warning : imported.report.warnings) {
        std::cerr << "warning: " << warning << '\n';
    }
    std::cout << "saved: " << pathToUtf8(outPath) << '\n';
    return 0;
}

void writeBytesAtomically(const std::filesystem::path& path, const std::vector<std::uint8_t>& bytes) {
    std::filesystem::path tempPath = path;
    tempPath += ".tmp";
    {
        std::ofstream output(tempPath, std::ios::binary | std::ios::trunc);
        if (!output) throw std::runtime_error("cannot open output file: " + pathToUtf8(tempPath));
        output.write(
            reinterpret_cast<const char*>(bytes.data()),
            static_cast<std::streamsize>(bytes.size()));
        output.flush();
        if (!output) {
            output.close();
            std::error_code ignored;
            std::filesystem::remove(tempPath, ignored);
            throw std::runtime_error("failed to write output file: " + pathToUtf8(tempPath));
        }
    }
    std::error_code error;
    std::filesystem::rename(tempPath, path, error);
    if (error) {
        std::error_code removeError;
        std::filesystem::remove(path, removeError);
        error.clear();
        std::filesystem::rename(tempPath, path, error);
        if (error) {
            std::error_code ignored;
            std::filesystem::remove(tempPath, ignored);
            throw std::runtime_error("failed to replace output file: " + pathToUtf8(path));
        }
    }
}

int jsonToMidi(const std::filesystem::path& inPath, const std::filesystem::path& outPath) {
    const daw::core::Project project = loadProject(inPath);
    daw::io::ExportReport report;
    const std::vector<std::uint8_t> bytes = daw::io::exportSmf(project, report);
    writeBytesAtomically(outPath, bytes);

    std::cout << "tracks=" << report.tracks
              << " notes=" << report.notes
              << " controlEvents=" << report.controlEvents << '\n';
    std::cout << "saved: " << pathToUtf8(outPath) << '\n';
    return 0;
}

// The project JSON format has no version field, so one `edit` invocation is one editing
// session starting at Editor version 0: the command file's top-level baseVersion must be
// 0 unless a future format persists the version.
int editProject(const std::filesystem::path& inPath, const std::filesystem::path& commandsPath,
                const std::filesystem::path& outPath) {
    daw::core::Editor editor(loadProject(inPath));
    const daw::io::CommandBatch batch = daw::io::CommandJson::loadFile(commandsPath);
    const daw::core::CommandResult result =
        editor.executeBatch(batch.commands, batch.baseVersion);
    daw::io::ProjectJson::save(editor.project(), outPath);

    const daw::core::ProjectSummary summary = daw::core::summarizeProject(editor.project());
    std::cout << "tracks=" << summary.tracks
              << " notes=" << summary.notes
              << " controlEvents=" << summary.controlEvents
              << " created=";
    for (std::size_t i = 0; i < result.createdIds.size(); ++i) {
        if (i > 0) std::cout << ',';
        std::cout << result.createdIds[i];
    }
    std::cout << '\n';
    return 0;
}

int showProject(const std::filesystem::path& inPath) {
    const daw::core::Project project = loadProject(inPath);
    std::cout << daw::io::QueryJson::showLine(daw::core::summarizeProject(project)) << '\n';
    return 0;
}

// Unknown clipId is an explicit error (exit code non-zero), matching the query API's
// std::nullopt result (core/include/daw/core/query.hpp).
int printNotes(const std::filesystem::path& inPath, const std::string& clipId) {
    const daw::core::Project project = loadProject(inPath);
    const auto notes = daw::core::notesOfClip(project, clipId);
    if (!notes) throw std::runtime_error("clip '" + clipId + "' does not exist");
    std::cout << daw::io::QueryJson::notes(*notes) << '\n';
    return 0;
}

int printControls(const std::filesystem::path& inPath, const std::string& clipId) {
    const daw::core::Project project = loadProject(inPath);
    const auto events = daw::core::controlEventsOfClip(project, clipId);
    if (!events) throw std::runtime_error("clip '" + clipId + "' does not exist");
    std::cout << daw::io::QueryJson::controlEvents(*events) << '\n';
    return 0;
}

// The engine only sees a RenderSnapshot, so rendering a project is a straight pipeline:
// project -> snapshot -> offline render -> WAV writer (docs/decisions/0002 decision 4).
int renderProject(const std::filesystem::path& inPath, const std::filesystem::path& outPath) {
    const daw::core::Project project = loadProject(inPath);
    const daw::engine::RenderSnapshot snapshot = daw::engine::buildRenderSnapshot(project);
    const daw::engine::OfflineRenderResult result =
        daw::engine::renderOffline(snapshot, {48000, 512});
    daw::io::WavWriter::save(
        outPath, result.interleaved.data(), result.frameCount,
        daw::io::WavFormat{result.sampleRate, result.channels, 16});

    std::ostringstream duration;
    duration << std::fixed << std::setprecision(3)
             << static_cast<double>(result.frameCount) / static_cast<double>(result.sampleRate);
    std::cout << "rendered: sampleRate=" << result.sampleRate
              << " channels=" << result.channels
              << " frames=" << result.frameCount
              << " duration=" << duration.str() << "s\n";
    return 0;
}

}  // namespace

int run(int argc, char** argv) {
    std::vector<std::string> args;
    args.reserve(static_cast<std::size_t>(argc));
    for (int i = 0; i < argc; ++i) args.emplace_back(argv[i]);

    if (args.size() < 2) {
        printUsage(std::cerr);
        return 2;
    }
    const std::string& command = args[1];
    std::size_t expectedArgs = 4;
    if (command == "edit") {
        expectedArgs = 5;
    } else if (command == "show") {
        expectedArgs = 3;
    }
    const bool known = command == "midi2json" || command == "json2midi" || command == "edit" ||
                       command == "show" || command == "notes" || command == "controls" ||
                       command == "render";
    if (!known) {
        std::cerr << "unknown command: " << command << '\n';
        printUsage(std::cerr);
        return 2;
    }
    if (args.size() != expectedArgs) {
        printUsage(std::cerr);
        return 2;
    }

    try {
        if (command == "midi2json") {
            return midiToJson(pathFromUtf8(args[2]), pathFromUtf8(args[3]));
        }
        if (command == "json2midi") {
            return jsonToMidi(pathFromUtf8(args[2]), pathFromUtf8(args[3]));
        }
        if (command == "edit") {
            return editProject(pathFromUtf8(args[2]), pathFromUtf8(args[3]), pathFromUtf8(args[4]));
        }
        if (command == "show") {
            return showProject(pathFromUtf8(args[2]));
        }
        if (command == "notes") {
            return printNotes(pathFromUtf8(args[2]), args[3]);
        }
        if (command == "render") {
            return renderProject(pathFromUtf8(args[2]), pathFromUtf8(args[3]));
        }
        return printControls(pathFromUtf8(args[2]), args[3]);
    } catch (const std::exception& error) {
        std::cerr << "error: " << error.what() << '\n';
        return 1;
    }
}

}  // namespace daw::cli
