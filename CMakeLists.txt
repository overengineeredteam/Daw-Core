cmake_minimum_required(VERSION 3.24)
project(daw_core VERSION 0.10.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")

if(MINGW)
    # The machine has multiple MinGW runtimes on PATH. Static runtime linking keeps
    # dev binaries independent of which libstdc++/libgcc DLL gets resolved at launch.
    add_link_options(-static-libstdc++ -static-libgcc)
endif()

function(daw_set_warnings target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive-)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -Werror)
    endif()
endfunction()

add_library(nlohmann_json INTERFACE)
target_include_directories(nlohmann_json SYSTEM INTERFACE ${CMAKE_SOURCE_DIR}/third_party)

enable_testing()

add_subdirectory(core)
add_subdirectory(engine)
add_subdirectory(io)
if(NOT ANDROID)
    add_subdirectory(cli)
endif()
add_subdirectory(platform)
if(NOT ANDROID)
    add_subdirectory(tests)
endif()
