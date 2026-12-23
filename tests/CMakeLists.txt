add_executable(daw_tests
    main.cpp
    core/commands_a_test.cpp
    core/commands_b_test.cpp
    core/document_test.cpp
    core/editor_test.cpp
    core/tempo_map_test.cpp
    io/smf_reader_test.cpp
    io/midi_importer_test.cpp
    io/project_json_test.cpp
    io/roundtrip_test.cpp
    cli_test.cpp
)

target_include_directories(daw_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/../cli
)

target_link_libraries(daw_tests PRIVATE daw_io daw_core daw_cli_lib)
target_compile_features(daw_tests PRIVATE cxx_std_20)
daw_set_warnings(daw_tests)

add_test(NAME daw_tests COMMAND daw_tests)
