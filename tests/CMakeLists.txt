find_package(Python3 REQUIRED COMPONENTS Interpreter)

function(ft_regression name)
  add_executable(test-${name} ${name}/main.c ${ARGN})
  target_link_libraries(test-${name} PRIVATE freetype)
  add_test(NAME ${name} COMMAND test-${name} ${ARGN})
  set_tests_properties(${name} PROPERTIES
    ENVIRONMENT "FREETYPE_TESTS_DATA_DIR=${CMAKE_CURRENT_SOURCE_DIR}/data")
endfunction()

function(ft_fonts outputs script)
  add_custom_command(OUTPUT ${outputs}
    COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/${script}" ${ARGN} ${outputs}
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/${script}" ${ARGN}
    VERBATIM)
endfunction()

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/data/As.I.Lay.Dying.ttf")
  ft_regression(issue-1063)
else()
  message(STATUS "Skipping issue-1063 (missing As.I.Lay.Dying.ttf)")
endif()
ft_regression(outline-reverse)

set(varc_fonts varc-static-hvar.ttf varc-static-vvar.ttf)
ft_fonts("${varc_fonts}" varc/make-hvvar-fonts.py "${CMAKE_CURRENT_SOURCE_DIR}/data/varc-static-gvar.ttf")
ft_regression(varc ${varc_fonts})

set(boundary_fonts issue-1469-32764.ttf issue-1469-32765.ttf
                   issue-1469-32766.ttf issue-1469-32767.ttf)
ft_fonts("${boundary_fonts}" issue-1469/make-fonts.py)
ft_regression(issue-1469 ${boundary_fonts})
set_tests_properties(issue-1469 PROPERTIES TIMEOUT 180)

foreach(upem 1000 4000)
  add_custom_command(OUTPUT issue-1488-${upem}.otf
    COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/issue-1488/make-fonts.py"
            issue-1488-${upem}.otf ${upem}
    DEPENDS issue-1488/make-fonts.py VERBATIM)
endforeach()
ft_regression(issue-1488 issue-1488-1000.otf issue-1488-4000.otf)

if(HARFBUZZ_FOUND OR FT_DYNAMIC_HARFBUZZ_ENABLED)
  set(hb_fonts issue-1441-latin.ttf issue-1441-mixed.ttf)
  ft_fonts("${hb_fonts}" issue-1441/make-fonts.py)
  ft_regression(issue-1441 ${hb_fonts})
  if(FT_DYNAMIC_HARFBUZZ_ENABLED)
    target_compile_definitions(test-issue-1441 PRIVATE TEST_DYNAMIC_HARFBUZZ)
    set_tests_properties(issue-1441 PROPERTIES SKIP_RETURN_CODE 77)
  endif()
endif()

ft_fonts(issue-1494.otf issue-1494/make-fonts.py)
ft_regression(issue-1494 issue-1494.otf)

# This test deliberately links only StatelessType.
add_custom_command(OUTPUT outlines.ttf advances.ttf design.ttf
  COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/stt/make-font.py" outlines.ttf advances.ttf design.ttf
  DEPENDS stt/make-font.py issue-1441/make-fonts.py VERBATIM)
add_custom_command(OUTPUT cubic.otf
  COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/issue-1494/make-fonts.py" cubic.otf --cubic
  DEPENDS issue-1494/make-fonts.py VERBATIM)
foreach(input IN ITEMS outlines.ttf cubic.otf issue-1488-1000.otf)
  add_custom_command(OUTPUT "${input}.woff"
    COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/stt/make-woff.py" "${input}" "${input}.woff"
    DEPENDS stt/make-woff.py "${input}" VERBATIM)
endforeach()
add_executable(test-stt outlines.ttf.woff cubic.otf.woff issue-1488-1000.otf.woff cubic.otf stt/main.c stt/raster.c stt/geometry.c outlines.ttf issue-1488-1000.otf)
target_link_libraries(test-stt PRIVATE statelesstype)
target_compile_features(test-stt PRIVATE c_std_99)
find_package(OpenMP QUIET COMPONENTS C)
if(OpenMP_C_FOUND)
  target_link_libraries(test-stt PRIVATE OpenMP::OpenMP_C)
