include_guard(GLOBAL)
set(_vb_saved_testing "${BUILD_TESTING}")
set(BUILD_TESTING OFF)
set(RECOMP_INPUT_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(RECOMP_AUDIO_BUILD_TESTS OFF CACHE BOOL "" FORCE)
foreach(_provider mod diagnostics persistence input presentation audio)
 add_subdirectory("${CMAKE_CURRENT_LIST_DIR}/../external/shared-cores/recomp-${_provider}-core" "${CMAKE_BINARY_DIR}/shared/${_provider}" EXCLUDE_FROM_ALL)
endforeach()
set(BUILD_TESTING "${_vb_saved_testing}")
# Host presentation geometry/pacing/capture/PNG and host audio delivery come
# from the shared cores; VIP rendering and VSU synthesis stay in the engine.
set(VB_PRESENTATION_SDL2_SOURCE
    "${CMAKE_CURRENT_LIST_DIR}/../external/shared-cores/recomp-presentation-core/src/sdl2.c"
    CACHE INTERNAL "Shared borrowed-renderer SDL2 presentation backend")
add_library(vb_shared_services INTERFACE)
target_link_libraries(vb_shared_services INTERFACE recomp-mod-core::core recomp-diagnostics-core::core
    recomp-persistence-core::core recomp-input::core retro-runtime::presentation recomp-audio::core)
link_libraries(vb_shared_services)
