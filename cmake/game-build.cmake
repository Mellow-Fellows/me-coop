# Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
# SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
# See LICENSE.md.
include("${CMAKE_CURRENT_LIST_DIR}/lesdk-clang-overlay.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/flash-movies.cmake")

set(MECOOP_BUILD_GAMES "" CACHE STRING "The games to build (empty: every asi/<game>/game.cmake)")

function(mecoop_check_core)
  set(core "${CMAKE_SOURCE_DIR}/asi/core")
  if(NOT IS_DIRECTORY "${core}")
    return()
  endif()
  file(GLOB_RECURSE core_files CONFIGURE_DEPENDS "${core}/*")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${core_files})
  foreach(f IN LISTS core_files)
    if(f MATCHES "/CLAUDE\\.md$")
      continue()
    endif()
    file(STRINGS "${f}" hits REGEX "SDK_TARGET_|SPI_GAME_|[\"<>/\\.][lL][eE][0-9]([\"/\\>]|$)|#[ \t]*include[ \t]*[\"<](common|mod|loader)/")
    if(hits)
      list(GET hits 0 hit)
      message(FATAL_ERROR "asi/core/ names a game (the core calls a per-game seam instead) in ${f}:\n  ${hit}")
    endif()
  endforeach()
endfunction()

function(mecoop_add_game game)
  string(TOLOWER "${game}" MECOOP_GAME_FOLDER)
  set(MECOOP_GAME "${game}")
  set(MECOOP_GAME_DIR "${CMAKE_SOURCE_DIR}/asi/${MECOOP_GAME_FOLDER}")
  set(MECOOP_GAME_BUILD_DIR "${CMAKE_BINARY_DIR}/${MECOOP_GAME_FOLDER}")
  set(MECOOP_GAME_OUTPUT_DIR "${CMAKE_BINARY_DIR}/asi/${MECOOP_GAME_FOLDER}")
  set(MECOOP_CORE_DIR "${CMAKE_SOURCE_DIR}/asi/core")
  set(MECOOP_CORE_LOADER_SOURCES "${MECOOP_CORE_DIR}/loader/modules.cpp" "${MECOOP_CORE_DIR}/loader/log_writer.cpp" "${MECOOP_CORE_DIR}/loader/story_hooks.cpp" "${MECOOP_CORE_DIR}/loader/import_slot.cpp" "${MECOOP_CORE_DIR}/loader/cursor.cpp" "${MECOOP_CORE_DIR}/loader/main_thread.cpp"
      "${MECOOP_CORE_DIR}/loader/stacks.cpp" "${MECOOP_CORE_DIR}/loader/watchdog.cpp")
  set(MECOOP_CORE_NET_SOURCES "${MECOOP_CORE_DIR}/net/joincode.cpp" "${MECOOP_CORE_DIR}/net/link.cpp" "${MECOOP_CORE_DIR}/net/netsim.cpp" "${MECOOP_CORE_DIR}/net/seal.cpp"
      "${MECOOP_CORE_DIR}/net/reach.cpp" "${MECOOP_CORE_DIR}/net/partner.cpp" "${MECOOP_CORE_DIR}/net/address.cpp" "${MECOOP_CORE_DIR}/net/signs.cpp"
      "${MECOOP_CORE_DIR}/session/players.cpp" "${MECOOP_CORE_DIR}/session/loss.cpp" "${MECOOP_CORE_DIR}/session/copies.cpp"
      "${MECOOP_CORE_DIR}/session/heartbeat.cpp" "${MECOOP_CORE_DIR}/session/loading.cpp" "${MECOOP_CORE_DIR}/session/inbox.cpp"
      "${MECOOP_CORE_DIR}/session/outbox.cpp" "${MECOOP_CORE_DIR}/session/handshake.cpp" "${MECOOP_CORE_DIR}/session/silence.cpp"
        "${MECOOP_CORE_DIR}/session/host_saves.cpp" "${MECOOP_CORE_DIR}/session/roster.cpp" "${MECOOP_CORE_DIR}/session/names.cpp" "${MECOOP_CORE_DIR}/session/last_session.cpp" "${MECOOP_CORE_DIR}/session/modoptions.cpp" "${MECOOP_CORE_DIR}/ui/text.cpp"
      "${MECOOP_CORE_DIR}/session/version.cpp" "${MECOOP_CORE_DIR}/session/game_build.cpp")
  set(MECOOP_CORE_LOCKSTEP_SOURCES "${MECOOP_CORE_DIR}/lockstep/engine_check.cpp" "${MECOOP_CORE_DIR}/base/counters.cpp")
  set(MECOOP_CORE_SYNC_SOURCES "${MECOOP_CORE_DIR}/lockstep/kismet.cpp" "${MECOOP_CORE_DIR}/lockstep/recorder.cpp" "${MECOOP_CORE_DIR}/lockstep/lockstep.cpp"
      "${MECOOP_CORE_DIR}/lockstep/collect.cpp" "${MECOOP_CORE_DIR}/lockstep/matinee.cpp" "${MECOOP_CORE_DIR}/lockstep/stephooks.cpp" "${MECOOP_CORE_DIR}/lockstep/way.cpp"
      "${MECOOP_CORE_DIR}/lockstep/ladder.cpp" "${MECOOP_CORE_DIR}/lockstep/brake.cpp" "${MECOOP_CORE_DIR}/lockstep/screens.cpp" "${MECOOP_CORE_DIR}/lockstep/check.cpp"
      "${MECOOP_CORE_DIR}/lockstep/check_items.cpp" "${MECOOP_CORE_DIR}/lockstep/movers.cpp" "${MECOOP_CORE_DIR}/lockstep/riders.cpp" "${MECOOP_CORE_DIR}/lockstep/staged.cpp" "${MECOOP_CORE_DIR}/lockstep/levelstate.cpp" "${MECOOP_CORE_DIR}/lockstep/conversation.cpp")
  set(MECOOP_CORE_AGREE_SOURCES "${MECOOP_CORE_DIR}/session/agree.cpp" "${MECOOP_CORE_DIR}/session/agree_talk.cpp"
    "${MECOOP_CORE_DIR}/session/agree_box.cpp" "${MECOOP_CORE_DIR}/ui/wheellook.cpp" "${MECOOP_CORE_DIR}/ui/boxlook.cpp" "${MECOOP_CORE_DIR}/ui/moviedraw.cpp")
  set(MECOOP_CORE_OVERLAY_SCRIPT "${MECOOP_CORE_DIR}/ui/overlay/overlay.as")
  set(MECOOP_CORE_OVERLAY_SOURCES "${MECOOP_CORE_DIR}/ui/overlay/movies.cpp" "${MECOOP_GAME_BUILD_DIR}/ui/overlay.inc")
  set(MECOOP_CORE_UI_SOURCES "${MECOOP_CORE_DIR}/ui/gfx.cpp" "${MECOOP_CORE_DIR}/ui/biosf.cpp"
      "${MECOOP_CORE_DIR}/ui/cards.cpp" "${MECOOP_CORE_DIR}/ui/lobby.cpp" "${MECOOP_CORE_DIR}/ui/clipboard.cpp" "${MECOOP_CORE_DIR}/ui/padicon.cpp" "${MECOOP_CORE_DIR}/ui/notice.cpp" "${MECOOP_CORE_DIR}/ui/link_notice.cpp"
      "${MECOOP_CORE_DIR}/ui/menu_stream.cpp" "${MECOOP_CORE_DIR}/ui/shared_screens.cpp" "${MECOOP_CORE_DIR}/ui/place.cpp" "${MECOOP_CORE_DIR}/ui/pointers.cpp" "${MECOOP_CORE_DIR}/ui/pointerimage.cpp" "${MECOOP_CORE_DIR}/ui/owncolour.cpp" "${MECOOP_CORE_DIR}/ui/hoverglow.cpp")
  message(STATUS "Game ${game}: ${MECOOP_GAME_DIR}/game.cmake → ${MECOOP_GAME_OUTPUT_DIR}")
  include("${MECOOP_GAME_DIR}/game.cmake")
  if(EXISTS "${CMAKE_SOURCE_DIR}/asi/dev/${MECOOP_GAME_FOLDER}/CMakeLists.txt")
    add_subdirectory("${CMAKE_SOURCE_DIR}/asi/dev/${MECOOP_GAME_FOLDER}" "${MECOOP_GAME_BUILD_DIR}/dev")
  endif()
