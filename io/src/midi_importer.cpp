#include "daw/io/midi_importer.hpp"

#include <stdexcept>

namespace daw::io {

ImportResult importSmf(const SmfFile&) {
    throw std::runtime_error("MIDI importer not implemented");
}

std::vector<std::uint8_t> exportSmf(const core::Project&, ExportReport&) {
    throw std::runtime_error("SMF exporter not implemented");
}

}  // namespace daw::io
