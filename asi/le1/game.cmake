# Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
# SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
# See LICENSE.md.
set(d "${CMAKE_CURRENT_LIST_DIR}")

mecoop_lesdk(EXCLUDE_REGEX "PlotManagerDLC_" OVERLAY_SCRIPT "${d}/sdk-overlay.cmake")

add_library(MECoopCommon-LE1 STATIC ${d}/common/engine.cpp)
target_include_directories(MECoopCommon-LE1 PUBLIC "${d}")
target_compile_definitions(MECoopCommon-LE1 PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE _CRT_SECURE_NO_WARNINGS)
target_compile_options(MECoopCommon-LE1 PRIVATE /utf-8 /W4)
target_link_libraries(MECoopCommon-LE1 PUBLIC MECoopCore-LE1)

mecoop_asi(MECoopLoader ${d}/loader/loader.cpp ${MECOOP_CORE_LOADER_SOURCES})
target_link_libraries(MECoopLoader-LE1 PRIVATE MECoopCommon-LE1)
mecoop_version_resource(MECoopLoader "${d}/common/version.rc" "ME-Coop loader: co-op for Mass Effect Legendary Edition")

flash_movie(overlay "${MECOOP_CORE_OVERLAY_SCRIPT}"
  FONTS "BioMass=gfxfontlib.swf:$BioMass" "Myriad=gfxfontlib.swf:$Myriad"
  IMAGES "MellowFellowsMark=${MECOOP_CORE_DIR}/ui/overlay/mellow-fellows-mark.svg")
draw_list(Mark "${MECOOP_CORE_DIR}/ui/overlay/mellow-fellows-mark.svg")

mecoop_module(MECoopMod ${d}/mod/mod.cpp ${d}/mod/agree_game.cpp ${d}/mod/agree_box.cpp ${d}/mod/partyselect.cpp ${d}/mod/pickline.cpp ${d}/mod/screens.cpp ${d}/mod/inventory.cpp ${d}/mod/loot.cpp ${d}/mod/hacks.cpp ${d}/mod/shop.cpp ${d}/mod/specialization.cpp ${d}/mod/journal.cpp ${d}/mod/codex.cpp ${d}/mod/areamap.cpp ${d}/mod/readscreen.cpp ${d}/mod/slotcatch.cpp ${d}/mod/blockbox.cpp ${d}/mod/crash.cpp ${d}/mod/savescan.cpp ${d}/mod/hud_slots.cpp ${d}/mod/partnerstatus.cpp ${d}/mod/hotbar.cpp ${d}/mod/menu_lock.cpp ${d}/mod/useprompt.cpp ${d}/mod/progression.cpp ${d}/mod/bag.cpp ${d}/mod/gear.cpp ${d}/mod/companion_input.cpp ${d}/mod/medigel.cpp ${d}/mod/casts.cpp ${d}/mod/shots.cpp ${d}/mod/stepgame.cpp ${d}/mod/statuses.cpp ${d}/mod/grenades.cpp ${d}/mod/cover.cpp ${d}/mod/playeraim.cpp ${d}/mod/net.cpp ${d}/mod/overlay.cpp ${d}/mod/gameoverlay.cpp ${d}/mod/kismet_reach.cpp ${d}/mod/conversation.cpp ${d}/mod/placeable.cpp ${d}/mod/doorfollow.cpp ${d}/mod/ownsteps.cpp ${d}/mod/travel.cpp ${d}/mod/galaxy.cpp ${d}/mod/mako.cpp ${d}/mod/physobj.cpp ${d}/mod/uilock.cpp ${d}/mod/focus.cpp ${d}/mod/kismetbox.cpp ${d}/mod/tutorial.cpp ${d}/mod/tutorialbox.cpp ${d}/mod/profileread.cpp ${d}/mod/msgbox.cpp ${d}/mod/pointing.cpp ${d}/mod/minigame.cpp ${d}/mod/impact.cpp ${d}/mod/hackwatch.cpp ${d}/mod/boxlook_game.cpp ${d}/mod/menukey.cpp ${d}/mod/heldleave.cpp ${d}/mod/menusound.cpp ${d}/mod/soundprobe.cpp ${d}/mod/probes.cpp ${d}/mod/knockwatch.cpp ${d}/mod/knockrecord.cpp ${d}/mod/crouchcam.cpp ${d}/mod/aicosmetics.cpp ${d}/mod/slider.cpp ${d}/mod/partnerhover.cpp ${d}/mod/movie.cpp ${d}/mod/gfx_seam.cpp ${d}/mod/menu.cpp ${d}/mod/notice.cpp ${d}/mod/optionspage.cpp ${d}/mod/mirror.cpp ${d}/mod/animbranch.cpp
${d}/mod/loadscreen.cpp ${d}/mod/storygame.cpp ${MECOOP_CORE_NET_SOURCES} ${MECOOP_CORE_UI_SOURCES} ${MECOOP_CORE_LOCKSTEP_SOURCES} ${MECOOP_CORE_SYNC_SOURCES} ${MECOOP_CORE_AGREE_SOURCES} ${d}/mod/recorder_items.cpp ${d}/mod/lockstep_items.cpp ${d}/mod/stepclasses.cpp ${d}/mod/text.cpp ${MECOOP_CORE_OVERLAY_SOURCES} ${d}/mod/ui/mark.cpp "${MECOOP_GAME_BUILD_DIR}/ui/Mark_draw.inc")
target_include_directories(MECoopMod-LE1 PRIVATE "${LESDK_ROOT}/External" "${MECOOP_GAME_BUILD_DIR}/ui")
target_compile_definitions(MECoopMod-LE1 PRIVATE MECOOP_MOD_VERSION="${MECOOP_MOD_VERSION}")
mecoop_build_id(MECoopMod-LE1)
target_link_libraries(MECoopMod-LE1 PRIVATE enet miniupnpc sodium shell32 bcrypt iphlpapi)
mecoop_version_resource(MECoopMod "${d}/common/version.rc" "ME-Coop mod: co-op for Mass Effect Legendary Edition")
