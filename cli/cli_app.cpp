#include "cli_app.hpp"

#include "daw/io/midi_importer.hpp"
#include "daw/io/project_json.hpp"
#include "daw/io/smf_reader.hpp"

#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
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
        << "  daw_cli json2midi <in.json> <out.mid>\n";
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
    const daw::io::LoadResult loaded = daw::io::ProjectJson::loadFile(inPath);
    if (loaded.migratedFromV1) {
        std::cerr << "note: migrated project from version 1 to version 2\n";
    }
    daw::io::ExportReport report;
    const std::vector<std::uint8_t> bytes = daw::io::exportSmf(loaded.project, report);
    writeBytesAtomically(outPath, bytes);

    std::cout << "tracks=" << report.tracks
              << " notes=" << report.notes
              << " controlEvents=" << report.controlEvents << '\n';
    std::cout << "saved: " << pathToUtf8(outPath) << '\n';
    return 0;
}

}  // namespace

int run(int argc, char** argv) {
    std::vector<std::string> args;
    args.reserve(static_cast<std::size_t>(argc));
    for (int i = 0; i < argc; ++i) args.emplace_back(argv[i]);

    if (args.size() != 4) {
        printUsage(std::cerr);
        return 2;
    }

    const std::filesystem::path inPath = pathFromUtf8(args[2]);
    const std::filesystem::path outPath = pathFromUtf8(args[3]);

    const std::string& command = args[1];
    try {
        if (command == "midi2json") {
            return midiToJson(inPath, outPath);
        }
        if (command == "json2midi") {
            return jsonToMidi(inPath, outPath);
        }
        std::cerr << "unknown command: " << command << '\n';
        printUsage(std::cerr);
        return 2;
    } catch (const std::exception& error) {
        std::cerr << "error: " << error.what() << '\n';
        return 1;
    }
}

}  // namespace daw::cli
