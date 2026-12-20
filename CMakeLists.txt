# Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
# SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
# See LICENSE.md.
cmake_minimum_required(VERSION 3.27)
if(NOT DEFINED CMAKE_BUILD_TYPE AND NOT DEFINED ENV{CMAKE_BUILD_TYPE})
  set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "")
endif()
project(MECoop VERSION 1.0.0 LANGUAGES C CXX RC)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")

if(NOT CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
  message(FATAL_ERROR "Build with clang-cl: -DCMAKE_TOOLCHAIN_FILE=cmake/clang-cl-xwin.cmake")
endif()
include(cmake/reproducible.cmake)
include(cmake/compiler-cache.cmake)

set(MECOOP_MOD_VERSION "${MECOOP_VERSION}")
unset(MECOOP_VERSION CACHE)
if(NOT MECOOP_MOD_VERSION)
  set(MECOOP_MOD_VERSION "${PROJECT_VERSION}-dev")
endif()
string(REPLACE "." "\\." project_version_re "${PROJECT_VERSION}")
if(NOT MECOOP_MOD_VERSION MATCHES "^${project_version_re}(-[0-9A-Za-z-]+(\\.[0-9A-Za-z-]+)*)?$")
  message(FATAL_ERROR "MECOOP_VERSION '${MECOOP_MOD_VERSION}' is neither ${PROJECT_VERSION} nor ${PROJECT_VERSION}-<pre-release>")
endif()
file(CONFIGURE OUTPUT "${CMAKE_BINARY_DIR}/version.txt" CONTENT "@MECOOP_MOD_VERSION@\n" @ONLY)
message(STATUS "MECoopMod version ${MECOOP_MOD_VERSION}")

set(LESDK_ROOT "${CMAKE_SOURCE_DIR}/third_party/LExSDKv2")
set(LESDK_SRC "${LESDK_ROOT}/Src/LESDK")

file(GLOB LESDK_LE1_SOURCES "${LESDK_SRC}/LE1/*.cpp")
list(FILTER LESDK_LE1_SOURCES EXCLUDE REGEX "PlotManagerDLC_")

add_library(LESDK-LE1 STATIC
  ${LESDK_LE1_SOURCES}
  "${LESDK_SRC}/Common/Common.cpp"
  "${LESDK_SRC}/Init.cpp")
target_compile_definitions(LESDK-LE1
  PUBLIC SDK_TARGET_LE1
  PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX)
include(cmake/lesdk-clang-overlay.cmake)
set(LESDK_OVERLAY "${CMAKE_BINARY_DIR}/lesdk-overlay")
lesdk_make_clang_overlay("${LESDK_ROOT}/Src" "${LESDK_OVERLAY}")

target_include_directories(LESDK-LE1 SYSTEM PUBLIC
  "${LESDK_OVERLAY}" "${LESDK_ROOT}/Src" "${LESDK_ROOT}/External")
target_compile_options(LESDK-LE1
  PUBLIC /permissive /Zc:__cplusplus -fdelayed-template-parsing -Wno-delayed-template-parsing-in-cxx20
  PRIVATE /bigobj /utf-8 -w)
set(pch_forward "${CMAKE_BINARY_DIR}/pch-forward")
file(RELATIVE_PATH lesdk_src_rel "${CMAKE_SOURCE_DIR}" "${LESDK_SRC}")
file(CONFIGURE OUTPUT "${pch_forward}/mecoop-pch/sdk_check.hpp" @ONLY
  CONTENT "// Written by CMakeLists.txt: the precompiled header's first part, by a checkout-independent path.\n#include \"../../mecoop-src/asi/le1/common/sdk_check.hpp\"\n")
file(CONFIGURE OUTPUT "${pch_forward}/mecoop-pch/_Global.pch.hpp" @ONLY
  CONTENT "// Written by CMakeLists.txt: the precompiled header's second part, by a checkout-independent path.\n#include \"../../mecoop-src/${lesdk_src_rel}/_Global.pch.hpp\"\n")
target_include_directories(LESDK-LE1 SYSTEM PUBLIC "${pch_forward}")
foreach(map "pch-forward/mecoop-pch/../../mecoop-src=/mecoop" "${pch_forward}/mecoop-pch/../../mecoop-src=/mecoop")
  target_compile_options(LESDK-LE1 PUBLIC "SHELL:-Xclang -fdebug-prefix-map=${map}" "SHELL:-Xclang -fmacro-prefix-map=${map}")
endforeach()
target_precompile_headers(LESDK-LE1 PUBLIC "<mecoop-pch/sdk_check.hpp>" "<mecoop-pch/_Global.pch.hpp>")

set(ENET_ROOT "${CMAKE_SOURCE_DIR}/third_party/enet")
add_library(enet STATIC
  ${ENET_ROOT}/callbacks.c ${ENET_ROOT}/compress.c ${ENET_ROOT}/host.c ${ENET_ROOT}/list.c
  ${ENET_ROOT}/packet.c ${ENET_ROOT}/peer.c ${ENET_ROOT}/protocol.c ${ENET_ROOT}/win32.c)
target_include_directories(enet SYSTEM PUBLIC "${ENET_ROOT}/include")
target_compile_definitions(enet PRIVATE _CRT_SECURE_NO_WARNINGS _WINSOCK_DEPRECATED_NO_WARNINGS)
target_compile_options(enet PRIVATE -w)
target_link_libraries(enet PUBLIC ws2_32 winmm)
set(enet_send_count 0)
set(enet_receive_count 0)
file(GLOB enet_files "${ENET_ROOT}/*.c")
list(FILTER enet_files EXCLUDE REGEX "/(win32|unix)\\.c$")
foreach(enet_file ${enet_files})
  file(STRINGS "${enet_file}" enet_sends REGEX "enet_socket_send *\\(")
  file(STRINGS "${enet_file}" enet_receives REGEX "enet_socket_receive *\\(")
  list(LENGTH enet_sends n)
  math(EXPR enet_send_count "${enet_send_count} + ${n}")
  list(LENGTH enet_receives n)
  math(EXPR enet_receive_count "${enet_receive_count} + ${n}")
endforeach()
file(STRINGS "${ENET_ROOT}/protocol.c" enet_sends REGEX "enet_socket_send *\\(")
list(LENGTH enet_sends enet_protocol_sends)
if(NOT enet_send_count EQUAL 1 OR NOT enet_protocol_sends EQUAL 1 OR NOT enet_receive_count EQUAL 1)
  message(FATAL_ERROR "ENet sends at ${enet_send_count} and receives at ${enet_receive_count} places, the seal hooks protocol.c's "
                      "one of each (ADR 0198): read the new path before moving the ENet pin")
endif()
set_source_files_properties("${ENET_ROOT}/protocol.c" PROPERTIES COMPILE_DEFINITIONS "enet_socket_send=mecoop_enet_socket_send")

set(SODIUM_ROOT "${CMAKE_SOURCE_DIR}/third_party/libsodium")
file(GLOB_RECURSE sodium_sources CONFIGURE_DEPENDS "${SODIUM_ROOT}/src/libsodium/*.c")
file(READ "${SODIUM_ROOT}/builds/msvc/version.h" sodium_version_h)
string(REPLACE "#include \"export.h\"" "#include \"sodium/export.h\"" sodium_version_h "${sodium_version_h}")
file(CONFIGURE OUTPUT "${CMAKE_BINARY_DIR}/libsodium/sodium/version.h" CONTENT "${sodium_version_h}" @ONLY)
add_library(sodium STATIC ${sodium_sources})
target_include_directories(sodium SYSTEM PUBLIC "${CMAKE_BINARY_DIR}/libsodium" "${SODIUM_ROOT}/src/libsodium/include")
target_include_directories(sodium PRIVATE "${CMAKE_BINARY_DIR}/libsodium/sodium" "${SODIUM_ROOT}/src/libsodium/include/sodium")
target_compile_definitions(sodium PUBLIC SODIUM_STATIC PRIVATE _CRT_SECURE_NO_WARNINGS NATIVE_LITTLE_ENDIAN)
target_compile_options(sodium PRIVATE -w)
target_link_libraries(sodium PUBLIC advapi32)

set(MINIUPNPC_ROOT "${CMAKE_SOURCE_DIR}/third_party/miniupnp/miniupnpc")
file(READ "${MINIUPNPC_ROOT}/VERSION" MINIUPNPC_VERSION)
string(STRIP "${MINIUPNPC_VERSION}" MINIUPNPC_VERSION)
set(PROJECT_VERSION_SAVED "${PROJECT_VERSION}")
set(PROJECT_VERSION "${MINIUPNPC_VERSION}")
configure_file("${MINIUPNPC_ROOT}/miniupnpcstrings.h.cmake" "${CMAKE_BINARY_DIR}/miniupnpc/miniupnpcstrings.h")
set(PROJECT_VERSION "${PROJECT_VERSION_SAVED}")
add_library(miniupnpc STATIC
  ${MINIUPNPC_ROOT}/src/igd_desc_parse.c ${MINIUPNPC_ROOT}/src/miniupnpc.c ${MINIUPNPC_ROOT}/src/minixml.c
  ${MINIUPNPC_ROOT}/src/minisoap.c ${MINIUPNPC_ROOT}/src/minissdpc.c ${MINIUPNPC_ROOT}/src/miniwget.c
  ${MINIUPNPC_ROOT}/src/upnpcommands.c ${MINIUPNPC_ROOT}/src/upnpdev.c ${MINIUPNPC_ROOT}/src/upnpreplyparse.c
  ${MINIUPNPC_ROOT}/src/upnperrors.c ${MINIUPNPC_ROOT}/src/connecthostport.c ${MINIUPNPC_ROOT}/src/portlistingparse.c
  ${MINIUPNPC_ROOT}/src/receivedata.c ${MINIUPNPC_ROOT}/src/addr_is_reserved.c)
target_include_directories(miniupnpc SYSTEM PUBLIC "${MINIUPNPC_ROOT}/include")
target_include_directories(miniupnpc PRIVATE "${MINIUPNPC_ROOT}/src" "${CMAKE_BINARY_DIR}/miniupnpc")
target_compile_definitions(miniupnpc PUBLIC MINIUPNP_STATICLIB PRIVATE _WIN32_WINNT=0x0601 _CRT_SECURE_NO_WARNINGS _WINSOCK_DEPRECATED_NO_WARNINGS)
target_compile_options(miniupnpc PRIVATE -w)
target_link_libraries(miniupnpc PUBLIC ws2_32 iphlpapi)

add_subdirectory(asi)

if(EXISTS "${CMAKE_SOURCE_DIR}/tests/core/wire/wire.cmake")
  include("${CMAKE_SOURCE_DIR}/tests/core/wire/wire.cmake")
endif()

if(EXISTS "${CMAKE_SOURCE_DIR}/tools/oodle/oodle_helper.c")
  add_executable(oodle_helper tools/oodle/oodle_helper.c)
  target_compile_definitions(oodle_helper PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()
