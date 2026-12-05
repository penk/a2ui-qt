# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

foreach(name codec client sse binding native_functions)
    qt_add_executable(tst-mcp-${name} tst_${name}.cpp)
    target_link_libraries(tst-mcp-${name} PRIVATE A2uiMcp Qt6::Test)
    target_compile_definitions(tst-mcp-${name} PRIVATE A2UI_MCP_TEST_VERSION="${PROJECT_VERSION}" A2UI_MCP_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures")
    a2ui_target_defaults(tst-mcp-${name})
    add_test(NAME mcp-${name} COMMAND tst-mcp-${name})
    set_tests_properties(mcp-${name} PROPERTIES TIMEOUT 90)
endforeach()

qt_add_executable(mcp-stdio-peer stdio_peer.cpp)
target_link_libraries(mcp-stdio-peer PRIVATE Qt6::Core)
a2ui_target_defaults(mcp-stdio-peer)
qt_add_executable(tst-mcp-stdio tst_stdio.cpp)
target_link_libraries(tst-mcp-stdio PRIVATE A2uiMcp Qt6::Test)
target_compile_definitions(tst-mcp-stdio PRIVATE A2UI_MCP_STDIO_PEER="$<TARGET_FILE:mcp-stdio-peer>"
    A2UI_MCP_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures")
a2ui_target_defaults(tst-mcp-stdio)
add_dependencies(tst-mcp-stdio mcp-stdio-peer)
add_test(NAME mcp-stdio COMMAND tst-mcp-stdio)
set_tests_properties(mcp-stdio PROPERTIES TIMEOUT 90)

qt_add_executable(tst-mcp-http tst_http.cpp)
target_link_libraries(tst-mcp-http PRIVATE A2uiMcp Qt6::Test Qt6::Network)
target_compile_definitions(tst-mcp-http PRIVATE A2UI_MCP_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures")
a2ui_target_defaults(tst-mcp-http)
add_test(NAME mcp-http COMMAND tst-mcp-http)
set_tests_properties(mcp-http PROPERTIES TIMEOUT 120)

qt_add_executable(tst-mcp-legacy-sse tst_legacy_sse.cpp)
target_link_libraries(tst-mcp-legacy-sse PRIVATE A2uiMcp Qt6::Test Qt6::Network)
target_compile_definitions(tst-mcp-legacy-sse PRIVATE A2UI_MCP_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures")
a2ui_target_defaults(tst-mcp-legacy-sse)
add_test(NAME mcp-legacy-sse COMMAND tst-mcp-legacy-sse)
set_tests_properties(mcp-legacy-sse PROPERTIES TIMEOUT 120)
