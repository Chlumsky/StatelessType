cmake_minimum_required(VERSION 3.15)
project(BrotliConsumer LANGUAGES C)
set(CMAKE_DEBUG_POSTFIX d) # Keep both archives when installing multiple configs.

# A parent may export a static STT in its own package. Configure once
# without HOST_PREFIX to produce that export, then again with HOST_PREFIX
# pointing to a relocated copy and the decoder available to the consumer.
if(PROVIDER OR HOST_PREFIX)
  list(INSERT CMAKE_MODULE_PATH 0 "${CMAKE_CURRENT_SOURCE_DIR}/../../builds/cmake")
  find_package(BrotliDec MODULE REQUIRED)
  if(PROVIDER)
    add_library(Host::Decoder INTERFACE IMPORTED)
    target_link_libraries(Host::Decoder INTERFACE ${BROTLIDEC_LIBRARIES})
    set(STT_BROTLI_TARGET Host::Decoder)
    # An explicit target must win over the already discovered one.
    set(expected Host::Decoder)
  else()
    set(expected "${BROTLIDEC_LIBRARIES}")
  endif()
endif()

if(HOST_PREFIX)
  include("${HOST_PREFIX}/lib/cmake/Host/HostTargets.cmake")
  get_target_property(links Host::StatelessType INTERFACE_LINK_LIBRARIES)
  if(NOT links STREQUAL "$<LINK_ONLY:${expected}>")
    message(FATAL_ERROR "Unexpected exported dependencies: ${links}")
  endif()
else()
  set(STT_INSTALL OFF)
  set(STT_BUILD_SHARED OFF)
  set(STT_REQUIRE_BROTLI ON)
  add_subdirectory(../.. stt EXCLUDE_FROM_ALL)
  install(TARGETS statelesstype EXPORT HostTargets ARCHIVE DESTINATION lib)
  install(FILES ../../include/statelesstype.h DESTINATION include)
  install(EXPORT HostTargets NAMESPACE Host:: DESTINATION lib/cmake/Host)
  add_library(Host::StatelessType ALIAS statelesstype)
endif()

add_executable(woff2 ../stt/woff2.c)
target_compile_features(woff2 PRIVATE c_std_99)
target_compile_definitions(woff2 PRIVATE TEST_WOFF2)
target_link_libraries(woff2 PRIVATE Host::StatelessType)
enable_testing()
add_test(NAME brotli-consumer COMMAND woff2 square.woff2 cff2.woff2 collection.woff2 metrics.woff2
         WORKING_DIRECTORY "${FIXTURE_DIR}")
