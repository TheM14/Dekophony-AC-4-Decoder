cmake_minimum_required(VERSION 3.20)
if(NOT CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
    add_subdirectory(module/ac4_ajoc_decoder)
    return()
endif()

# The release commit supplies the product version independently of the decoder ABI.
file(GLOB version_header CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/include/dekophony_ac4_version.h")
if(version_header)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${version_header}")
    file(STRINGS "${version_header}" version_line REGEX "^#define DEKOPHONY_AC4_VERSION_STRING ")
    if(NOT version_line MATCHES "^#define DEKOPHONY_AC4_VERSION_STRING \"([0-9]+[.][0-9]+[.][0-9]+)\"$")
        message(FATAL_ERROR "Expected DEKOPHONY_AC4_VERSION_STRING in major.minor.patch form")
    endif()
    set(ac4_version "${CMAKE_MATCH_1}")
    set(version_args VERSION "${ac4_version}")
else()
    set(ac4_version dev)
endif()
project(Dekophony-AC4-AJOC-Decoder ${version_args} LANGUAGES CXX)
option(DEKOPHONY_BUILD_TESTS "Build AC-4 tests" ON)
option(AC4_BUILD_CLI "Build the standalone CLI with Dekophony exporters and renderers" ON)
if(DEKOPHONY_BUILD_TESTS)
    enable_testing()
endif()

include(cmake/Dekophony.cmake)
set(DEKOPHONY_BUILD_FRAMEWORK ON)
add_subdirectory(module/ac4_ajoc_decoder)
ac4_install_notices(module)
install(FILES "${dekophony}/include/dekophony_object_audio.h" DESTINATION include)
install(FILES "${dekophony}/include/dekophony/call.h" "${dekophony}/include/dekophony/error.h"
    DESTINATION include/dekophony)

if(AC4_BUILD_CLI)
    ac4_dependency(atmos_master_exporter)
    ac4_dependency(dolby_equal_power_speaker_renderer)
    add_executable(dekophony-ac4
        core/cli/dekophony-ac4.cpp
        core/cli/options.cpp
        core/cli/help.cpp
        core/cli/cli_progress.cpp
        "${dekophony}/core/cli/platform.cpp"
        "${dekophony}/core/task/event_bus.cpp"
        "${dekophony}/core/task/wav_writer.cpp")
    dekophony_component(dekophony-ac4)
    target_compile_definitions(dekophony-ac4 PRIVATE EJOC_STATIC AC4_VERSION="${ac4_version}")
    target_link_libraries(dekophony-ac4 PRIVATE ac4_ajoc_decoder atmos_master_exporter
        dolby_equal_power_speaker_renderer rosella_binaural_renderer)
    install(TARGETS dekophony-ac4 RUNTIME DESTINATION bin COMPONENT cli)
    ac4_install_notices(cli)
endif()

if(DEKOPHONY_BUILD_TESTS AND AC4_BUILD_CLI)
    add_test(NAME ac4_cli_options COMMAND "${CMAKE_COMMAND}"
        "-DCLI=$<TARGET_FILE:dekophony-ac4>" "-DEXPECTED_VERSION=${ac4_version}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_cli.cmake")
    set(AC4_HEADPHONE_MODEL "" CACHE FILEPATH "Optional personal headphone model for CLI checks")
    if(AC4_BACKEND_INPUT)
        add_test(NAME ac4_cli_progress COMMAND "${CMAKE_COMMAND}"
            "-DCLI=$<TARGET_FILE:dekophony-ac4>" "-DINPUT=${AC4_BACKEND_INPUT}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_progress.cmake")
        add_test(NAME ac4_backends COMMAND "${CMAKE_COMMAND}"
            "-DCLI=$<TARGET_FILE:dekophony-ac4>" "-DINPUT=${AC4_BACKEND_INPUT}"
            "-DMODEL=${AC4_HEADPHONE_MODEL}" -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_backends.cmake")
    endif()
endif()
