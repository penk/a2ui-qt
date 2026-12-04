# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

option(A2UI_TIMING_TESTS "Enable the separate conformance timing tests" OFF)
if(A2UI_TIMING_TESTS AND NOT CMAKE_CONFIGURATION_TYPES
        AND NOT CMAKE_BUILD_TYPE MATCHES "^(Release|RelWithDebInfo)$")
    message(FATAL_ERROR "A2UI_TIMING_TESTS requires a Release or RelWithDebInfo build")
endif()

find_program(UV_EXECUTABLE uv REQUIRED)
set(conformance_root "${PROJECT_SOURCE_DIR}/third_party/a2ui/conformance")
set(converted "${PROJECT_BINARY_DIR}/conformance")
set(uv_environment "UV_PROJECT_ENVIRONMENT=${PROJECT_BINARY_DIR}/uv/venv" "UV_CACHE_DIR=${PROJECT_BINARY_DIR}/uv/cache" "PYTHONDONTWRITEBYTECODE=1")
# CONFIGURE_DEPENDS detects additions/removals, DEPENDS detects content edits.
file(GLOB suite_inputs CONFIGURE_DEPENDS
    "${conformance_root}/core/*.yaml" "${conformance_root}/adapter/*.yaml"
    "${conformance_root}/e2e/*.yaml" "${conformance_root}/e2e/v0_9_1/*.yaml")
file(GLOB_RECURSE fixture_inputs CONFIGURE_DEPENDS
    "${conformance_root}/test_data/*.yaml" "${conformance_root}/test_data/*.yml"
    "${conformance_root}/test_data/*.json")
