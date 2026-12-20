# FindBrotliDec.cmake
#
# Copyright (C) 2019-2026 by
# David Turner, Robert Wilhelm, and Werner Lemberg.
#
# Written by Werner Lemberg <wl@gnu.org>
#
# This file is part of the FreeType project, and may only be used, modified,
# and distributed under the terms of the FreeType project license,
# LICENSE.TXT.  By continuing to use, modify, or distribute this file you
# indicate that you have read the license and understand and accept it
# fully.
#
#
# BROTLIDEC_LIBRARIES is a target, including for manual discovery. Static
# parents can therefore export the dependency without exporting host paths.
function(_stt_brotli_target)
  if(STT_BROTLI_TARGET)
    if(NOT TARGET "${STT_BROTLI_TARGET}")
      message(FATAL_ERROR "STT_BROTLI_TARGET must name an existing target: ${STT_BROTLI_TARGET}")
    endif()
    set(BROTLIDEC_LIBRARIES "${STT_BROTLI_TARGET}" PARENT_SCOPE)
    return()
  endif()

  # Packages often list Debug first. Prefer Release for optimized configs
  # when the package has no exact match. Respect toolchain-provided mappings.
  foreach(config RELWITHDEBINFO MINSIZEREL)
    if(NOT DEFINED CMAKE_MAP_IMPORTED_CONFIG_${config})
      set(CMAKE_MAP_IMPORTED_CONFIG_${config} "${config};Release;;NOCONFIG")
    endif()
  endforeach()
  foreach(package existing unofficial-brotli Brotli brotli)
    if(NOT package STREQUAL "existing")
      find_package(${package} QUIET CONFIG)
    endif()
    foreach(decoder Brotli::Decoder unofficial::brotli::brotlidec
                    Brotli::brotlidec brotli::brotlidec Brotli::dec brotlidec)
      if(TARGET "${decoder}")
        set(BROTLIDEC_LIBRARIES "${decoder}" PARENT_SCOPE)
        return()
      endif()
    endforeach()
  endforeach()
  set(BROTLIDEC_LIBRARIES "" PARENT_SCOPE)
endfunction()

# Prefer siblings of the selected headers. A prefix list may start with
# <prefix>/debug, so never use the first unqualified hit for both configs.
function(_stt_brotli_library component name)
  set(rel BROTLIDEC_${component}_RELEASE)
  set(dbg BROTLIDEC_${component}_DEBUG)
  set(dirs lib lib64 "lib/${CMAKE_LIBRARY_ARCHITECTURE}")
  find_library(${rel} NAMES ${name} PATHS "${_brotli_root}"
               PATH_SUFFIXES ${dirs} NO_DEFAULT_PATH)
  find_library(${rel} NAMES ${name} HINTS ${PC_BROTLIDEC_LIBRARY_DIRS})
  find_library(${dbg} NAMES ${name}d ${name}_d ${name}
               PATHS "${_brotli_root}/debug" "${_brotli_root}/lib/Debug"
               PATH_SUFFIXES ${dirs} NO_DEFAULT_PATH)
  find_library(${dbg} NAMES ${name}d ${name}_d)
  mark_as_advanced(${rel} ${dbg})
  if("${${rel}}" MATCHES "/[Dd]ebug/")
    if(NOT ${dbg})
      set(${dbg} "${${rel}}" PARENT_SCOPE)
    endif()
    set(${rel} "" PARENT_SCOPE)
  endif()
endfunction()

