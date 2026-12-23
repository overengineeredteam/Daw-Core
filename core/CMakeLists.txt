add_library(daw_core STATIC
    src/commands.cpp
    src/document.cpp
    src/editor.cpp
    src/query.cpp
    src/tempo_map.cpp
)

target_include_directories(daw_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_compile_features(daw_core PUBLIC cxx_std_20)
daw_set_warnings(daw_core)
