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
# Try to find libbrotlidec include and library directories.
#
# If found, the following variables are set.
#
#   BROTLIDEC_INCLUDE_DIRS
#   BROTLIDEC_LIBRARIES

find_package(PkgConfig QUIET)

pkg_check_modules(PC_BROTLIDEC QUIET libbrotlidec)

if (PC_BROTLIDEC_VERSION)
  set(BROTLIDEC_VERSION "${PC_BROTLIDEC_VERSION}")
endif ()


find_path(BROTLIDEC_INCLUDE_DIRS
  NAMES brotli/decode.h
  HINTS ${PC_BROTLIDEC_INCLUDEDIR}
        ${PC_BROTLIDEC_INCLUDE_DIRS}
  PATH_SUFFIXES brotli)

find_library(BROTLIDEC_LIBRARIES
  NAMES brotlidec
  HINTS ${PC_BROTLIDEC_LIBDIR}
        ${PC_BROTLIDEC_LIBRARY_DIRS})


# Static builds of libbrotlidec normally leave these symbols unresolved.
find_library(BROTLIDEC_COMMON_LIBRARY NAMES brotlicommon
  HINTS ${PC_BROTLIDEC_LIBDIR} ${PC_BROTLIDEC_LIBRARY_DIRS})
if(BROTLIDEC_LIBRARIES AND BROTLIDEC_COMMON_LIBRARY)
  list(APPEND BROTLIDEC_LIBRARIES "${BROTLIDEC_COMMON_LIBRARY}")
  list(REMOVE_DUPLICATES BROTLIDEC_LIBRARIES)
endif()
mark_as_advanced(BROTLIDEC_COMMON_LIBRARY)

# Header/library presence alone can leave a static decoder with unresolved
# common symbols. Verify a consumer can link the decoder before enabling it.
if(BROTLIDEC_INCLUDE_DIRS AND BROTLIDEC_LIBRARIES)
  include(CMakePushCheckState)
  cmake_push_check_state(RESET)
  set(CMAKE_REQUIRED_INCLUDES "${BROTLIDEC_INCLUDE_DIRS}")
  set(CMAKE_REQUIRED_LIBRARIES "${BROTLIDEC_LIBRARIES}")
  unset(BROTLIDEC_LINKS CACHE)
  set(_brotli_probe "#include <brotli/decode.h>
    int main(void) {
      BrotliDecoderState *s = BrotliDecoderCreateInstance(0, 0, 0);
      BrotliDecoderDestroyInstance(s);
      return 0;
    }")
  if(CMAKE_C_COMPILER_LOADED)
    include(CheckCSourceCompiles)
    check_c_source_compiles("${_brotli_probe}" BROTLIDEC_LINKS)
  else()
    include(CheckCXXSourceCompiles)
    check_cxx_source_compiles("${_brotli_probe}" BROTLIDEC_LINKS)
  endif()
  cmake_pop_check_state()
endif()

include(FindPackageHandleStandardArgs)
find_package_handle_standard_args(
  BrotliDec
  REQUIRED_VARS BROTLIDEC_INCLUDE_DIRS BROTLIDEC_LIBRARIES BROTLIDEC_LINKS
  FOUND_VAR BROTLIDEC_FOUND
  VERSION_VAR BROTLIDEC_VERSION)

mark_as_advanced(
  BROTLIDEC_INCLUDE_DIRS
  BROTLIDEC_LIBRARIES)
