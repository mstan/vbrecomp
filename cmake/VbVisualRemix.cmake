# Optional Visual Remix presentation adapter (recomp-remix-api).
#
# Off by default. A build without this option contains none of the adapter,
# needs no extra submodule and behaves exactly as before. With it, the adapter
# stays inert until the player enables a data-only mod package that names the
# trusted plugin "vbrecomp.visual_remix". See docs/VISUAL_REMIX.md.
#
# Included last by the top-level CMakeLists.txt, after vb-runtime and the
# engine's own tests exist. recomp-remix-api is deliberately not part of the
# shared-core provider loop in VbSharedServices.cmake.
include_guard(GLOBAL)
option(VBRECOMP_VISUAL_REMIX "Build the optional Visual Remix presentation adapter" OFF)
set(RECOMP_REMIX_CORE_DIR "" CACHE PATH
    "Optional path to a remix core source tree (empty links the public stub)")
option(VBRECOMP_REMIX_SAMPLE_CORE
    "Link the small public recomp-remix-api sample core instead of the stub (public tests only)" OFF)
if(NOT VBRECOMP_VISUAL_REMIX)
    return()
endif()

get_filename_component(_remix_root "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
set(_remix_api "${_remix_root}/external/shared-cores/recomp-remix-api")
if(NOT EXISTS "${_remix_api}/CMakeLists.txt")
    message(FATAL_ERROR
        "Missing recomp-remix-api submodule at '${_remix_api}'. Run "
        "`git submodule update --init external/shared-cores/recomp-remix-api` and re-configure.")
endif()
if(RECOMP_REMIX_CORE_DIR AND NOT EXISTS "${RECOMP_REMIX_CORE_DIR}/CMakeLists.txt")
    message(FATAL_ERROR
        "RECOMP_REMIX_CORE_DIR='${RECOMP_REMIX_CORE_DIR}' does not contain CMakeLists.txt")
endif()

# The engine links its shared services into every target of this directory.
# The API libraries, a core and the plain adapter tests take none of them.
get_directory_property(_remix_parent_links LINK_LIBRARIES)
set_property(DIRECTORY PROPERTY LINK_LIBRARIES "")

if(NOT TARGET recomp-remix-api::headers)
    # The API project's own tests stay out of this build; the sample core is
    # only compiled when a target below links it.
    set(_remix_had_testing FALSE)
    if(DEFINED BUILD_TESTING)
        set(_remix_had_testing TRUE)
        set(_remix_saved_testing "${BUILD_TESTING}")
    endif()
    set(BUILD_TESTING OFF)
    set(RECOMP_REMIX_API_BUILD_SAMPLE ON CACHE BOOL "" FORCE)
    add_subdirectory("${_remix_api}" "${CMAKE_BINARY_DIR}/shared/remix-api" EXCLUDE_FROM_ALL)
    if(_remix_had_testing)
        set(BUILD_TESTING "${_remix_saved_testing}")
    else()
        unset(BUILD_TESTING)
    endif()
endif()

if(NOT TARGET vb_remix_impl)
    add_library(vb_remix_impl INTERFACE)
    if(RECOMP_REMIX_CORE_DIR)
        if(NOT TARGET recomp-remix-core::core)
            set(RECOMP_REMIX_BUILD_PURPOSE "player" CACHE STRING "Build purpose" FORCE)
            set(RECOMP_REMIX_ENABLE_DEV_TOOLS OFF CACHE BOOL "" FORCE)
            add_subdirectory("${RECOMP_REMIX_CORE_DIR}"
                "${CMAKE_BINARY_DIR}/remix-core" EXCLUDE_FROM_ALL)
        endif()
        target_link_libraries(vb_remix_impl INTERFACE recomp-remix-core::core)
        message(STATUS "vbrecomp: Visual Remix linked: recomp-remix-core (${RECOMP_REMIX_CORE_DIR})")
    elseif(VBRECOMP_REMIX_SAMPLE_CORE)
        target_link_libraries(vb_remix_impl INTERFACE recomp-remix-api::sample_core)
        message(STATUS "vbrecomp: Visual Remix linked: recomp-remix-api::sample_core")
    else()
        target_link_libraries(vb_remix_impl INTERFACE recomp-remix-api::stub)
        message(STATUS "vbrecomp: Visual Remix linked: recomp-remix-api::stub")
    endif()
endif()

set(_remix_src "${_remix_root}/runtime/src")
set(_remix_include "${_remix_root}/runtime/include")
set(_remix_tests "${_remix_root}/runtime/tests/visual_remix")
if(TARGET vb-runtime)
    target_sources(vb-runtime PRIVATE
        "${_remix_src}/vb_remix.cpp" "${_remix_src}/vb_remix_depth.cpp"
        "${_remix_src}/vb_remix_mod.cpp")
    target_compile_definitions(vb-runtime PRIVATE VB_VISUAL_REMIX=1)
    target_link_libraries(vb-runtime PRIVATE vb_remix_impl)
endif()

if(NOT BUILD_TESTING)
    set_property(DIRECTORY PROPERTY LINK_LIBRARIES "${_remix_parent_links}")
    return()
endif()

# Adapter tests. Each compiles the adapter itself against one core.
function(_vb_remix_test target source core)
    add_executable(${target} "${_remix_tests}/${source}" "${_remix_src}/vb_remix.cpp" ${ARGN})
    target_include_directories(${target} PRIVATE "${_remix_include}")
    target_compile_definitions(${target} PRIVATE VB_VISUAL_REMIX=1
        "RRMX_TEST_EXAMPLES_DIR=\"${_remix_api}/examples\"")
    target_link_libraries(${target} PRIVATE ${core})
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra)
    endif()
