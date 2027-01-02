cmake_minimum_required(VERSION 3.20)
if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
    project(ac4_ajoc_decoder LANGUAGES CXX)
    option(DEKOPHONY_BUILD_TESTS "Build the component tests" ON)
    enable_testing()
endif()
if(NOT TARGET eac3_decoder OR NOT TARGET rosella_binaural_renderer)
    include(../../cmake/Dekophony.cmake)
endif()
get_target_property(ac4_eac3_dir eac3_decoder SOURCE_DIR)
get_target_property(ac4_rosella_dir rosella_binaural_renderer SOURCE_DIR)
if(NOT MSVC AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    add_compile_options(-ffp-contract=off)
endif()

add_library(ac4_ajoc_decoder STATIC
    src/decoder.cpp
    src/input.cpp
    src/seek_index.cpp
    src/toc.cpp
    src/core/asf.cpp
    src/core/filterbank.cpp
    src/core/aspx_parser.cpp
    src/core/aspx.cpp
    src/ajoc/oamd.cpp
    src/ajoc/matrices.cpp
    src/ajoc/reconstruction.cpp
    src/pipeline.cpp
    src/timeline.cpp
)
target_include_directories(ac4_ajoc_decoder PRIVATE
    "${ac4_eac3_dir}/src"
    "${ac4_rosella_dir}/src")
find_package(Threads REQUIRED)
target_link_libraries(ac4_ajoc_decoder PRIVATE rosella_binaural_renderer eac3_decoder Threads::Threads)
dekophony_module(ac4_ajoc_decoder)
dekophony_shared_module(dekophony_ac4_ajoc ac4_ajoc_decoder src/ac4_api.cpp)
if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
    ac4_install_notices(module)
endif()

if(DEKOPHONY_BUILD_TESTS)
    function(ac4_test_program name source)
        add_executable(${name} ${source})
        dekophony_component(${name})
        target_include_directories(${name} PRIVATE src)
        target_link_libraries(${name} PRIVATE ac4_ajoc_decoder)
    endfunction()

    ac4_test_program(ac4_timeline_tests tests/test_timeline.cpp)
    add_test(NAME ac4_sample_clocks COMMAND ac4_timeline_tests)
    ac4_test_program(ac4_group_tests tests/test_groups.cpp)
    add_test(NAME ac4_groups COMMAND ac4_group_tests)
    ac4_test_program(ac4_tests tests/test_decoder.cpp)
    add_test(NAME ac4_ajoc_decoder COMMAND ac4_tests)
    ac4_test_program(ac4_aspx_tests tests/test_aspx.cpp)
    add_test(NAME ac4_aspx COMMAND ac4_aspx_tests)
    ac4_test_program(ac4_filterbank_tests tests/test_filterbank.cpp)
    target_include_directories(ac4_filterbank_tests PRIVATE
        "${ac4_rosella_dir}/src")
    add_test(NAME ac4_filterbank COMMAND ac4_filterbank_tests)
    add_test(NAME ac4_filterbank_scalar COMMAND ac4_filterbank_tests scalar)
    set_tests_properties(ac4_filterbank_scalar PROPERTIES ENVIRONMENT "DEKOPHONY_SIMD=scalar")
    if(ANDROID AND ANDROID_ABI STREQUAL "arm64-v8a")
        add_test(NAME ac4_filterbank_neon COMMAND ac4_filterbank_tests neon)
        set_tests_properties(ac4_filterbank_neon PROPERTIES ENVIRONMENT "DEKOPHONY_SIMD=neon")
    endif()
    set(AC4_BACKEND_INPUT "" CACHE FILEPATH "Optional static Mid A-JOC stream for CLI checks")
    add_executable(ac4_abi_tests tests/test_abi.cpp)
    dekophony_component(ac4_abi_tests)
    target_link_libraries(ac4_abi_tests PRIVATE dekophony_ac4_ajoc)
    if(WIN32 AND DEKOPHONY_BUILD_FRAMEWORK)
        set_target_properties(ac4_abi_tests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}")
    endif()
    add_test(NAME ac4_module_abi COMMAND ac4_abi_tests ${AC4_BACKEND_INPUT})
    set(AC4_TEST_STREAMS "" CACHE PATH "Optional directory of AC-4 sync streams")
    set(AC4_PCM_REFERENCE "" CACHE PATH "Optional interleaved float64 reference files")
    if(AC4_TEST_STREAMS)
        ac4_test_program(ac4_frame_tests tests/test_frames.cpp)
        add_test(NAME ac4_public_frames COMMAND ac4_frame_tests "${AC4_TEST_STREAMS}" ${AC4_PCM_REFERENCE})
        ac4_test_program(ac4_pcm_tests tests/test_pcm.cpp)
        add_test(NAME ac4_object_pcm COMMAND ac4_pcm_tests "${AC4_TEST_STREAMS}" ${AC4_PCM_REFERENCE})
        add_test(NAME ac4_vectors COMMAND ac4_tests "${AC4_TEST_STREAMS}")
    endif()
endif()
