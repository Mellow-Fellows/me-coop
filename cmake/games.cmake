# Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
# SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
# See LICENSE.md.
set(MECOOP_INPUTS_SHARED
  CMakeLists.txt
  asi/CMakeLists.txt
  asi/core
  cmake
  third_party/LExSDKv2
  third_party/enet
  third_party/miniupnp
  third_party/libsodium)

get_filename_component(mecoop_repo_root "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
file(GLOB mecoop_game_files RELATIVE "${mecoop_repo_root}/asi" "${mecoop_repo_root}/asi/*/game.cmake")
list(SORT mecoop_game_files)
set(MECOOP_GAMES "")
foreach(mecoop_game_file IN LISTS mecoop_game_files)
  get_filename_component(mecoop_game_folder "${mecoop_game_file}" DIRECTORY)
  string(TOUPPER "${mecoop_game_folder}" mecoop_game)
  list(APPEND MECOOP_GAMES "${mecoop_game}")
  set(MECOOP_INPUTS_${mecoop_game} "asi/${mecoop_game_folder}")
endforeach()

function(mecoop_game_inputs game out)
  if(game STREQUAL "shared")
    set(${out} ${MECOOP_INPUTS_SHARED} PARENT_SCOPE)
    return()
  endif()
  if(NOT game IN_LIST MECOOP_GAMES)
    message(FATAL_ERROR "no game ${game} (cmake/games.cmake knows: ${MECOOP_GAMES})")
  endif()
  set(${out} ${MECOOP_INPUTS_SHARED} ${MECOOP_INPUTS_${game}} PARENT_SCOPE)
endfunction()

if(CMAKE_SCRIPT_MODE_FILE STREQUAL CMAKE_CURRENT_LIST_FILE)
  if(GAME STREQUAL "list")
    foreach(game IN LISTS MECOOP_GAMES)
      execute_process(COMMAND "${CMAKE_COMMAND}" -E echo "${game}")
    endforeach()
    return()
  endif()
  if(NOT GAME)
    message(FATAL_ERROR "usage: cmake -DGAME=<${MECOOP_GAMES}|shared|list> -P cmake/games.cmake")
  endif()
  mecoop_game_inputs("${GAME}" inputs)
  foreach(path IN LISTS inputs)
    execute_process(COMMAND "${CMAKE_COMMAND}" -E echo "${path}")
  endforeach()
endif()
