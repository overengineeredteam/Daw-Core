# Third-party dependencies

## nlohmann/json 3.11.2

- Directory: `third_party/nlohmann/`
- Version: 3.11.2
- License: MIT; see `third_party/nlohmann/LICENSE.MIT`
- Source: local MinGW/Conda include directory (`nlohmann/json.hpp`, multi-header distribution)
- Used by: `daw_io` only, as a private dependency for project JSON serialization.
- Upgrade policy: replace the whole `nlohmann/` directory, update this file, and keep the license file.
