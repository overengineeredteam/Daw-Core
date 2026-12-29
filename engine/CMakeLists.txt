add_library(daw_engine STATIC
    src/click_track.cpp
    src/effects.cpp
    src/playback.cpp
    src/renderer.cpp
    src/render_snapshot.cpp
    src/synth_preset.cpp
)

target_include_directories(daw_engine PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(daw_engine PUBLIC daw_core)
target_compile_features(daw_engine PUBLIC cxx_std_20)
daw_set_warnings(daw_engine)
