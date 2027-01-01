# Copyright (c) 2027, Oracle and/or its affiliates.
# Licensed under the Universal Permissive License v 1.0 as shown at
# https://oss.oracle.com/licenses/upl.
cmake_minimum_required(VERSION 3.20)
project(coherence_opentelemetry LANGUAGES CXX)
find_package(opentelemetry-cpp CONFIG REQUIRED)
find_path(COHERENCE_INCLUDE_DIR coherence/net/NamedCache.hpp HINTS "${COHERENCE_ROOT}/include" REQUIRED)
find_library(COHERENCE_LIBRARY_RELEASE NAMES coherence HINTS "${COHERENCE_ROOT}/lib")
find_library(COHERENCE_LIBRARY_DEBUG NAMES coherence-debug HINTS "${COHERENCE_ROOT}/lib")
include(SelectLibraryConfigurations)
select_library_configurations(COHERENCE)
if(NOT COHERENCE_FOUND)
  message(FATAL_ERROR "Cannot find the Coherence SDK library under COHERENCE_ROOT")
endif()
add_library(coherence_opentelemetry STATIC OpenTelemetry.cpp)
target_compile_features(coherence_opentelemetry PUBLIC cxx_std_17)
target_include_directories(coherence_opentelemetry PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
  $<INSTALL_INTERFACE:include/coherence/opentelemetry>
  "${COHERENCE_INCLUDE_DIR}")
target_link_libraries(coherence_opentelemetry PUBLIC ${COHERENCE_LIBRARIES} opentelemetry-cpp::api)
include(GNUInstallDirs)
install(TARGETS coherence_opentelemetry ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
install(FILES OpenTelemetry.hpp DESTINATION include/coherence/opentelemetry)
option(COHERENCE_TRACING_TESTS "Build end-to-end trace probe" OFF)
if(COHERENCE_TRACING_TESTS)
  enable_testing()
  add_executable(trace-probe ../../tests/tracing/trace-probe.cpp)
  target_link_libraries(trace-probe PRIVATE coherence_opentelemetry opentelemetry-cpp::trace opentelemetry-cpp::ostream_span_exporter)
  add_executable(trace-context-test ../../tests/tracing/trace-context-test.cpp)
  target_link_libraries(trace-context-test PRIVATE coherence_opentelemetry opentelemetry-cpp::trace)
  add_test(NAME trace-context COMMAND trace-context-test)
endif()
