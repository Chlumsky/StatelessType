if(STT_BUILD_SHARED)
  set(stt_kind SHARED)
else()
  set(stt_kind STATIC)
endif()
add_library(statelesstype ${stt_kind} face.c woff.c metadata.c auto.c color.c png.c strike.c cff.c font.c variation.c varc.c tuples.c cmap.c glyf.c hint.c path.c effects.c stroke.c raster.c gray.c mono.c)
add_library(StatelessType::StatelessType ALIAS statelesstype)
target_compile_features(statelesstype PRIVATE c_std_99)
set(STT_PACKAGE_BROTLI OFF)
if(BROTLIDEC_FOUND AND NOT STT_DISABLE_BROTLI)
  target_sources(statelesstype PRIVATE woff2.c)
  target_compile_definitions(statelesstype PRIVATE STT_BROTLI=1)
  if(STT_INSTALL AND NOT STT_BUILD_SHARED)
    set(STT_PACKAGE_BROTLI ON)
    target_link_libraries(statelesstype PRIVATE
      "$<BUILD_INTERFACE:${BROTLIDEC_LIBRARIES}>"
      "$<INSTALL_INTERFACE:StatelessType::Brotli>")
  else()
    target_link_libraries(statelesstype PRIVATE ${BROTLIDEC_LIBRARIES})
  endif()
  message(STATUS "StatelessType WOFF 2 enabled (${BROTLIDEC_LIBRARIES})")
else()
  message(STATUS "StatelessType WOFF 2 disabled")
endif()
target_include_directories(statelesstype PRIVATE "${PROJECT_SOURCE_DIR}/include/freetype")
target_include_directories(statelesstype PUBLIC
  "$<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>"
  "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
set_target_properties(statelesstype PROPERTIES EXPORT_NAME StatelessType C_STANDARD 99 C_EXTENSIONS OFF C_VISIBILITY_PRESET hidden)
if(STT_BUILD_SHARED)
  target_compile_definitions(statelesstype PRIVATE STT_BUILD_SHARED INTERFACE STT_USE_SHARED)
endif()
if(STT_INSTALL AND NOT SKIP_INSTALL_ALL)
  if(NOT SKIP_INSTALL_HEADERS)
    install(FILES "${PROJECT_SOURCE_DIR}/include/statelesstype.h"
            DESTINATION ${CMAKE_INSTALL_INCLUDEDIR} COMPONENT headers)
  endif()
  if(NOT SKIP_INSTALL_LIBRARIES)
    install(TARGETS statelesstype EXPORT StatelessTypeTargets
            RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
            LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
            ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
    include(CMakePackageConfigHelpers)
    set(pkg "${CMAKE_INSTALL_LIBDIR}/cmake/StatelessType")
    set(modules "${PROJECT_SOURCE_DIR}/builds/cmake")
    configure_package_config_file("${modules}/StatelessTypeConfig.cmake.in"
      "${CMAKE_CURRENT_BINARY_DIR}/StatelessTypeConfig.cmake" INSTALL_DESTINATION "${pkg}")
    write_basic_package_version_file("${CMAKE_CURRENT_BINARY_DIR}/StatelessTypeConfigVersion.cmake"
      VERSION "${PROJECT_VERSION}" COMPATIBILITY SameMinorVersion)
    install(EXPORT StatelessTypeTargets NAMESPACE StatelessType:: DESTINATION "${pkg}")
    install(FILES "${CMAKE_CURRENT_BINARY_DIR}/StatelessTypeConfig.cmake"
                  "${CMAKE_CURRENT_BINARY_DIR}/StatelessTypeConfigVersion.cmake"
            DESTINATION "${pkg}")
    if(STT_PACKAGE_BROTLI)
      install(FILES "${modules}/FindBrotliDec.cmake" DESTINATION "${pkg}")
    endif()
  endif()
endif()

# Keep private script range definitions distinct when linking both engines.
set(range_file "${CMAKE_CURRENT_SOURCE_DIR}/../autofit/afranges.c")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${range_file}")
file(STRINGS "${range_file}" ranges REGEX "const AF_Script_UniRangeRec +af_")
set(aliases "")
foreach(line IN LISTS ranges)
  string(REGEX MATCH "af_[a-z0-9_]+uniranges" symbol "${line}")
  string(APPEND aliases "#define ${symbol} stt_${symbol}\n")
endforeach()
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/stt_ranges.h" CONTENT "${aliases}")
target_include_directories(statelesstype PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")

# Exercise the exact same sources with heap calls redirected. Never inject
# counters into the installed target, including in a shared regression build.
if(FT_BUILD_TESTS)
  get_target_property(engine_sources statelesstype SOURCES)
  add_library(stt-heap-check STATIC ${engine_sources})
  target_compile_features(stt-heap-check PRIVATE c_std_99)
  target_include_directories(stt-heap-check PRIVATE "$<TARGET_PROPERTY:statelesstype,INCLUDE_DIRECTORIES>")
  if(BROTLIDEC_FOUND AND NOT STT_DISABLE_BROTLI)
    target_compile_definitions(stt-heap-check PRIVATE STT_BROTLI=1)
    target_link_libraries(stt-heap-check PRIVATE ${BROTLIDEC_LIBRARIES})
  endif()
  set(hooks "${PROJECT_SOURCE_DIR}/tests/stt/heap-check.h")
  if(MSVC)
    target_compile_options(stt-heap-check PRIVATE "/FI${hooks}")
  else()
    target_compile_options(stt-heap-check PRIVATE -include "${hooks}")
  endif()
endif()