endfunction()

function(mecoop_lesdk)
  cmake_parse_arguments(arg "" "EXCLUDE_REGEX;OVERLAY_SCRIPT" "" ${ARGN})
  set(sdk "LESDK-${MECOOP_GAME}")
  file(GLOB sources "${LESDK_SRC}/${MECOOP_GAME}/*.cpp")
  if(arg_EXCLUDE_REGEX)
    list(FILTER sources EXCLUDE REGEX "${arg_EXCLUDE_REGEX}")
  endif()
  add_library(${sdk} STATIC ${sources} "${LESDK_SRC}/Common/Common.cpp" "${LESDK_SRC}/Init.cpp")
  target_compile_definitions(${sdk} PUBLIC SDK_TARGET_${MECOOP_GAME} PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX)
  set(overlay "${MECOOP_GAME_BUILD_DIR}/lesdk-overlay")
  lesdk_make_clang_overlay("${LESDK_ROOT}/Src" "${overlay}")
  if(arg_OVERLAY_SCRIPT)
    set(sdk_src_dir "${LESDK_ROOT}/Src")
    set(overlay_dir "${overlay}")
    include("${arg_OVERLAY_SCRIPT}")
  endif()
  set(MECOOP_LESDK_OVERLAY_${MECOOP_GAME} "${overlay}" CACHE INTERNAL "LESDK-${MECOOP_GAME}'s clang overlay")
  target_include_directories(${sdk} SYSTEM PUBLIC "${overlay}" "${LESDK_ROOT}/Src" "${LESDK_ROOT}/External")
  target_compile_options(${sdk}
    PUBLIC /permissive /Zc:__cplusplus -fdelayed-template-parsing -Wno-delayed-template-parsing-in-cxx20
    PRIVATE /bigobj /utf-8 -w)
  set(forward "${MECOOP_GAME_BUILD_DIR}/pch-forward")
  file(RELATIVE_PATH forward_rel "${CMAKE_BINARY_DIR}" "${forward}/mecoop-pch")
  file(RELATIVE_PATH up "${forward}/mecoop-pch" "${CMAKE_BINARY_DIR}")
  string(REGEX REPLACE "/$" "" up "${up}")
  file(RELATIVE_PATH check_rel "${CMAKE_SOURCE_DIR}" "${MECOOP_CORE_DIR}/base/sdk_check.hpp")
  file(RELATIVE_PATH lesdk_src_rel "${CMAKE_SOURCE_DIR}" "${LESDK_SRC}")
  file(CONFIGURE OUTPUT "${forward}/mecoop-pch/sdk_check.hpp" @ONLY
    CONTENT "// Written by cmake/game-build.cmake: the precompiled header's first part, by a checkout-independent path.\n#include \"${up}/mecoop-src/${check_rel}\"\n")
  file(CONFIGURE OUTPUT "${forward}/mecoop-pch/_Global.pch.hpp" @ONLY
    CONTENT "// Written by cmake/game-build.cmake: the precompiled header's second part, by a checkout-independent path.\n#include \"${up}/mecoop-src/${lesdk_src_rel}/_Global.pch.hpp\"\n")
  target_include_directories(${sdk} SYSTEM PUBLIC "${forward}")
  foreach(map "${forward_rel}/${up}/mecoop-src=/mecoop" "${forward}/mecoop-pch/${up}/mecoop-src=/mecoop")
    target_compile_options(${sdk} PUBLIC "SHELL:-Xclang -fdebug-prefix-map=${map}" "SHELL:-Xclang -fmacro-prefix-map=${map}")
  endforeach()
  target_precompile_headers(${sdk} PUBLIC "<mecoop-pch/sdk_check.hpp>" "<mecoop-pch/_Global.pch.hpp>")
  mecoop_core()
