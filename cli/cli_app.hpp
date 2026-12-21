#pragma once

namespace daw::cli {

// Runs the CLI with the given arguments (argv[0] is the program name).
// Returns the process exit code: 0 on success, non-zero on error.
int run(int argc, char** argv);

}  // namespace daw::cli
