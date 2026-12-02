# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

file(GLOB agreement_source_schemas CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/third_party/a2ui/specification/v1_0/json/*.json")
file(GLOB agreement_examples CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/third_party/a2ui/catalogs/basic/v1/examples/*.json")
set(agreement_inputs "${PROJECT_BINARY_DIR}/agreement-inputs.json")
add_custom_command(OUTPUT "${agreement_inputs}"
    COMMAND "${CMAKE_COMMAND}" -E env ${uv_environment} "${UV_EXECUTABLE}" run --no-project
        "${CMAKE_CURRENT_SOURCE_DIR}/agreement_inputs.py" --output "${agreement_inputs}"
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/agreement_inputs.py"
        "${PROJECT_SOURCE_DIR}/third_party/a2ui/conformance/core/validator_v1_0.yaml"
        "${PROJECT_SOURCE_DIR}/third_party/a2ui/catalogs/basic/v1/catalog.json"
        ${agreement_source_schemas} ${agreement_examples}
    VERBATIM)
add_custom_target(a2ui-agreement-inputs DEPENDS "${agreement_inputs}")
qt_add_executable(tst-schema tst_schema.cpp)
target_link_libraries(tst-schema PRIVATE A2uiCore Qt6::Test)
add_dependencies(tst-schema a2ui-agreement-inputs)
target_compile_definitions(tst-schema PRIVATE A2UI_AGREEMENT_INPUTS="${agreement_inputs}" A2UI_AGREEMENT="${CMAKE_CURRENT_SOURCE_DIR}/agreement.json"
    A2UI_REPO="${PROJECT_SOURCE_DIR}"
    A2UI_DIFFERENTIAL_REGRESSIONS="${CMAKE_CURRENT_SOURCE_DIR}/differential_regressions.json")
a2ui_target_defaults(tst-schema)
add_test(NAME schema-unit COMMAND tst-schema)
set_tests_properties(schema-unit PROPERTIES LABELS unit)
qt_add_executable(tst-formats tst_formats.cpp)
target_link_libraries(tst-formats PRIVATE A2uiCore Qt6::Test)
a2ui_target_defaults(tst-formats)
add_test(NAME schema-formats COMMAND tst-formats)
set_tests_properties(schema-formats PROPERTIES LABELS unit)
option(A2UI_JSON_SCHEMA_TEST_SUITE "Fetch and run required draft2020-12 and supported date/time format tests" OFF)
if(A2UI_JSON_SCHEMA_TEST_SUITE)
    qt_add_executable(tst-jsonschema-suite tst_jsonschema_suite.cpp)
    target_link_libraries(tst-jsonschema-suite PRIVATE A2uiCore Qt6::Test)
    target_compile_definitions(tst-jsonschema-suite PRIVATE A2UI_SCHEMA_SUITE="${PROJECT_BINARY_DIR}/jsonschema-suite"
        A2UI_SCHEMA_REFUSALS="${CMAKE_CURRENT_SOURCE_DIR}/suite_refusals.json")
    a2ui_target_defaults(tst-jsonschema-suite)
    add_test(NAME jsonschema-suite-fetch COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/fetch_suite.py"
        "${PROJECT_BINARY_DIR}/jsonschema-suite")
    set_tests_properties(jsonschema-suite-fetch PROPERTIES FIXTURES_SETUP jsonschema-suite LABELS unit)
    add_test(NAME jsonschema-suite COMMAND tst-jsonschema-suite)
    set_tests_properties(jsonschema-suite PROPERTIES FIXTURES_REQUIRED jsonschema-suite LABELS unit)
endif()

# Both backends coexist in one executable; Core never inherits these includes.
option(A2UI_SCHEMA_CROSSCHECK "Build the optional test-only jsoncons comparator" OFF)
qt_add_executable(schema-runner schema_runner.cpp)
target_link_libraries(schema-runner PRIVATE A2uiCore)
a2ui_target_defaults(schema-runner)
if(A2UI_SCHEMA_CROSSCHECK)
    include(${PROJECT_SOURCE_DIR}/cmake/jsoncons.cmake)
    add_library(a2ui-jsoncons-comparator STATIC jsoncons_schema.cpp jsoncons_regex.cpp)
    target_include_directories(a2ui-jsoncons-comparator SYSTEM PRIVATE "${A2UI_JSONCONS_INCLUDE}")
    target_link_libraries(a2ui-jsoncons-comparator PUBLIC A2uiCore)
    a2ui_target_defaults(a2ui-jsoncons-comparator)
    qt_add_executable(jsoncons-runner schema_runner.cpp)
    target_compile_definitions(jsoncons-runner PRIVATE A2UI_CROSSCHECK)
    target_link_libraries(jsoncons-runner PRIVATE a2ui-jsoncons-comparator)
    a2ui_target_defaults(jsoncons-runner)
    add_subdirectory(${PROJECT_SOURCE_DIR}/tests/benchmarks ${PROJECT_BINARY_DIR}/tests/benchmarks)
endif()