endif()
if(WIN32 AND STT_BUILD_SHARED)
  add_custom_command(TARGET test-stt POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
      "$<TARGET_FILE:statelesstype>" "$<TARGET_FILE_DIR:test-stt>" VERBATIM)
endif()
add_test(NAME statelesstype COMMAND test-stt issue-1488-1000.otf outlines.ttf cubic.otf
  issue-1488-1000.otf.woff outlines.ttf.woff cubic.otf.woff)

add_custom_command(OUTPUT varc-nested.ttf
  COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/stt/make-varc.py" advances.ttf varc-nested.ttf
  DEPENDS stt/make-varc.py varc/make-hvvar-fonts.py issue-1441/make-fonts.py advances.ttf VERBATIM)
add_executable(test-stt-varc stt/varc.c varc-nested.ttf ${varc_fonts})
target_link_libraries(test-stt-varc PRIVATE statelesstype)
target_compile_features(test-stt-varc PRIVATE c_std_99)
if(OpenMP_C_FOUND)
  target_link_libraries(test-stt-varc PRIVATE OpenMP::OpenMP_C)
endif()
set(varc_data "${CMAKE_CURRENT_SOURCE_DIR}/data")
add_test(NAME statelesstype-varc COMMAND test-stt-varc
  "${varc_data}/varc-static-gvar.ttf" "${varc_data}/varc-static-cff2.otf"
  "${varc_data}/varc-short-cff2.otf" "${varc_data}/varc-null-condition.ttf"
  "${varc_data}/varc-reset-only.ttf" "${varc_data}/varc-variation-store.ttf"
  "${varc_data}/varc-value-conditions.ttf" varc-nested.ttf ${varc_fonts})

set(woff2_fonts square.woff2 cff2.woff2 collection.woff2 metrics.woff2)
add_custom_command(OUTPUT ${woff2_fonts}
  COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/stt/make-woff2.py"
          issue-1488-1000.otf ${woff2_fonts}
  DEPENDS stt/make-woff2.py issue-1441/make-fonts.py varc/make-hvvar-fonts.py issue-1488-1000.otf
  VERBATIM)
add_executable(test-stt-woff2 stt/woff2.c ${woff2_fonts})
target_link_libraries(test-stt-woff2 PRIVATE statelesstype)
target_compile_features(test-stt-woff2 PRIVATE c_std_99)
if(BROTLIDEC_FOUND AND NOT STT_DISABLE_BROTLI)
  target_compile_definitions(test-stt-woff2 PRIVATE TEST_WOFF2)
endif()
add_test(NAME statelesstype-woff2 COMMAND test-stt-woff2 ${woff2_fonts})

find_package(Threads REQUIRED)
set(stress_inputs outlines.ttf 1 cubic.otf 1 varc-nested.ttf 5
    "${varc_data}/varc-static-cff2.otf" 2)
if(BROTLIDEC_FOUND AND NOT STT_DISABLE_BROTLI)
  list(APPEND stress_inputs square.woff2 1)
else()
  list(APPEND stress_inputs outlines.ttf.woff 1)
endif()
foreach(kind stress heap)
  add_executable(test-stt-${kind} stt/stress.c)
  add_dependencies(test-stt-${kind} test-stt test-stt-varc test-stt-woff2)
  target_compile_features(test-stt-${kind} PRIVATE c_std_99)
  target_link_libraries(test-stt-${kind} PRIVATE Threads::Threads)
  if(kind STREQUAL "heap")
    target_link_libraries(test-stt-heap PRIVATE stt-heap-check)
    target_include_directories(test-stt-heap PRIVATE "${PROJECT_SOURCE_DIR}/include")
    target_compile_definitions(test-stt-heap PRIVATE CHECK_HEAP)
  else()
    target_link_libraries(test-stt-stress PRIVATE statelesstype)
  endif()
  add_test(NAME statelesstype-${kind} COMMAND test-stt-${kind} ${stress_inputs})
