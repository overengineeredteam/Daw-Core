add_executable(daw_tests
    main.cpp
    core/commands_a_test.cpp
    core/audio_clip_test.cpp
    core/commands_b_test.cpp
    core/document_test.cpp
    core/effect_test.cpp
    core/editing_commands_test.cpp
    core/editor_test.cpp
    core/marker_test.cpp
    core/query_test.cpp
    core/tempo_map_test.cpp
    engine/click_track_test.cpp
    engine/playback_loop_switch_test.cpp
    engine/playback_session_test.cpp
    engine/renderer_control_test.cpp
    engine/renderer_audio_test.cpp
    engine/renderer_effects_test.cpp
    engine/renderer_prepare_exception_test.cpp
    engine/renderer_test.cpp
    engine/renderer_mix_test.cpp
    engine/renderer_locate_test.cpp
    engine/render_snapshot_control_test.cpp
    engine/render_snapshot_effects_test.cpp
    engine/render_snapshot_audio_test.cpp
    engine/render_snapshot_test.cpp
    engine/synth_preset_test.cpp
    io/smf_reader_test.cpp
    io/midi_importer_test.cpp
    io/project_json_test.cpp
    io/autosave_test.cpp
    io/project_json_v3_test.cpp
    io/project_json_v4_test.cpp
    io/project_json_v5_test.cpp
    io/command_json_test.cpp
    io/query_json_test.cpp
    io/roundtrip_test.cpp
    io/roundtrip_migration_test.cpp
    io/wav_writer_test.cpp
    io/wav_reader_test.cpp
    cli_test.cpp
    platform/audio_device_test.cpp
    platform/aaudio_device_test.cpp
)

target_include_directories(daw_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/../cli
)

if(WIN32)
    # Tests include the internal wasapi_format.hpp header directly.
    target_include_directories(daw_tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../platform/src
    )
endif()

target_link_libraries(daw_tests PRIVATE daw_engine daw_io daw_core daw_cli_lib daw_platform)
target_compile_definitions(daw_tests PRIVATE DAW_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
target_compile_features(daw_tests PRIVATE cxx_std_20)
daw_set_warnings(daw_tests)

add_test(NAME daw_tests COMMAND daw_tests)
