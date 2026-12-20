# Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
# SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
# See LICENSE.md.
function(add_asi name)
  add_library(${name} SHARED ${ARGN})
  set_target_properties(${name} PROPERTIES SUFFIX ".asi" PREFIX "")
  set_target_properties(${name} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/asi")
  target_compile_definitions(${name} PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE _CRT_SECURE_NO_WARNINGS)
  target_compile_options(${name} PRIVATE "$<$<COMPILE_LANGUAGE:C,CXX>:/utf-8;/W4;-Wno-writable-strings>")
endfunction()

function(add_module name)
  add_library(${name} SHARED ${ARGN})
  set_target_properties(${name} PROPERTIES SUFFIX ".dll" PREFIX "")
  set_target_properties(${name} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/asi")
  target_compile_definitions(${name} PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE _CRT_SECURE_NO_WARNINGS)
  target_compile_options(${name} PRIVATE "$<$<COMPILE_LANGUAGE:C,CXX>:/utf-8;/W4>")
  target_link_libraries(${name} PRIVATE MECoopCommon)
endfunction()

function(add_version_resource name description)
  get_target_property(suffix ${name} SUFFIX)
  set(flags 0x0)
  if(MECOOP_MOD_VERSION MATCHES "-")
    set(flags 0x2)
  endif()
  target_sources(${name} PRIVATE "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/le1/common/version.rc")
  target_compile_definitions(${name} PRIVATE
    "$<$<COMPILE_LANGUAGE:RC>:MECOOP_RC_MAJOR=${PROJECT_VERSION_MAJOR};MECOOP_RC_MINOR=${PROJECT_VERSION_MINOR}>"
    "$<$<COMPILE_LANGUAGE:RC>:MECOOP_RC_PATCH=${PROJECT_VERSION_PATCH};MECOOP_RC_FLAGS=${flags}>"
    "$<$<COMPILE_LANGUAGE:RC>:MECOOP_RC_VERSION=\"${MECOOP_MOD_VERSION}\";MECOOP_RC_DESCRIPTION=\"${description}\">"
    "$<$<COMPILE_LANGUAGE:RC>:MECOOP_RC_NAME=\"${name}\";MECOOP_RC_FILENAME=\"${name}${suffix}\">")
endfunction()

add_library(MECoopCommon STATIC le1/common/log.cpp le1/common/engine.cpp le1/common/reflect.cpp)
target_include_directories(MECoopCommon PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/le1")
target_compile_definitions(MECoopCommon PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE _CRT_SECURE_NO_WARNINGS)
target_compile_options(MECoopCommon PRIVATE /utf-8 /W4)
target_link_libraries(MECoopCommon PUBLIC LESDK-LE1)

add_asi(MECoopLoader le1/loader/loader.cpp le1/loader/log_writer.cpp)
target_link_libraries(MECoopLoader PRIVATE MECoopCommon)
add_version_resource(MECoopLoader "ME-Coop loader: co-op for Mass Effect Legendary Edition")

include("${CMAKE_SOURCE_DIR}/cmake/flash-movies.cmake")
flash_movie(overlay "${CMAKE_CURRENT_SOURCE_DIR}/le1/mod/ui/overlay.as"
            IMAGES "MellowFellowsMark=${CMAKE_CURRENT_SOURCE_DIR}/le1/mod/ui/mellow-fellows-mark.svg")
draw_list(Mark "${CMAKE_CURRENT_SOURCE_DIR}/le1/mod/ui/mellow-fellows-mark.svg")

add_module(MECoopMod le1/mod/mod.cpp le1/mod/agree.cpp le1/mod/partyselect.cpp le1/mod/pickline.cpp le1/mod/moviedraw.cpp le1/mod/padicon.cpp le1/mod/screens.cpp le1/mod/inventory.cpp le1/mod/loot.cpp le1/mod/hacks.cpp le1/mod/shop.cpp le1/mod/specialization.cpp le1/mod/journal.cpp le1/mod/codex.cpp le1/mod/areamap.cpp le1/mod/readscreen.cpp le1/mod/slotcatch.cpp le1/mod/blockbox.cpp le1/mod/collect.cpp le1/mod/crash.cpp le1/mod/levelstate.cpp le1/mod/hud_slots.cpp le1/mod/partnerstatus.cpp le1/mod/hotbar.cpp le1/mod/menu_lock.cpp le1/mod/useprompt.cpp le1/mod/progression.cpp le1/mod/bag.cpp le1/mod/gear.cpp le1/mod/companion_input.cpp le1/mod/medigel.cpp le1/mod/casts.cpp le1/mod/shots.cpp le1/mod/statuses.cpp le1/mod/grenades.cpp le1/mod/cover.cpp le1/mod/playeraim.cpp le1/mod/net.cpp le1/mod/overlay.cpp le1/mod/gameoverlay.cpp le1/mod/kismet.cpp le1/mod/conversation.cpp le1/mod/placeable.cpp le1/mod/doorfollow.cpp le1/mod/travel.cpp le1/mod/galaxy.cpp le1/mod/mako.cpp le1/mod/physobj.cpp le1/mod/uilock.cpp le1/mod/focus.cpp le1/mod/kismetbox.cpp le1/mod/tutorial.cpp le1/mod/profileread.cpp le1/mod/msgbox.cpp le1/mod/pointing.cpp le1/mod/minigame.cpp le1/mod/impact.cpp le1/mod/hackwatch.cpp le1/mod/wheellook.cpp le1/mod/boxlook.cpp le1/mod/menusound.cpp le1/mod/soundprobe.cpp le1/mod/probes.cpp le1/mod/crouchcam.cpp le1/mod/aicosmetics.cpp le1/mod/slider.cpp le1/mod/hoverglow.cpp le1/mod/partnerhover.cpp le1/mod/pointerimage.cpp le1/mod/movie.cpp le1/mod/matinee.cpp le1/mod/counters.cpp le1/mod/game_build.cpp le1/mod/flash.cpp le1/mod/menu.cpp le1/mod/notice.cpp le1/mod/optionspage.cpp le1/mod/names.cpp le1/mod/mirror.cpp le1/mod/animbranch.cpp
  le1/mod/loadscreen.cpp le1/mod/lockstep.cpp le1/mod/netsim.cpp le1/mod/reach.cpp le1/mod/joincode.cpp le1/mod/partner.cpp le1/mod/seal.cpp le1/mod/recorder.cpp le1/mod/version.cpp le1/mod/text.cpp le1/mod/ui/movies.cpp "${CMAKE_BINARY_DIR}/ui/overlay.inc" "${CMAKE_BINARY_DIR}/ui/Mark_draw.inc")
target_include_directories(MECoopMod PRIVATE "${LESDK_ROOT}/External" "${CMAKE_BINARY_DIR}/ui")
target_compile_definitions(MECoopMod PRIVATE MECOOP_MOD_VERSION="${MECOOP_MOD_VERSION}")
set(MECOOP_BUILD_ID "" CACHE STRING "The build id's text instead of the inputs' hash (ADR 0042)")
set(mecoop_build_id_dir "${CMAKE_BINARY_DIR}/build_id")
add_custom_target(MECoopBuildId
  COMMAND "${CMAKE_COMMAND}" "-DSOURCE_DIR=${CMAKE_SOURCE_DIR}" "-DOUT=${mecoop_build_id_dir}/build_id.hpp" "-DOVERRIDE=${MECOOP_BUILD_ID}" -DGAME=LE1
          -P "${CMAKE_SOURCE_DIR}/cmake/build-id.cmake"
  BYPRODUCTS "${mecoop_build_id_dir}/build_id.hpp"
  COMMENT "The build id"
  VERBATIM)
add_dependencies(MECoopMod MECoopBuildId)
target_include_directories(MECoopMod PRIVATE "${mecoop_build_id_dir}")
target_link_libraries(MECoopMod PRIVATE enet miniupnpc sodium shell32 bcrypt iphlpapi)
add_version_resource(MECoopMod "ME-Coop mod: co-op for Mass Effect Legendary Edition")

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/dev/le1/CMakeLists.txt")
  add_subdirectory(dev/le1)
endif()