endfunction()

function(mecoop_core)
  set(target "MECoopCore-${MECOOP_GAME}")
  add_library(${target} STATIC "${MECOOP_CORE_DIR}/base/log.cpp" "${MECOOP_CORE_DIR}/base/engine.cpp" "${MECOOP_CORE_DIR}/base/reflect.cpp")
  target_include_directories(${target} PUBLIC "${CMAKE_SOURCE_DIR}/asi" PRIVATE "${MECOOP_GAME_DIR}")
  target_compile_definitions(${target} PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE _CRT_SECURE_NO_WARNINGS)
  target_compile_options(${target} PRIVATE /utf-8 /W4)
  target_link_libraries(${target} PUBLIC LESDK-${MECOOP_GAME})
endfunction()

function(mecoop_asi name)
  set(target "${name}-${MECOOP_GAME}")
  add_library(${target} SHARED ${ARGN})
  set_target_properties(${target} PROPERTIES OUTPUT_NAME "${name}" SUFFIX ".asi" PREFIX ""
                        RUNTIME_OUTPUT_DIRECTORY "${MECOOP_GAME_OUTPUT_DIR}" ARCHIVE_OUTPUT_DIRECTORY "${MECOOP_GAME_BUILD_DIR}")
  target_compile_definitions(${target} PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE _CRT_SECURE_NO_WARNINGS)
  target_compile_options(${target} PRIVATE "$<$<COMPILE_LANGUAGE:C,CXX>:/utf-8;/W4;-Wno-writable-strings>")
