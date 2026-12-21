#include "daw/io/smf_reader.hpp"

namespace daw::io {

SmfFile SmfReader::parse(std::span<const std::uint8_t>) {
    throw SmfParseError("SMF parser not implemented");
}

SmfFile SmfReader::readFile(const std::filesystem::path&) {
    throw SmfParseError("SMF parser not implemented");
}

}  // namespace daw::io
