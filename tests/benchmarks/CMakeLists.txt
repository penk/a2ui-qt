# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

qt_add_executable(bench-schema bench_schema.cpp)
target_link_libraries(bench-schema PRIVATE A2uiCore a2ui-jsoncons-comparator)
target_include_directories(bench-schema PRIVATE ${PROJECT_SOURCE_DIR}/tests/unit/validation)
target_compile_definitions(bench-schema PRIVATE A2UI_BENCH_INPUTS="${agreement_inputs}")
add_dependencies(bench-schema a2ui-agreement-inputs)
a2ui_target_defaults(bench-schema)
qt_add_executable(bench-catalog bench_catalog.cpp)
target_link_libraries(bench-catalog PRIVATE A2uiCore)
a2ui_target_defaults(bench-catalog)

# An optional, separate test library for matched product and size measurements.
# Never replace A2uiCore's sources or alter the project's checks for this target.
execute_process(COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/build_baseline.py"
    --build "${PROJECT_BINARY_DIR}" --generate-only
    COMMAND_ERROR_IS_FATAL ANY)
get_target_property(reference_sources A2uiCore SOURCES)
get_target_property(core_source_dir A2uiCore SOURCE_DIR)
list(FILTER reference_sources EXCLUDE REGEX "(^|/)validation/")
list(FILTER reference_sources EXCLUDE REGEX "qrc_a2ui_schema_meta[.]cpp")
set(reference_absolute_sources)
foreach(source IN LISTS reference_sources)
    if(IS_ABSOLUTE "${source}")
        list(APPEND reference_absolute_sources "${source}")
    else()
        list(APPEND reference_absolute_sources "${core_source_dir}/${source}")
    endif()
endforeach()
add_library(a2ui-jsoncons-reference-core SHARED EXCLUDE_FROM_ALL
    ${reference_absolute_sources}
    "${PROJECT_BINARY_DIR}/baseline-sources/schema.cpp"
    "${PROJECT_BINARY_DIR}/baseline-sources/regex.cpp")
set_target_properties(a2ui-jsoncons-reference-core PROPERTIES
    OUTPUT_NAME A2uiCore
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/reference")
target_include_directories(a2ui-jsoncons-reference-core PRIVATE
    "${PROJECT_SOURCE_DIR}/src" "${PROJECT_BINARY_DIR}/src/core")
target_include_directories(a2ui-jsoncons-reference-core SYSTEM PRIVATE "${A2UI_JSONCONS_INCLUDE}")
target_compile_definitions(a2ui-jsoncons-reference-core PRIVATE A2uiCore_EXPORTS)
target_link_libraries(a2ui-jsoncons-reference-core PRIVATE Qt6::Core)
add_dependencies(a2ui-jsoncons-reference-core A2uiCore)
a2ui_target_defaults(a2ui-jsoncons-reference-core)

if(NOT TARGET bench-resolution)
    qt_add_executable(bench-resolution ${PROJECT_SOURCE_DIR}/tests/benchmarks/bench_resolution.cpp)
    target_link_libraries(bench-resolution PRIVATE A2uiCore)
    a2ui_target_defaults(bench-resolution)
endif()