endforeach()

add_executable(test-effects stt/effects.c)
target_link_libraries(test-effects PRIVATE statelesstype freetype)
target_compile_features(test-effects PRIVATE c_std_99)
add_dependencies(test-effects test-stt)
add_test(NAME statelesstype-effects COMMAND test-effects outlines.ttf cubic.otf issue-1488-1000.otf)

add_executable(test-metadata stt/metadata.c)
target_link_libraries(test-metadata PRIVATE statelesstype freetype)
target_compile_features(test-metadata PRIVATE c_std_99)
add_dependencies(test-metadata test-stt)
add_test(NAME statelesstype-metadata COMMAND test-metadata outlines.ttf advances.ttf cubic.otf issue-1488-1000.otf
  issue-1488-1000.otf.woff outlines.ttf.woff cubic.otf.woff)

# Compare embedded masks with FreeType in a separate executable.
add_custom_command(OUTPUT strikes.ttf strikes-color.ttf strikes-apple.ttf strikes-only.ttf
  COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/stt/make-strikes.py"
          strikes.ttf strikes-color.ttf strikes-apple.ttf strikes-only.ttf
  DEPENDS stt/make-strikes.py issue-1441/make-fonts.py VERBATIM)
add_executable(test-strikes stt/strike.c strikes.ttf strikes-color.ttf strikes-apple.ttf strikes-only.ttf)
target_link_libraries(test-strikes PRIVATE statelesstype freetype)
target_compile_features(test-strikes PRIVATE c_std_99)
if(PNG_FOUND)
  target_compile_definitions(test-strikes PRIVATE STT_COMPARE_PNG)
endif()

add_test(NAME statelesstype-strikes COMMAND test-strikes strikes.ttf strikes-color.ttf strikes-apple.ttf strikes-only.ttf)
add_executable(test-design stt/design.c design.ttf)
target_link_libraries(test-design PRIVATE statelesstype freetype)
target_compile_features(test-design PRIVATE c_std_99)
add_dependencies(test-design test-stt)
add_test(NAME statelesstype-design COMMAND test-design design.ttf outlines.ttf advances.ttf
  cubic.otf issue-1488-1000.otf)

# One tolerated defect per font. Pass a case name to run it alone.
add_custom_command(OUTPUT damaged.bin
  COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/stt/make-damaged.py"
          advances.ttf cubic.otf issue-1488-1000.otf damaged.bin
  DEPENDS stt/make-damaged.py advances.ttf cubic.otf issue-1488-1000.otf VERBATIM)
add_executable(test-damaged stt/damaged.c damaged.bin)
target_link_libraries(test-damaged PRIVATE statelesstype freetype)
target_compile_features(test-damaged PRIVATE c_std_99)
if(PNG_FOUND)
  target_compile_definitions(test-damaged PRIVATE STT_COMPARE_PNG)
endif()
if(NOT HARFBUZZ_FOUND AND NOT FT_DYNAMIC_HARFBUZZ_ENABLED)
  target_compile_definitions(test-damaged PRIVATE STT_COMPARE_AUTO)
endif()
add_dependencies(test-damaged test-stt)
add_test(NAME statelesstype-damaged COMMAND test-damaged damaged.bin)

if(WIN32 AND (BUILD_SHARED_LIBS OR STT_BUILD_SHARED))
  # Load the DLLs built here even when another FreeType is on PATH.
  if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.22)
    get_property(regressions DIRECTORY PROPERTY TESTS)
    set_tests_properties(${regressions} PROPERTIES ENVIRONMENT_MODIFICATION
      "PATH=path_list_prepend:$<TARGET_FILE_DIR:freetype>;PATH=path_list_prepend:$<TARGET_FILE_DIR:statelesstype>")
  else()
    add_custom_command(TARGET test-strikes POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "$<TARGET_FILE:freetype>" "$<TARGET_FILE:statelesstype>" "$<TARGET_FILE_DIR:test-strikes>"
      VERBATIM)
  endif()
endif()