function(_stt_brotli_check config)
  include(CMakePushCheckState)
  cmake_push_check_state(RESET)
  set(CMAKE_REQUIRED_INCLUDES "${BROTLIDEC_INCLUDE_DIRS}")
  set(CMAKE_REQUIRED_LIBRARIES "${BROTLIDEC_LIBRARY_${config}}")
  if(BROTLIDEC_COMMON_LIBRARY_${config})
    list(APPEND CMAKE_REQUIRED_LIBRARIES "${BROTLIDEC_COMMON_LIBRARY_${config}}")
  endif()
  if(CMAKE_CONFIGURATION_TYPES)
    # Ninja Multi-Config uses case-sensitive build-<config>.ninja names.
    if(config STREQUAL "DEBUG")
      set(CMAKE_TRY_COMPILE_CONFIGURATION Debug)
    else()
      set(CMAKE_TRY_COMPILE_CONFIGURATION Release)
    endif()
  endif()
  set(probe "#include <brotli/decode.h>
    int main(void) {
      BrotliDecoderState *s = BrotliDecoderCreateInstance(0, 0, 0);
      BrotliDecoderDestroyInstance(s);
      return 0;
    }")
  unset(BROTLIDEC_LINKS_${config} CACHE)
  if(CMAKE_C_COMPILER_LOADED)
    include(CheckCSourceCompiles)
    check_c_source_compiles("${probe}" BROTLIDEC_LINKS_${config})
  else()
    include(CheckCXXSourceCompiles)
    check_cxx_source_compiles("${probe}" BROTLIDEC_LINKS_${config})
  endif()
  cmake_pop_check_state()
endfunction()

function(_stt_brotli_fallback)
  find_package(PkgConfig QUIET)
  if(PKG_CONFIG_FOUND)
    pkg_check_modules(PC_BROTLIDEC QUIET libbrotlidec)
  endif()
  find_path(BROTLIDEC_INCLUDE_DIRS brotli/decode.h HINTS ${PC_BROTLIDEC_INCLUDE_DIRS})
  mark_as_advanced(BROTLIDEC_INCLUDE_DIRS)
  if(NOT BROTLIDEC_INCLUDE_DIRS)
    return()
  endif()
  get_filename_component(_brotli_root "${BROTLIDEC_INCLUDE_DIRS}" DIRECTORY)
  if(_brotli_root MATCHES "/[Dd]ebug$")
    get_filename_component(_brotli_root "${_brotli_root}" DIRECTORY)
  endif()
  _stt_brotli_library(LIBRARY brotlidec)
  _stt_brotli_library(COMMON_LIBRARY brotlicommon)

  # A single system library is conventional on Unix. Do not silently
  # substitute a release CRT archive for a missing MSVC debug one.
  set(configs RELEASE)
  if(CMAKE_CONFIGURATION_TYPES)
    if("Debug" IN_LIST CMAKE_CONFIGURATION_TYPES)
      if(CMAKE_CONFIGURATION_TYPES STREQUAL "Debug")
        set(configs DEBUG)
      elseif(MSVC OR BROTLIDEC_LIBRARY_DEBUG)
        list(APPEND configs DEBUG)
      endif()
    endif()
  elseif(CMAKE_BUILD_TYPE MATCHES "^[Dd][Ee][Bb][Uu][Gg]$" AND (MSVC OR BROTLIDEC_LIBRARY_DEBUG))
    set(configs DEBUG)
  endif()
  foreach(config IN LISTS configs)
    if(NOT BROTLIDEC_LIBRARY_${config})
      return()
    endif()
    _stt_brotli_check(${config})
    if(NOT BROTLIDEC_LINKS_${config})
      return()
    endif()
  endforeach()

  add_library(Brotli::Decoder UNKNOWN IMPORTED)
  set_target_properties(Brotli::Decoder PROPERTIES
    INTERFACE_INCLUDE_DIRECTORIES "${BROTLIDEC_INCLUDE_DIRS}"
    IMPORTED_CONFIGURATIONS "${configs}"
    MAP_IMPORTED_CONFIG_RELWITHDEBINFO RELEASE
    MAP_IMPORTED_CONFIG_MINSIZEREL RELEASE)
  foreach(config IN LISTS configs)
    set_property(TARGET Brotli::Decoder PROPERTY IMPORTED_LOCATION_${config}
                 "${BROTLIDEC_LIBRARY_${config}}")
    if(BROTLIDEC_COMMON_LIBRARY_${config})
      if(NOT TARGET StatelessType::BrotliCommon)
        add_library(StatelessType::BrotliCommon UNKNOWN IMPORTED)
        set_target_properties(StatelessType::BrotliCommon PROPERTIES
          MAP_IMPORTED_CONFIG_RELWITHDEBINFO RELEASE MAP_IMPORTED_CONFIG_MINSIZEREL RELEASE)
        target_link_libraries(Brotli::Decoder INTERFACE StatelessType::BrotliCommon)
      endif()
      set_property(TARGET StatelessType::BrotliCommon APPEND PROPERTY IMPORTED_CONFIGURATIONS ${config})
      set_property(TARGET StatelessType::BrotliCommon PROPERTY IMPORTED_LOCATION_${config}
                   "${BROTLIDEC_COMMON_LIBRARY_${config}}")
    endif()
  endforeach()
  set(BROTLIDEC_LIBRARIES Brotli::Decoder PARENT_SCOPE)
endfunction()

_stt_brotli_target()
if(NOT BROTLIDEC_LIBRARIES)
  _stt_brotli_fallback()
endif()
include(FindPackageHandleStandardArgs)
find_package_handle_standard_args(BrotliDec REQUIRED_VARS BROTLIDEC_LIBRARIES)