endfunction()

# The capture test brings its own recording core.
_vb_remix_test(vb-visual-remix-capture-test remix_capture_test.cpp recomp-remix-api::headers)
add_test(NAME vb-visual-remix-capture COMMAND vb-visual-remix-capture-test)

# The depth against the real viewport replay, with a stand-in for the VIP.
add_executable(vb-visual-remix-depth-test "${_remix_tests}/remix_depth_test.cpp"
    "${_remix_src}/vb_remix_depth.cpp" "${_remix_src}/viewport.c")
target_include_directories(vb-visual-remix-depth-test PRIVATE "${_remix_include}")
add_test(NAME vb-visual-remix-depth COMMAND vb-visual-remix-depth-test)

_vb_remix_test(vb-visual-remix-stub-test remix_adapter_test.cpp recomp-remix-api::stub)
target_compile_definitions(vb-visual-remix-stub-test PRIVATE RRMX_TEST_CORE=0)
add_test(NAME vb-visual-remix-stub COMMAND vb-visual-remix-stub-test)

if(RECOMP_REMIX_CORE_DIR)
    _vb_remix_test(vb-visual-remix-core-test remix_adapter_test.cpp recomp-remix-core::core)
    target_compile_definitions(vb-visual-remix-core-test PRIVATE RRMX_TEST_CORE=2)
    add_test(NAME vb-visual-remix-core COMMAND vb-visual-remix-core-test)
endif()

# The tests below use the real mod runtime, which needs the shared services.
set_property(DIRECTORY PROPERTY LINK_LIBRARIES "${_remix_parent_links}")
set(_remix_mod_runtime
    "${_remix_src}/mod_runtime.cpp" "${_remix_src}/diagnostics_service.cpp"
    "${_remix_src}/vb_sha256.c" "${_remix_src}/vb_crc32.c")

# End to end: package on disk, enable, commit, activate, disable.
_vb_remix_test(vb-visual-remix-sample-test remix_adapter_test.cpp recomp-remix-api::sample_core
    "${_remix_src}/vb_remix_mod.cpp" "${_remix_tests}/remix_mod_fixture.cpp" ${_remix_mod_runtime})
target_compile_definitions(vb-visual-remix-sample-test PRIVATE RRMX_TEST_CORE=1
    VB_GAME_ID="example-game-us" VB_GAME_TITLE="Example Game")
add_test(NAME vb-visual-remix-sample COMMAND vb-visual-remix-sample-test)

# What an executable built without the adapter does with an enabled remix
# package: the same mod runtime with no remix code linked at all.
add_executable(vb-visual-remix-refusal-test "${_remix_tests}/remix_refusal_test.cpp"
    ${_remix_mod_runtime})
target_include_directories(vb-visual-remix-refusal-test PRIVATE "${_remix_include}")
add_test(NAME vb-visual-remix-refusal COMMAND vb-visual-remix-refusal-test)
