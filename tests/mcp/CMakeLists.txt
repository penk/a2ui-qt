# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

foreach(name codec client)
    qt_add_executable(tst-mcp-${name} tst_${name}.cpp)
    target_link_libraries(tst-mcp-${name} PRIVATE A2uiMcp Qt6::Test)
    target_compile_definitions(tst-mcp-${name} PRIVATE A2UI_MCP_TEST_VERSION="${PROJECT_VERSION}" A2UI_MCP_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures")
    a2ui_target_defaults(tst-mcp-${name})
    add_test(NAME mcp-${name} COMMAND tst-mcp-${name})
    set_tests_properties(mcp-${name} PROPERTIES TIMEOUT 90)
endforeach()