endfunction()

function(mecoop_module name)
  set(target "${name}-${MECOOP_GAME}")
  add_library(${target} SHARED ${ARGN})
  set_target_properties(${target} PROPERTIES OUTPUT_NAME "${name}" SUFFIX ".dll" PREFIX ""
                        RUNTIME_OUTPUT_DIRECTORY "${MECOOP_GAME_OUTPUT_DIR}" ARCHIVE_OUTPUT_DIRECTORY "${MECOOP_GAME_BUILD_DIR}")
  target_compile_definitions(${target} PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE _CRT_SECURE_NO_WARNINGS)
  target_compile_options(${target} PRIVATE "$<$<COMPILE_LANGUAGE:C,CXX>:/utf-8;/W4>")
  target_link_libraries(${target} PRIVATE MECoopCommon-${MECOOP_GAME})
endfunction()

function(mecoop_version_resource name rc description)
  set(target "${name}-${MECOOP_GAME}")
  get_target_property(suffix ${target} SUFFIX)
  set(flags 0x0)
  if(MECOOP_MOD_VERSION MATCHES "-")
    set(flags 0x2)
  endif()
  target_sources(${target} PRIVATE "${rc}")
  target_compile_definitions(${target} PRIVATE
    "$<$<COMPILE_LANGUAGE:RC>:MECOOP_RC_MAJOR=${PROJECT_VERSION_MAJOR};MECOOP_RC_MINOR=${PROJECT_VERSION_MINOR}>"
    "$<$<COMPILE_LANGUAGE:RC>:MECOOP_RC_PATCH=${PROJECT_VERSION_PATCH};MECOOP_RC_FLAGS=${flags}>"
    "$<$<COMPILE_LANGUAGE:RC>:MECOOP_RC_VERSION=\"${MECOOP_MOD_VERSION}\";MECOOP_RC_DESCRIPTION=\"${description}\">"
    "$<$<COMPILE_LANGUAGE:RC>:MECOOP_RC_NAME=\"${name}\";MECOOP_RC_FILENAME=\"${name}${suffix}\">")
endfunction()

set(MECOOP_BUILD_ID "" CACHE STRING "The build id's text instead of the inputs' hash")
function(mecoop_build_id target)
  set(dir "${MECOOP_GAME_BUILD_DIR}/build_id")
  add_custom_target(MECoopBuildId-${MECOOP_GAME}
    COMMAND "${CMAKE_COMMAND}" "-DSOURCE_DIR=${CMAKE_SOURCE_DIR}" "-DOUT=${dir}/build_id.hpp" "-DOVERRIDE=${MECOOP_BUILD_ID}"
            "-DGAME=${MECOOP_GAME}" -P "${CMAKE_SOURCE_DIR}/cmake/build-id.cmake"
    BYPRODUCTS "${dir}/build_id.hpp"
    COMMENT "The build id (${MECOOP_GAME})"
    VERBATIM)
  add_dependencies(${target} MECoopBuildId-${MECOOP_GAME})
  target_include_directories(${target} PRIVATE "${dir}")
endfunction()
