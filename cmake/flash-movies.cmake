# Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
# SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
# See LICENSE.md.
set(FFDEC_VERSION 26.4.0)
set(FFDEC_JAR_SHA256 80f8ced0bfde98b434c28e9807e91fe5558255b2f712051a0e65221519bd392a)
set(FFDEC_JAR "$ENV{HOME}/.local/share/ffdec/${FFDEC_VERSION}/app/ffdec.jar" CACHE FILEPATH "JPEXS FFDec ${FFDEC_VERSION} (ffdec.jar)")

find_program(JAVA_EXECUTABLE java REQUIRED)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
if(NOT EXISTS "${FFDEC_JAR}")
  message(FATAL_ERROR "FFDec ${FFDEC_VERSION} not found at ${FFDEC_JAR}: unpack ffdec_${FFDEC_VERSION}.zip "
                      "(github.com/jindrapetrik/jpexs-decompiler releases) there, or set -DFFDEC_JAR=")
endif()
file(SHA256 "${FFDEC_JAR}" ffdec_hash)
if(NOT ffdec_hash STREQUAL FFDEC_JAR_SHA256)
  message(FATAL_ERROR "${FFDEC_JAR} is not FFDec ${FFDEC_VERSION} (sha256 ${ffdec_hash})")
endif()

function(mecoop_movie_paths)
  if(NOT MECOOP_GAME_BUILD_DIR)
    message(FATAL_ERROR "flash_movie/draw_list outside a game's game.cmake")
  endif()
  set(ui "${MECOOP_GAME_BUILD_DIR}/ui" PARENT_SCOPE)
  set(tool "${MECOOP_CORE_DIR}/ui/overlay/movie.py" PARENT_SCOPE)
endfunction()

function(flash_movie name script)
  cmake_parse_arguments(PARSE_ARGV 2 arg "" "" "FONTS;IMAGES")
  mecoop_movie_paths()
  set(out "${ui}/${name}.inc")
  set(font_args)
  foreach(font IN LISTS arg_FONTS)
    list(APPEND font_args --font "${font}")
  endforeach()
  set(image_args)
  set(image_files)
  foreach(image IN LISTS arg_IMAGES)
    string(REGEX REPLACE "^[^=]*=" "" file "${image}")
    list(APPEND image_args --image "${image}")
    list(APPEND image_files "${file}")
  endforeach()
  add_custom_command(
    OUTPUT "${out}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${ui}"
    COMMAND Python3::Interpreter "${tool}" --ffdec "${FFDEC_JAR}"
            --script "${script}" --palette "${MECOOP_CORE_DIR}/ui/palette.hpp" --game-palette "${MECOOP_GAME_DIR}/game/palette.hpp" --out "${out}" --swf "${ui}/${name}.swf" ${font_args} ${image_args}
    DEPENDS "${tool}" "${script}" "${MECOOP_CORE_DIR}/ui/palette.hpp" "${MECOOP_GAME_DIR}/game/palette.hpp" ${image_files}
    COMMENT "Flash movie ${name} (FFDec)"
    VERBATIM)
  set_property(GLOBAL APPEND PROPERTY MECOOP_FLASH_MOVIES "${out}")
endfunction()

function(draw_list name svg)
  mecoop_movie_paths()
  set(out "${ui}/${name}_draw.inc")
  add_custom_command(
    OUTPUT "${out}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${ui}"
    COMMAND Python3::Interpreter -B "${tool}" --draw-list "${name}=${svg}" --out "${out}"
    DEPENDS "${tool}" "${svg}"
    COMMENT "Drawing commands ${name} (${svg})"
    VERBATIM)
endfunction()
