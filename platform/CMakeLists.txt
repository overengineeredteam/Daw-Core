add_library(daw_platform STATIC)

target_include_directories(daw_platform PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_compile_features(daw_platform PUBLIC cxx_std_20)
daw_set_warnings(daw_platform)

if(WIN32)
    target_sources(daw_platform PRIVATE
        src/audio_device_wasapi.cpp
    )
    target_link_libraries(daw_platform PRIVATE ole32 avrt uuid)
else()
    target_sources(daw_platform PRIVATE
        src/audio_device.cpp
    )
endif()
