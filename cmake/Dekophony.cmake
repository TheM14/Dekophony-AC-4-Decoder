get_filename_component(ac4_root "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
set(dekophony "${ac4_root}/third_party/dekophony")
if(NOT EXISTS "${dekophony}/cmake/DekophonyNative.cmake")
    message(FATAL_ERROR "Missing Dekophony. Run git submodule update --init -- third_party/dekophony")
endif()
find_package(Git REQUIRED)
execute_process(COMMAND "${GIT_EXECUTABLE}" rev-parse HEAD:third_party/dekophony
    WORKING_DIRECTORY "${ac4_root}" OUTPUT_VARIABLE pin
    OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${GIT_EXECUTABLE}" rev-parse HEAD
    WORKING_DIRECTORY "${dekophony}" OUTPUT_VARIABLE revision
    OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${GIT_EXECUTABLE}" --no-optional-locks status --porcelain --untracked-files=no
    WORKING_DIRECTORY "${dekophony}" OUTPUT_VARIABLE changes
    OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
if(NOT revision STREQUAL pin OR changes)
    message(FATAL_ERROR "Expected clean third_party/dekophony at ${pin}")
endif()
message(STATUS "Dekophony gitlink ${pin}")
include("${dekophony}/cmake/DekophonyNative.cmake")

if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
    set(CMAKE_INSTALL_DEFAULT_COMPONENT_NAME module)
endif()

function(ac4_install_notices component)
    install(FILES "${ac4_root}/LICENSE" "${ac4_root}/THIRD_PARTY_NOTICES.md"
        DESTINATION . COMPONENT ${component})
    install(FILES "${dekophony}/LICENSE" "${dekophony}/THIRD_PARTY_NOTICES.md"
        DESTINATION licenses/Dekophony COMPONENT ${component})
endfunction()

function(ac4_dependency name)
    if(NOT TARGET ${name})
        set(DEKOPHONY_BUILD_TESTS OFF)
        add_subdirectory("${dekophony}/module/${name}" "modules/${name}" EXCLUDE_FROM_ALL)
    endif()
endfunction()

# Preserve the two roundings of a multiply followed by an addition. Clang can
# otherwise contract both scalar expressions and NEON intrinsics on AArch64.
if(NOT MSVC AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    add_compile_options(-ffp-contract=off)
endif()

ac4_dependency(rosella_binaural_renderer)
ac4_dependency(eac3_decoder)
