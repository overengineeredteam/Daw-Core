add_library(daw_io STATIC
    src/smf_reader.cpp
    src/midi_importer.cpp
    src/project_json.cpp
    src/autosave.cpp
    src/command_json.cpp
    src/query_json.cpp
    src/wav_writer.cpp
    src/wav_reader.cpp
)

target_include_directories(daw_io PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(daw_io PUBLIC daw_core PRIVATE nlohmann_json)
target_compile_features(daw_io PUBLIC cxx_std_20)
daw_set_warnings(daw_io)
