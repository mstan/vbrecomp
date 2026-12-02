include_guard(GLOBAL)
set(VBRECOMP_ROOT "${CMAKE_CURRENT_LIST_DIR}/.." CACHE PATH "vbrecomp checkout")
set(RECOMP_UI_ROOT "${CMAKE_SOURCE_DIR}/recomp-ui" CACHE PATH "recomp-ui checkout")
include("${CMAKE_CURRENT_LIST_DIR}/VbBuildProfile.cmake")

# One title owns one metadata file, original-ROM discovery seeds and hook bodies.
function(vb_add_game)
    file(READ "${CMAKE_CURRENT_SOURCE_DIR}/game-build.json" game)
    foreach(key module id title executable sha256 crc32 region players internal_scale)
        string(JSON ${key} ERROR_VARIABLE error GET "${game}" ${key})
        if(error)
            message(FATAL_ERROR "game-build.json: missing ${key}")
        endif()
    endforeach()
    find_package(Python3 3.11 COMPONENTS Interpreter REQUIRED)
    set(VBRECOMP_GENERATED_DIR "${CMAKE_BINARY_DIR}/generated" CACHE PATH "Generated cartridge code")
    if(NOT VBRECOMP_ROM)
        message(FATAL_ERROR "Supply the original cartridge with -DVBRECOMP_ROM=<path> or tools/build_game.py --rom")
    endif()
    execute_process(COMMAND "${Python3_EXECUTABLE}" "${VBRECOMP_ROOT}/tools/prepare_game.py"
        --game-root "${CMAKE_CURRENT_SOURCE_DIR}" --rom "${VBRECOMP_ROM}" --out "${VBRECOMP_GENERATED_DIR}"
        COMMAND_ERROR_IS_FATAL ANY)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/game-build.json" "${CMAKE_CURRENT_SOURCE_DIR}/${module}.toml"
        "${VBRECOMP_ROM}")
    set(VBRECOMP_GAME "${module}" CACHE STRING "Generated module" FORCE)
    string(JSON netplay ERROR_VARIABLE missing GET "${game}" netplay)
    if(NOT missing)
        set(VBRECOMP_NETPLAY "${netplay}")
    endif()
    option(VBRECOMP_UI "Build the shared desktop launcher" ON)
    if(VBRECOMP_UI)
        set(RECOMP_UI_ENABLE_MODS ON CACHE BOOL "Shared Mods page" FORCE)
        include("${RECOMP_UI_ROOT}/recomp_ui.cmake")
    endif()
    add_subdirectory("${VBRECOMP_ROOT}" "${CMAKE_BINARY_DIR}/vbrecomp")
    set_target_properties(vb-runtime PROPERTIES OUTPUT_NAME "${executable}")
    target_compile_definitions(vb-runtime PRIVATE VB_GAME_ID="${id}" VB_GAME_TITLE="${title}"
        VB_GAME_SHA256="${sha256}" VB_GAME_CRC32=${crc32}u VB_GAME_REGION="${region}"
        VB_GAME_LOCAL_PLAYERS=${players} VB_GAME_DEFAULT_INTERNAL_SCALE=${internal_scale})
    # Runtime mods may provide branch rules in a player build. Only the TCP
    # command that edits those rules belongs to the developer interface.
    string(JSON branch_rules ERROR_VARIABLE missing GET "${game}" branch_rules)
    if(NOT missing AND branch_rules)
        target_compile_definitions(vb-runtime PRIVATE VB_BRANCH_OVERRIDES=1)
    endif()
    foreach(list_key sources identity_sources)
        string(JSON count ERROR_VARIABLE missing LENGTH "${game}" ${list_key})
        if(NOT missing AND count GREATER 0)
            math(EXPR last "${count} - 1")
            foreach(i RANGE 0 ${last})
                string(JSON source GET "${game}" ${list_key} ${i})
                if(list_key STREQUAL "sources")
                    target_sources(vb-runtime PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/${source}")
                endif()
                vb_state_add_identity(vb-runtime "${CMAKE_CURRENT_SOURCE_DIR}/${source}")
            endforeach()
        endif()
    endforeach()
    string(JSON cover GET "${game}" cover)
    get_filename_component(cover_name "${cover}" NAME)
    add_custom_target(vb-game-assets ALL
        COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:vb-runtime>/assets/img"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/${cover}"
            "$<TARGET_FILE_DIR:vb-runtime>/assets/img/${cover_name}"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/assets/NOTICE.md"
            "$<TARGET_FILE_DIR:vb-runtime>/assets/GAME-ART-NOTICE.md" VERBATIM)
    add_dependencies(vb-runtime vb-game-assets)
    file(GLOB mod_manifests CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/mods/*/manifest.toml")
    set(packages)
    foreach(manifest IN LISTS mod_manifests)
        get_filename_component(mod_dir "${manifest}" DIRECTORY)
        get_filename_component(mod_name "${mod_dir}" NAME)
        execute_process(COMMAND "${Python3_EXECUTABLE}" "${VBRECOMP_ROOT}/tools/pack_mod.py"
            "${mod_dir}" --print-name OUTPUT_VARIABLE package_name OUTPUT_STRIP_TRAILING_WHITESPACE
            COMMAND_ERROR_IS_FATAL ANY)
        set(package "${CMAKE_BINARY_DIR}/mod-packages/${package_name}")
        file(GLOB_RECURSE inputs CONFIGURE_DEPENDS "${mod_dir}/*")
        add_custom_command(OUTPUT "${package}"
            COMMAND "${Python3_EXECUTABLE}" "${VBRECOMP_ROOT}/tools/pack_mod.py" "${mod_dir}" "${package}"
                --runtime "$<TARGET_FILE_DIR:vb-runtime>"
            DEPENDS ${inputs} "${VBRECOMP_ROOT}/tools/pack_mod.py" VERBATIM)
        list(APPEND packages "${package}")
    endforeach()
    add_custom_target(vb-game-mods ALL DEPENDS ${packages})
endfunction()