file(GLOB live_inputs CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/third_party/a2ui/e2e/web/scenarios/*.yaml")
set(conformance_inputs ${suite_inputs} ${fixture_inputs})
# A changed input list must trigger conversion even if an added file has an old mtime.
file(CONFIGURE OUTPUT "${converted}/inputs.txt" CONTENT "${conformance_inputs};${live_inputs}\n" @ONLY)
set(converted_outputs)
foreach(input IN LISTS conformance_inputs)
    if(input MATCHES "[.]ya?ml$")
        file(RELATIVE_PATH relative_input "${conformance_root}" "${input}")
        string(REGEX REPLACE "[.]ya?ml$" ".json" relative_output "${relative_input}")
        list(APPEND converted_outputs "${converted}/${relative_output}")
    endif()
endforeach()
add_custom_command(OUTPUT "${converted}/conversion.stamp"
    BYPRODUCTS "${converted}/live/agent_functions.json" "${converted}/live/user_activation.json" ${converted_outputs} "${converted}/index.json" "${converted}/fidelity-report.json" "${converted}/outputs.json"
    COMMAND "${CMAKE_COMMAND}" -E env ${uv_environment} "${UV_EXECUTABLE}" run --no-project
        "${PROJECT_SOURCE_DIR}/tools/conformance/yaml2json.py" --source "${conformance_root}" --output "${converted}" --quarantine-non-json
    COMMAND "${CMAKE_COMMAND}" -E touch "${converted}/conversion.stamp"
    DEPENDS ${conformance_inputs} ${live_inputs} "${converted}/inputs.txt" "${conformance_root}/manifest_corpora.json"
        "${PROJECT_SOURCE_DIR}/tools/conformance/yaml2json.py"
    VERBATIM)
add_custom_target(a2ui-conformance-fixtures ALL DEPENDS "${converted}/conversion.stamp")
if(PROJECT_IS_TOP_LEVEL)
    add_test(NAME layer-rules COMMAND ${A2UI_LAYER_COMMAND})
endif()
add_test(NAME layer-rules-negative COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/unit/test_layers.py")
# Run the unit suite in the converter's pinned inline-dependency environment.
add_test(NAME yaml-converter-semantics COMMAND "${CMAKE_COMMAND}" -E env ${uv_environment} "${UV_EXECUTABLE}" run --no-project
    --with PyYAML==6.0.3 python "${CMAKE_CURRENT_SOURCE_DIR}/unit/test_yaml2json.py")

add_library(a2ui-conformance-support STATIC conformance/harness.cpp conformance/scope.cpp conformance/harness.h)
target_link_libraries(a2ui-conformance-support PUBLIC Qt6::Core)
target_include_directories(a2ui-conformance-support PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/conformance")
# Absolute, so results do not depend on the build location or working directory.
target_compile_definitions(a2ui-conformance-support PUBLIC A2UI_UPSTREAM_ROOT="${PROJECT_SOURCE_DIR}/third_party/a2ui")
a2ui_target_defaults(a2ui-conformance-support)
foreach(harness IN ITEMS core quick)
    set(target "tst-conformance-${harness}")
    qt_add_executable(${target} conformance/tst_conformance.cpp)
    target_link_libraries(${target} PRIVATE a2ui-conformance-support Qt6::Test)
    if(harness STREQUAL "quick")
        target_link_libraries(${target} PRIVATE A2uiQuick Qt6::Quick)
        target_compile_definitions(${target} PRIVATE A2UI_QUICK_HARNESS)
        set(corpus adapter)
    else()
        target_link_libraries(${target} PRIVATE A2uiCore)
        target_sources(${target} PRIVATE conformance/data_handlers.cpp conformance/data_handlers.h
            conformance/processing_handlers.cpp conformance/processing_handlers.h)
        target_compile_definitions(${target} PRIVATE A2UI_TIMING_TESTS=$<BOOL:${A2UI_TIMING_TESTS}>
            A2UI_TIMING_OPTIMIZED_BUILD=$<OR:$<CONFIG:Release>,$<CONFIG:RelWithDebInfo>>)
        set(corpus core)
    endif()
    target_compile_definitions(${target} PRIVATE A2UI_HARNESS="qt-${harness}" A2UI_CORPUS="${corpus}"
        A2UI_INDEX="${converted}/index.json"
        A2UI_KNOWN_FAILURES="${CMAKE_CURRENT_SOURCE_DIR}/conformance/known_failures.json"
        A2UI_SCOPE_EXPECTATIONS="${CMAKE_CURRENT_SOURCE_DIR}/conformance/scope_expectations.json"
        A2UI_SCOPE_REPORT="${PROJECT_BINARY_DIR}/qt-${harness}-scope.md")
    a2ui_target_defaults(${target})
    add_dependencies(${target} a2ui-conformance-fixtures)
    add_test(NAME "conformance-${harness}" COMMAND ${target})
    set_tests_properties("conformance-${harness}" PROPERTIES LABELS conformance
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_CONTROLS_STYLE=Basic")
endforeach()
# Upstream timing cases run serially in an explicitly enabled build.
if(A2UI_TIMING_TESTS)
    add_test(NAME conformance-scaling COMMAND tst-conformance-core)
    set_tests_properties(conformance-scaling PROPERTIES LABELS "conformance;performance" RUN_SERIAL TRUE
        ENVIRONMENT "A2UI_RUN_SCALING=1")
endif()

qt_add_executable(tst-harness unit/tst_harness.cpp)
target_link_libraries(tst-harness PRIVATE a2ui-conformance-support Qt6::Test A2uiCore A2uiTransport)
target_compile_definitions(tst-harness PRIVATE A2UI_EXPECTED_VERSION="${PROJECT_VERSION}" A2UI_INDEX="${converted}/index.json"
    A2UI_SCOPE_EXPECTATIONS="${CMAKE_CURRENT_SOURCE_DIR}/conformance/scope_expectations.json")
add_dependencies(tst-harness a2ui-conformance-fixtures)
a2ui_target_defaults(tst-harness)
add_test(NAME harness-unit COMMAND tst-harness)

if(A2UI_SANITIZE)
    target_compile_options(a2ui-conformance-support PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(a2ui-conformance-support PUBLIC -fsanitize=address,undefined)
endif()
qt_add_executable(tst-datamodel unit/tst_datamodel.cpp)
target_link_libraries(tst-datamodel PRIVATE A2uiCore Qt6::Test)
a2ui_target_defaults(tst-datamodel)
add_test(NAME datamodel-unit COMMAND tst-datamodel)
qt_add_executable(tst-data-handlers unit/tst_data_handlers.cpp conformance/data_handlers.cpp)
target_link_libraries(tst-data-handlers PRIVATE A2uiCore a2ui-conformance-support Qt6::Test)
target_compile_definitions(tst-data-handlers PRIVATE A2UI_INDEX="${converted}/index.json")
add_dependencies(tst-data-handlers a2ui-conformance-fixtures)
a2ui_target_defaults(tst-data-handlers)
add_test(NAME data-handlers-unit COMMAND tst-data-handlers)
add_subdirectory(unit/validation)
add_subdirectory(unit/functions)
add_subdirectory(quick)

qt_add_executable(tst-core-catalog unit/tst_core_catalog.cpp)
target_link_libraries(tst-core-catalog PRIVATE A2uiCore Qt6::Test)
a2ui_target_defaults(tst-core-catalog)
add_test(NAME core-catalog-unit COMMAND tst-core-catalog)

qt_add_executable(tst-processing unit/tst_processing.cpp)
target_link_libraries(tst-processing PRIVATE A2uiCore Qt6::Test)
target_compile_definitions(tst-processing PRIVATE A2UI_EXAMPLES="${PROJECT_SOURCE_DIR}/third_party/a2ui/catalogs/basic/v1/examples")
a2ui_target_defaults(tst-processing)
add_test(NAME processing-unit COMMAND tst-processing)

# Compile the private index into this test too, so differential checks exercise
# its own verdict directly instead of letting the diagnostic path mask errors.
qt_add_executable(tst-componentgraph unit/tst_componentgraph.cpp ../src/core/processing/componentgraph.cpp)
target_link_libraries(tst-componentgraph PRIVATE A2uiCore Qt6::Test)
target_compile_definitions(tst-componentgraph PRIVATE
    A2UI_COMPOSITION_CATALOG="${PROJECT_SOURCE_DIR}/third_party/a2ui/conformance/test_data/catalogs/composition_catalog_v1_0.json")
a2ui_target_defaults(tst-componentgraph)
# A watchdog failure must exit instead of attaching a debugger in CI/Docker.
add_test(NAME componentgraph-unit COMMAND tst-componentgraph -nocrashhandler)
if(A2UI_SANITIZE AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set_tests_properties(componentgraph-unit PROPERTIES TIMEOUT 240)
endif()

# Node API and shared scenario handler.
target_sources(tst-conformance-core PRIVATE conformance/node_handlers.cpp conformance/node_handlers.h)
target_compile_definitions(tst-conformance-core PRIVATE A2UI_NODE_FIXTURES="${converted}")
add_subdirectory(unit/resolution)

add_subdirectory(viewer)

add_subdirectory(transport)
add_subdirectory(e2e)

foreach(name rpc-lifetime rpc-evaluation rpc-strength api-core deferred-functions)
    string(REPLACE "-" "_" source ${name})
    qt_add_executable(tst-${name} unit/tst_${source}.cpp)
    target_link_libraries(tst-${name} PRIVATE A2uiCore Qt6::Test)
    a2ui_target_defaults(tst-${name})
    add_test(NAME ${name}-unit COMMAND tst-${name})
    set_tests_properties(${name}-unit PROPERTIES TIMEOUT 60)
endforeach()
target_sources(tst-rpc-evaluation PRIVATE conformance/processing_handlers.cpp)
target_link_libraries(tst-rpc-evaluation PRIVATE a2ui-conformance-support)

add_subdirectory(package)

if(A2UI_WITH_A2A)
    add_subdirectory(a2a)
endif()

qt_add_executable(tst-a2a-peer a2a/tst_peer.cpp)
target_link_libraries(tst-a2a-peer PRIVATE A2uiTransport Qt6::Test)
a2ui_target_defaults(tst-a2a-peer)
add_test(NAME a2a-peer COMMAND tst-a2a-peer)
set_tests_properties(a2a-peer PROPERTIES TIMEOUT 60)

if(A2UI_INSTALL)
    add_test(NAME a2a-package COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/a2a/package.py"
        --build "${PROJECT_BINARY_DIR}" --enabled "${A2UI_WITH_A2A}" --qt-dir "${Qt6_DIR}")
    set_tests_properties(a2a-package PROPERTIES LABELS package TIMEOUT 120 RUN_SERIAL TRUE)
endif()

if(A2UI_WITH_DATA)
    add_subdirectory(data)
endif()

if(A2UI_WITH_MCP)
    add_subdirectory(mcp)
endif()
if(A2UI_INSTALL)
    add_test(NAME mcp-package COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/mcp/package.py"
        --build "${PROJECT_BINARY_DIR}" --enabled "${A2UI_WITH_MCP}" --qt-dir "${Qt6_DIR}")
    set_tests_properties(mcp-package PROPERTIES LABELS package TIMEOUT 120 RUN_SERIAL TRUE)
endif()
