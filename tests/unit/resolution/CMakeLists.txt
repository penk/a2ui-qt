# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

qt_add_executable(tst-resolution tst_resolution.cpp tst_resolution.h
    ../../conformance/node_handlers.cpp)
target_link_libraries(tst-resolution PRIVATE A2uiCore a2ui-conformance-support Qt6::Test Qt6::Qml)
target_compile_definitions(tst-resolution PRIVATE
    A2UI_NODE_FIXTURES="${PROJECT_BINARY_DIR}/conformance"
    A2UI_UPSTREAM="${PROJECT_SOURCE_DIR}/third_party/a2ui"
    A2UI_PORTS="${CMAKE_CURRENT_SOURCE_DIR}")
add_dependencies(tst-resolution a2ui-conformance-fixtures)
a2ui_target_defaults(tst-resolution)
add_test(NAME resolution-unit COMMAND tst-resolution)

if(NOT TARGET bench-resolution)
    qt_add_executable(bench-resolution ${PROJECT_SOURCE_DIR}/tests/benchmarks/bench_resolution.cpp)
    target_link_libraries(bench-resolution PRIVATE A2uiCore)
    a2ui_target_defaults(bench-resolution)
endif()
