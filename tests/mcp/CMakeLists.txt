# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

foreach(name jmespath transform_data published schema codec client sse binding native_functions captured)
    qt_add_executable(tst-mcp-${name} tst_${name}.cpp)
    target_link_libraries(tst-mcp-${name} PRIVATE A2uiMcp Qt6::Test)
    target_compile_definitions(tst-mcp-${name} PRIVATE A2UI_MCP_TEST_VERSION="${PROJECT_VERSION}" A2UI_MCP_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures")
    a2ui_target_defaults(tst-mcp-${name})
    add_test(NAME mcp-${name} COMMAND tst-mcp-${name})
    set_tests_properties(mcp-${name} PROPERTIES TIMEOUT 90)
endforeach()
target_compile_definitions(tst-mcp-native_functions PRIVATE
    A2UI_MCP_FILESYSTEM_PAYLOAD="${PROJECT_SOURCE_DIR}/third_party/a2ui/samples/community/mcp/a2ui-over-mcp-filesystem/a2ui_filesystem.json")
target_compile_definitions(tst-mcp-published PRIVATE
    A2UI_MCP_PUBLISHED_CATALOG="${PROJECT_SOURCE_DIR}/third_party/a2ui/catalogs/mcp/v1/catalog.json")

qt_add_executable(bench-mcp-jmespath bench_jmespath.cpp)
target_link_libraries(bench-mcp-jmespath PRIVATE A2uiMcp)
target_compile_definitions(bench-mcp-jmespath PRIVATE
    A2UI_MCP_BENCH_PAYLOAD="${PROJECT_SOURCE_DIR}/third_party/a2ui/samples/community/mcp/a2ui-over-mcp-filesystem/a2ui_filesystem.json")
a2ui_target_defaults(bench-mcp-jmespath)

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

add_test(NAME mcp-peer-tools COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/agents/test_tools.py")
set_tests_properties(mcp-peer-tools PROPERTIES ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")

option(A2UI_MCP_LIVE_TESTS "Test prepared pinned MCP SDK peers" OFF)
set(A2UI_MCP_PEERS "" CACHE PATH "Prepared MCP peer environments (tests/mcp/agents/prepare.py)")
set(A2UI_MCP_NODE "" CACHE FILEPATH "Pinned Node executable used to prepare MCP peers")
if(A2UI_MCP_LIVE_TESTS)
    foreach(path A2UI_MCP_PEERS A2UI_MCP_NODE)
        if(NOT EXISTS "${${path}}")
            message(FATAL_ERROR "${path} must name a prepared local path")
        endif()
    endforeach()
    if(NOT EXISTS "${A2UI_MCP_PEERS}/build-manifest.json")
        message(FATAL_ERROR "Prepare the hash-locked MCP peers first (tests/mcp/agents/prepare.py)")
    endif()
    qt_add_executable(tst-mcp-live tst_live.cpp)
    target_link_libraries(tst-mcp-live PRIVATE A2uiMcp Qt6::Test Qt6::Network)
    target_compile_definitions(tst-mcp-live PRIVATE A2UI_MCP_PEERS="${A2UI_MCP_PEERS}"
        A2UI_MCP_NODE="${A2UI_MCP_NODE}" A2UI_MCP_RESULTS="${PROJECT_BINARY_DIR}/mcp-results")
    a2ui_target_defaults(tst-mcp-live)
    add_test(NAME mcp-live COMMAND tst-mcp-live)
    add_test(NAME mcp-sdk-clients COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/agents/sdk_clients.py"
        --peers "${A2UI_MCP_PEERS}" --node "${A2UI_MCP_NODE}" --output "${PROJECT_BINARY_DIR}/mcp-sdk-clients")
    set_tests_properties(mcp-sdk-clients PROPERTIES LABELS "mcp-live;e2e" TIMEOUT 120 RUN_SERIAL TRUE
        ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
    set_tests_properties(mcp-live PROPERTIES LABELS "mcp-live;e2e" TIMEOUT 300 RUN_SERIAL TRUE
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_CONTROLS_STYLE=Basic")
    if(TARGET a2ui-viewer-session AND A2UI_WITH_A2A)
        qt_add_executable(tst-mcp-upstream tst_upstream.cpp)
        target_link_libraries(tst-mcp-upstream PRIVATE a2ui-viewer-session A2uiMcpQuick A2uiQuick A2uiSampleCatalog
            Qt6::QuickControls2 Qt6::Network Qt6::Test)
        target_include_directories(tst-mcp-upstream PRIVATE "${PROJECT_SOURCE_DIR}/tools/a2ui-viewer")
        target_compile_definitions(tst-mcp-upstream PRIVATE A2UI_MCP_PEERS="${A2UI_MCP_PEERS}"
            A2UI_MCP_NODE="${A2UI_MCP_NODE}" A2UI_QML_DIR="${PROJECT_BINARY_DIR}/qml"
            A2UI_VIEWER_DIR="${PROJECT_SOURCE_DIR}/tools/a2ui-viewer"
            A2UI_MCP_UPSTREAM_RESULTS="${PROJECT_BINARY_DIR}/mcp-upstream-results")
        a2ui_target_defaults(tst-mcp-upstream)
        add_dependencies(tst-mcp-upstream A2uiQuickplugin A2uiContractplugin A2uiBasicplugin)
        add_test(NAME mcp-upstream COMMAND tst-mcp-upstream)
        set_tests_properties(mcp-upstream PROPERTIES LABELS "mcp-live;e2e;viewer" TIMEOUT 180 RUN_SERIAL TRUE
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_CONTROLS_STYLE=Basic;QT_QUICK_BACKEND=software")
    endif()
endif()
