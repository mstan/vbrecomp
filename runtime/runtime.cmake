# runtime.cmake — vb_add_runtime_target()
#
# Aggregates the runtime sources and emits one executable. Modelled on
# psxrecomp/psxrecomp/runtime/runtime.cmake.
#
# Usage:
#   vb_add_runtime_target(target_name
#       DEBUG_PORT <int>
#       WINDOW_TITLE <string>
#       [NO_GAME_LINKED]        # link the no_game_linked.c placeholder
#       [GENERATED_SOURCES ...] # full / dispatch C from the recompiler
#   )

set(VB_RUNTIME_DIR "${CMAKE_CURRENT_LIST_DIR}")
include("${VB_RUNTIME_DIR}/state.cmake")
set_source_files_properties("${VB_RUNTIME_DIR}/src/savestate.cpp" PROPERTIES
    COMPILE_DEFINITIONS "VB_STATE_BUILD_ID=\"$<TARGET_PROPERTY:VB_STATE_ID>:$<CONFIG>\"")

function(vb_add_runtime_target TARGET)
    set_property(SOURCE "${VB_RUNTIME_DIR}/src/main.cpp" "${VB_RUNTIME_DIR}/src/vip.c" APPEND PROPERTY
        COMPILE_DEFINITIONS "VB_GPU_RASTER=$<BOOL:${VBRECOMP_GPU_RASTER}>")
    set_source_files_properties("${VB_RUNTIME_DIR}/src/renderer.c" PROPERTIES
        COMPILE_DEFINITIONS "VB_STREAM_SHADING=$<BOOL:${VBRECOMP_STREAM_SHADING}>")
    set_property(SOURCE "${VB_RUNTIME_DIR}/src/renderer.c" APPEND PROPERTY
        COMPILE_DEFINITIONS "VB_PREVIEW_ROWS=$<BOOL:${VBRECOMP_PREVIEW_ROWS}>")
    set_source_files_properties("${VB_RUNTIME_DIR}/src/memory.c" PROPERTIES
        COMPILE_DEFINITIONS "VBRECOMP_NATIVE_READS=$<BOOL:${VBRECOMP_NATIVE_READS}>;VBRECOMP_NATIVE_WRITES=$<BOOL:${VBRECOMP_NATIVE_WRITES}>")
    set(options NO_GAME_LINKED)
    set(oneValue DEBUG_PORT WINDOW_TITLE GENERATED_DIR GENERATED_MODULE)
    set(multiValue GENERATED_SOURCES)
    cmake_parse_arguments(VB "${options}" "${oneValue}" "${multiValue}" ${ARGN})

    if(NOT VB_DEBUG_PORT)
        set(VB_DEBUG_PORT 4390)
    endif()
    if(NOT VB_WINDOW_TITLE)
        set(VB_WINDOW_TITLE "vbrecomp")
    endif()

    set(_runtime_sources
        ${VB_RUNTIME_DIR}/src/main.cpp
        ${VB_RUNTIME_DIR}/src/vip_raster.c
        ${VB_RUNTIME_DIR}/src/vip_gpu_raster.cpp
        ${VB_RUNTIME_DIR}/src/host.cpp
        ${VB_RUNTIME_DIR}/src/mod_runtime.cpp
        ${VB_RUNTIME_DIR}/src/mod_transactions.cpp
        ${VB_RUNTIME_DIR}/src/diagnostics_service.cpp
        ${VB_RUNTIME_DIR}/src/renderer.c
        ${VB_RUNTIME_DIR}/src/stereo.cpp
        ${VB_RUNTIME_DIR}/src/viewport.c
        ${VB_RUNTIME_DIR}/src/vb_sha256.c
        ${VB_RUNTIME_DIR}/src/vb_crc32.c
        ${VB_RUNTIME_DIR}/src/memory.c
        ${VB_RUNTIME_DIR}/src/machine.c
        ${VB_RUNTIME_DIR}/src/simulation_points.c
        ${VB_RUNTIME_DIR}/src/game_host.c
        ${VB_RUNTIME_DIR}/src/netplay.cpp
        ${VB_RUNTIME_DIR}/src/savestate.cpp
        ${VB_RUNTIME_DIR}/src/state_ui.cpp
        ${VB_RUNTIME_DIR}/src/rom_patch.c
        ${VB_RUNTIME_DIR}/src/v810_interpreter.c
        ${VB_RUNTIME_DIR}/src/v810_extended.c
        ${VB_RUNTIME_DIR}/src/vip.c
        # VIP draw-timing phase event ring (Axis-5a phase gate; always-on,
        # observability-only — does not touch emulation).
        ${VB_RUNTIME_DIR}/src/vip_phase.c
        # Per-game-frame WRAM fingerprint ring (Axis-6 whole-session fidelity).
        ${VB_RUNTIME_DIR}/src/wram_hash.c
        # Runtime graphics-capture + override experiment (opt-in, default OFF;
        # byte-identical with VBRECOMP_CAPTURE / VBRECOMP_OVERRIDES unset).
        ${VB_RUNTIME_DIR}/src/vip_capture.c
        ${VB_RUNTIME_DIR}/src/asset_pack.c
        ${VB_RUNTIME_DIR}/src/png_read.c
        ${VB_RUNTIME_DIR}/src/recolor.c
        ${VB_RUNTIME_DIR}/src/vsu.c
        # Vendored band-limited synthesis buffer (Mednafen Blip_Buffer 0.4.1,
        # from beetle-vb/mednafen). Used by the VSU output stage (Axis-5b).
        ${VB_RUNTIME_DIR}/src/Blip_Buffer.c
        # Verified-enhancement shadow QoL layer (opt-in, default OFF;
        # byte-identical with VBRECOMP_AUDIO_SHADOW / VBRECOMP_SCREEN unset).
        ${VB_RUNTIME_DIR}/src/audio_shadow.c
        ${VB_RUNTIME_DIR}/src/vsu_shadow.c
        ${VB_RUNTIME_DIR}/src/red_lut.c
        ${VB_RUNTIME_DIR}/src/input.c
        ${VB_RUNTIME_DIR}/src/interrupts.c
        ${VB_RUNTIME_DIR}/src/timer.c
        ${VB_RUNTIME_DIR}/src/png_write.c
        ${VB_RUNTIME_DIR}/src/headless_capture.cpp
        ${VB_RUNTIME_DIR}/src/ring_frame.c
        ${VB_RUNTIME_DIR}/src/stub_abort.c
        ${VB_RUNTIME_DIR}/src/watchdog.cpp
    )

    # Prod-vs-debug TCP strip. VBRECOMP_DEBUG_TOOLS (option in vbrecomp/CMakeLists.txt,
    # default OFF; development builds pass ON) keeps the always-on dev tooling: the TCP
    # debug server, the 1M-entry write-trace ring (wtrace), and the 256K function-entry
    # ring (fntrace). OFF (the default and every release) compiles vb_trace_stub.c
    # instead — no-op definitions of the same symbols — so the runtime links but opens
    # no port and carries no rings.
    if(VBRECOMP_DEBUG_TOOLS)
        list(APPEND _runtime_sources
            ${VB_RUNTIME_DIR}/src/debug_server.c
            ${VB_RUNTIME_DIR}/src/wtrace.c
            ${VB_RUNTIME_DIR}/src/fntrace.c
            ${VB_RUNTIME_DIR}/src/cpuhook.c)
    else()
        list(APPEND _runtime_sources ${VB_RUNTIME_DIR}/src/vb_trace_stub.c)
    endif()

    # Pick exactly one source of dispatch — never both. The build
    # fails loudly if a caller asks for both NO_GAME_LINKED and a
    # generated module so the choice is explicit at site rather than
    # masked by include order.
    set(_dispatch_count 0)
    if(VB_NO_GAME_LINKED)
        math(EXPR _dispatch_count "${_dispatch_count} + 1")
    endif()
    if(VB_GENERATED_DIR AND VB_GENERATED_MODULE)
        math(EXPR _dispatch_count "${_dispatch_count} + 1")
    endif()
    if(VB_GENERATED_SOURCES)
        math(EXPR _dispatch_count "${_dispatch_count} + 1")
    endif()
    if(_dispatch_count GREATER 1)
        message(FATAL_ERROR
            "vb_add_runtime_target(${TARGET}): more than one dispatch "
            "source given (NO_GAME_LINKED / GENERATED_DIR+MODULE / "
            "GENERATED_SOURCES are mutually exclusive)")
    endif()

    if(VB_NO_GAME_LINKED)
        list(APPEND _runtime_sources ${VB_RUNTIME_DIR}/src/no_game_linked.c)
    endif()

    set(_generated_include "")
    if(VB_GENERATED_DIR AND VB_GENERATED_MODULE)
        set(_full     "${VB_GENERATED_DIR}/${VB_GENERATED_MODULE}_full.c")
        set(_dispatch "${VB_GENERATED_DIR}/${VB_GENERATED_MODULE}_dispatch.c")
        set(_header   "${VB_GENERATED_DIR}/${VB_GENERATED_MODULE}.h")
        set(_manifest "${VB_GENERATED_DIR}/${VB_GENERATED_MODULE}_sources.cmake")
        set(_body_sources "${_full}")
        if(EXISTS "${_manifest}")
            set(VB_GENERATED_BODY_SOURCES "")
            include("${_manifest}")
            if(NOT VB_GENERATED_BODY_SOURCES)
                message(FATAL_ERROR "Empty generated source manifest: ${_manifest}")
            endif()
            set(_body_sources "")
            foreach(_unit IN LISTS VB_GENERATED_BODY_SOURCES)
                list(APPEND _body_sources "${VB_GENERATED_DIR}/${_unit}")
            endforeach()
        endif()
        foreach(_f IN ITEMS ${_body_sources} "${_dispatch}" "${_header}")
            if(NOT EXISTS "${_f}")
                message(FATAL_ERROR
                    "vb_add_runtime_target(${TARGET}): generated file "
                    "missing: ${_f}. Run "
                    "`python -m recompiler.cli.vbrecomp_codegen "
                    "--rom <rom> --module ${VB_GENERATED_MODULE} "
                    "--out ${VB_GENERATED_DIR}` first.")
            endif()
        endforeach()
        list(APPEND _runtime_sources ${_body_sources} "${_dispatch}")
        if(NOT MSVC)
            # Every instruction has a resume label; an entry label need not
            # have a local incoming branch. Keep other diagnostics enabled.
            set_property(SOURCE ${_body_sources} APPEND PROPERTY COMPILE_OPTIONS -Wno-unused-label)
        endif()
        set(_generated_include "${VB_GENERATED_DIR}")
    endif()

    if(VB_GENERATED_SOURCES)
        list(APPEND _runtime_sources ${VB_GENERATED_SOURCES})
    endif()

    add_executable(${TARGET} ${_runtime_sources})
    target_link_libraries(${TARGET} PRIVATE vb_snapshot_ring)
    set(_state_identity "${VB_STATE_FRAMEWORK_ID}")
    foreach(_generated IN LISTS _body_sources _dispatch _header VB_GENERATED_SOURCES)
        if(EXISTS "${_generated}")
            file(SHA256 "${_generated}" _hash)
            set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_generated}")
            string(APPEND _state_identity ";${_hash}")
        endif()
    endforeach()
    string(SHA256 _state_identity "${_state_identity}")
    set_property(TARGET ${TARGET} PROPERTY VB_STATE_ID "${_state_identity}")

    target_include_directories(${TARGET} PRIVATE
        ${VB_RUNTIME_DIR}/include
    )
    target_compile_options(${TARGET} PRIVATE ${VBRECOMP_PGO_COMPILE_OPTIONS})
    target_link_options(${TARGET} PRIVATE ${VBRECOMP_PGO_LINK_OPTIONS})
    if(VBRECOMP_LTO_ACTIVE)
        set_property(TARGET ${TARGET} PROPERTY INTERPROCEDURAL_OPTIMIZATION TRUE)
        if(CMAKE_C_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
            # Keep a shared stress host usable; GCC's default auto link can
            # otherwise spawn a worker on every logical processor.
            target_link_options(${TARGET} PRIVATE -flto=1)
        endif()
    endif()
    if(_generated_include)
        target_include_directories(${TARGET} PRIVATE ${_generated_include})
    endif()

    target_compile_definitions(${TARGET} PRIVATE
        VB_NATIVE_REGIONS=$<BOOL:${VBRECOMP_NATIVE_REGIONS}>
        VB_NATIVE_DISPATCH=$<BOOL:${VBRECOMP_NATIVE_DISPATCH}>
        VB_INTERPRETER_BATCH=$<BOOL:${VBRECOMP_INTERPRETER_BATCH}>
        VB_TRACE_RECORDING=$<BOOL:${VBRECOMP_DEBUG_TOOLS}>
        VB_DEFAULT_DEBUG_PORT=${VB_DEBUG_PORT}
        VB_DEFAULT_WINDOW_TITLE="${VB_WINDOW_TITLE}"
    )
    # Only the host driver uses this quantum. Keep generated guest objects
    # identical when comparing host-service policies in one build tree.
    set_property(SOURCE "${VB_RUNTIME_DIR}/src/main.cpp" APPEND PROPERTY
        COMPILE_DEFINITIONS VBRECOMP_HOST_SERVICE_CYCLES=${VBRECOMP_HOST_SERVICE_CYCLES})
    set_property(SOURCE "${VB_RUNTIME_DIR}/src/savestate.cpp" APPEND PROPERTY
        COMPILE_DEFINITIONS VB_VERSIONED_HISTORY=$<BOOL:${VBRECOMP_VERSIONED_HISTORY}>)
    # Drawing policy does not affect generated CPU objects or their headers.
    set_property(SOURCE "${VB_RUNTIME_DIR}/src/vip.c" "${VB_RUNTIME_DIR}/src/viewport.c" APPEND PROPERTY
        COMPILE_DEFINITIONS VB_DEFER_NATIVE_DRAW=$<BOOL:${VBRECOMP_DEFER_NATIVE_DRAW}>
        VB_VERSIONED_CAPTURE=$<BOOL:${VBRECOMP_VERSIONED_CAPTURE}>)
    set_property(SOURCE "${VB_RUNTIME_DIR}/src/vip.c" APPEND PROPERTY
        COMPILE_DEFINITIONS VB_FRAMEBUFFER_BLOCKS=$<BOOL:${VBRECOMP_FRAMEBUFFER_BLOCKS}>)
    if(VBRECOMP_NETPLAY)
        target_compile_definitions(${TARGET} PRIVATE VB_RUNTIME_HAVE_NETPLAY=1)
        target_link_libraries(${TARGET} PRIVATE recomp_net)
    endif()

    if(VBRECOMP_DEBUG_TOOLS)
        target_compile_definitions(${TARGET} PRIVATE VBRECOMP_DEBUG_TOOLS=1)
        # Opt-in per-instruction CPU-hook ring (cpuhook.c, default OFF).
        # Enables the generated VB_CPUHOOK(cpu) calls for the recomp-vs-
        # oracle divergence/cycle harness. Requires the debug tooling
        # (cpuhook.c is only compiled in this block). Default build is
        # byte-identical in behavior with VBRECOMP_CPUHOOK unset.
        if(VBRECOMP_CPUHOOK)
            target_compile_definitions(${TARGET} PRIVATE VB_CPUHOOK_ENABLE=1)
        endif()
    else()
        # The production host has no instruction-step/breakpoint frontend.
        # Keep device deadlines, budgets and game simulation points intact.
        target_compile_definitions(${TARGET} PRIVATE VBRECOMP_INSTRUCTION_DEBUG=0)
    endif()

    # Warnings — match psxrecomp's discipline.
    if(MSVC)
        target_compile_options(${TARGET} PRIVATE /W4 /permissive- /utf-8)
    else()
        target_compile_options(${TARGET} PRIVATE -Wall -Wextra -Wno-unused-parameter)
    endif()

    # Winsock on Windows; dbghelp lets the watchdog symbolize the main thread's
    # stack on a freeze (StackWalk64 / SymFromAddr). Game-controller support is
    # cross-platform via SDL_GameController (see main.cpp), so no XInput link.
    if(WIN32)
        target_link_libraries(${TARGET} PRIVATE ws2_32 dbghelp shell32)
        # When building with MinGW (the project's primary toolchain),
        # statically link the gcc/stdc++/winpthread runtimes so the
        # release zip ships just vb-runtime.exe + SDL2.dll without
        # the libgcc_s_seh-1 / libstdc++-6 / libwinpthread-1 DLLs.
        if(MINGW)
            target_link_options(${TARGET} PRIVATE
                -static-libgcc -static-libstdc++
                -Wl,-Bstatic,--whole-archive -lwinpthread
                -Wl,--no-whole-archive)
        endif()
    endif()
    if(UNIX)
        find_package(Threads REQUIRED)
        target_link_libraries(${TARGET} PRIVATE Threads::Threads)
    endif()

    # SDL2 for the live window. If unavailable, compile in --headless-only
    # mode so the runtime still builds for TCP-only setups.
    # For MSVC release builds we ship a vendored SDL2 dev pack at
    # runtime/external/SDL2/; on MSYS2/mingw local builds the system
    # find_package finds the toolchain's SDL2 directly. On macOS/Linux use
    # the system/Homebrew SDL2 only — the vendored pack is Windows-shaped
    # (no .dylib/.a) and would shadow the real one.
    if(MSVC AND EXISTS "${VB_RUNTIME_DIR}/external/SDL2/lib/x64/SDL2.lib")
        list(APPEND CMAKE_PREFIX_PATH "${VB_RUNTIME_DIR}/external/SDL2/cmake")
    endif()
    find_package(SDL2 QUIET)
    if(SDL2_FOUND)
        set(_vb_sdl2_libraries ${SDL2_LIBRARIES})
        if(WIN32)
            # vb-runtime provides a normal main() and the shared launcher sets
            # SDL_MAIN_HANDLED. MinGW's SDL2 package also advertises SDL2main;
            # linking that shim would require a nonexistent SDL_main symbol.
            list(FILTER _vb_sdl2_libraries EXCLUDE REGEX "SDL2main")
        endif()
        target_compile_definitions(${TARGET} PRIVATE VB_RUNTIME_HAVE_SDL=1 SDL_MAIN_HANDLED=1)
        target_include_directories(${TARGET} PRIVATE ${SDL2_INCLUDE_DIRS})
        target_link_libraries(${TARGET} PRIVATE ${_vb_sdl2_libraries})
        message(STATUS "${TARGET}: SDL2 ${SDL2_VERSION_STRING} — live window enabled")
    else()
        message(STATUS "${TARGET}: SDL2 not found — TCP-only build")
    endif()
endfunction()
