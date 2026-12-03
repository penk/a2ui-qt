# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

qt_add_executable(tst-upstream-e2e tst_upstream_e2e.cpp ../conformance/quick_handlers.cpp)
target_link_libraries(tst-upstream-e2e PRIVATE A2uiTransport A2uiQuick
    a2ui-conformance-support Qt6::Test Qt6::QuickTest Qt6::QuickControls2 Qt6::Network)
target_compile_definitions(tst-upstream-e2e PRIVATE
    A2UI_QML_DIR="${PROJECT_BINARY_DIR}/qml"
    A2UI_SOURCE_DIR="${PROJECT_SOURCE_DIR}"
    A2UI_LIVE_FIXTURES="${converted}/live"
    A2UI_INDEX="${converted}/index.json"
    A2UI_E2E_AGENT="${CMAKE_CURRENT_SOURCE_DIR}/run_agent.sh")
a2ui_target_defaults(tst-upstream-e2e)
add_dependencies(tst-upstream-e2e a2ui-conformance-fixtures
    A2uiQuickplugin A2uiContractplugin A2uiBasicplugin)
add_test(NAME upstream-e2e COMMAND tst-upstream-e2e)
set_tests_properties(upstream-e2e PROPERTIES LABELS e2e TIMEOUT 120
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_CONTROLS_STYLE=Basic;QT_QUICK_BACKEND=software")
add_test(NAME upstream-e2e-agent COMMAND "${CMAKE_COMMAND}" -E env
    "UV_PROJECT_ENVIRONMENT=${PROJECT_SOURCE_DIR}/build/agent/venv"
    "UV_CACHE_DIR=${PROJECT_SOURCE_DIR}/build/agent/cache" "PYTHONDONTWRITEBYTECODE=1"
    "PYTHONPATH=${PROJECT_SOURCE_DIR}/third_party/a2ui/python/a2ui_agent/src:${PROJECT_SOURCE_DIR}/third_party/a2ui/python/a2ui_core/src:${PROJECT_SOURCE_DIR}/third_party/a2ui/e2e/agents/python/src"
    "${UV_EXECUTABLE}" run --frozen --project "${PROJECT_SOURCE_DIR}/samples/agent"
    python "${CMAKE_CURRENT_SOURCE_DIR}/test_agent.py")
set_tests_properties(upstream-e2e-agent PROPERTIES LABELS e2e TIMEOUT 60)
