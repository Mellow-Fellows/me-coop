# Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
# SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
# See LICENSE.md.
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_VERSION 10.0)
set(CMAKE_SYSTEM_PROCESSOR AMD64)

if(NOT XWIN_DIR)
  if(DEFINED ENV{XWIN_DIR})
    set(XWIN_DIR "$ENV{XWIN_DIR}")
  else()
    set(XWIN_DIR "$ENV{HOME}/.local/share/xwin")
  endif()
endif()
set(XWIN_DIR "${XWIN_DIR}" CACHE PATH "xwin splat output directory")
if(NOT EXISTS "${XWIN_DIR}/crt/include")
  message(FATAL_ERROR "xwin CRT/SDK not found in ${XWIN_DIR}")
endif()

file(GLOB _llvm_bins LIST_DIRECTORIES true /usr/lib/llvm-*/bin)
list(SORT _llvm_bins ORDER DESCENDING)
find_program(CLANG_CL NAMES clang-cl HINTS ${_llvm_bins} REQUIRED)
find_program(LLD_LINK NAMES lld-link HINTS ${_llvm_bins} REQUIRED)
find_program(LLVM_LIB NAMES llvm-lib HINTS ${_llvm_bins} REQUIRED)
find_program(LLVM_RC NAMES llvm-rc HINTS ${_llvm_bins} REQUIRED)
find_program(LLVM_MT NAMES llvm-mt HINTS ${_llvm_bins})

set(CMAKE_C_COMPILER "${CLANG_CL}")
set(CMAKE_CXX_COMPILER "${CLANG_CL}")
set(CMAKE_LINKER "${LLD_LINK}")
set(CMAKE_AR "${LLVM_LIB}")
set(CMAKE_RC_COMPILER "${LLVM_RC}")
if(LLVM_MT)
  set(CMAKE_MT "${LLVM_MT}")
endif()

set(_xwin_includes
  "${XWIN_DIR}/crt/include"
  "${XWIN_DIR}/sdk/include/ucrt"
  "${XWIN_DIR}/sdk/include/um"
  "${XWIN_DIR}/sdk/include/shared")
set(_xwin_cflags "--target=x86_64-pc-windows-msvc")
foreach(_inc IN LISTS _xwin_includes)
  string(APPEND _xwin_cflags " /imsvc\"${_inc}\"")
endforeach()

set(CMAKE_C_FLAGS_INIT "${_xwin_cflags}")
set(CMAKE_CXX_FLAGS_INIT "${_xwin_cflags}")

set(_xwin_ldflags
  "/libpath:\"${XWIN_DIR}/crt/lib/x86_64\" /libpath:\"${XWIN_DIR}/sdk/lib/um/x86_64\" /libpath:\"${XWIN_DIR}/sdk/lib/ucrt/x86_64\"")
set(CMAKE_EXE_LINKER_FLAGS_INIT "${_xwin_ldflags}")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "${_xwin_ldflags}")
set(CMAKE_MODULE_LINKER_FLAGS_INIT "${_xwin_ldflags}")

set(CMAKE_TRY_COMPILE_CONFIGURATION Release)

set(CMAKE_FIND_ROOT_PATH "${XWIN_DIR}")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
