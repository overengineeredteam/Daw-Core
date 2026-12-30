#pragma once

#include "daw/core/editor.hpp"
#include "daw/platform/audio_device.hpp"

#include <filesystem>
#include <functional>
#include <istream>
#include <memory>
#include <ostream>

namespace daw::cli {

// Creates the audio device a session's `play` command will drive. `daw::cli::run`
// passes createDefaultAudioDevice; tests pass a factory returning a FakeDevice
// (docs/data-models.md 11.5).
using AudioDeviceFactory = std::function<std::unique_ptr<daw::platform::AudioDevice>()>;

// Runs the line protocol of `daw_cli session` on the given streams (docs/data-models.md
// 11.5): one command per line, no prompt, errors on err as `error: <message>`.
// Returns the session exit code (0 at EOF/quit/exit).
int runSession(daw::core::Editor& editor, std::istream& in, std::ostream& out,
               std::ostream& err, AudioDeviceFactory deviceFactory);

// Runs `daw_cli play <project.json> [--seconds N]` after argument parsing (docs/data-models.md
// 16.6): loads the project and its audio sources, drives the device from deviceFactory,
// waits for playback to finish or for the device thread to exit (running() false), and
// prints the device/playback summary lines to std::cout. Exceptions are reported to
// std::cerr as `error: <message>` and return 1, as does a null device. Returns 0 when
// playback ends (finished, --seconds elapsed, Ctrl+C, or device exit).
int runPlay(const std::filesystem::path& projectPath, bool hasSeconds, double seconds,
            AudioDeviceFactory deviceFactory);

// Runs the CLI with the given arguments (argv[0] is the program name).
// Returns the process exit code: 0 on success, non-zero on error.
int run(int argc, char** argv);

}  // namespace daw::cli
