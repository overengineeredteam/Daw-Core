add_library(daw_cli_lib STATIC
    cli_app.cpp
)

target_include_directories(daw_cli_lib PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(daw_cli_lib PUBLIC daw_io daw_core daw_engine daw_platform)
target_compile_features(daw_cli_lib PUBLIC cxx_std_20)
daw_set_warnings(daw_cli_lib)

add_executable(daw_cli
    main.cpp
)

target_link_libraries(daw_cli PRIVATE daw_cli_lib)
target_compile_features(daw_cli PRIVATE cxx_std_20)
daw_set_warnings(daw_cli)

if(WIN32)
    target_link_libraries(daw_cli PRIVATE shell32)
endif()
