# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

qt_add_executable(tst-a2a-codec tst_codec.cpp)
target_link_libraries(tst-a2a-codec PRIVATE A2uiA2a Qt6::Test)
target_compile_definitions(tst-a2a-codec PRIVATE A2UI_A2A_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures")
a2ui_target_defaults(tst-a2a-codec)
add_test(NAME a2a-codec COMMAND tst-a2a-codec)
set_tests_properties(a2a-codec PROPERTIES TIMEOUT 90)

qt_add_executable(tst-a2a-session tst_session.cpp)
target_link_libraries(tst-a2a-session PRIVATE A2uiA2a Qt6::Test Qt6::Network)
a2ui_target_defaults(tst-a2a-session)
add_test(NAME a2a-session COMMAND tst-a2a-session)
set_tests_properties(a2a-session PROPERTIES TIMEOUT 120)
if(TARGET a2ui-viewer)
    target_compile_definitions(tst-a2a-session PRIVATE A2UI_VIEWER_EXECUTABLE="$<TARGET_FILE:a2ui-viewer>")
    add_dependencies(tst-a2a-session a2ui-viewer)
endif()

qt_add_executable(tst-a2a-send tst_send.cpp)
target_link_libraries(tst-a2a-send PRIVATE A2uiA2a Qt6::Test Qt6::Network)
a2ui_target_defaults(tst-a2a-send)
add_test(NAME a2a-send COMMAND tst-a2a-send)
set_tests_properties(a2a-send PROPERTIES TIMEOUT 90)

option(A2UI_A2A_LIVE_TESTS "Test prepared upstream A2A agents" OFF)
set(A2UI_A2A_LIVE_SOURCE "" CACHE PATH "Prepared upstream source tree")
set(A2UI_A2A_LIVE_PYTHON "" CACHE FILEPATH "Prepared Python interpreter with a2ui-e2e-agent")
set(A2UI_A2A_LIVE_NODE "" CACHE FILEPATH "Node executable for the built TypeScript agent")
set(A2UI_A2A_DECISION_SOURCE "" CACHE PATH "Prepared decision playground source tree")
set(A2UI_A2A_DECISION_PYTHON "" CACHE FILEPATH "Python interpreter with decision playground dependencies")
if(A2UI_A2A_LIVE_TESTS)
    foreach(path A2UI_A2A_LIVE_SOURCE A2UI_A2A_LIVE_PYTHON A2UI_A2A_LIVE_NODE)
        if(NOT EXISTS "${${path}}")
            message(FATAL_ERROR "${path} must name a prepared local path")
        endif()
    endforeach()
    qt_add_executable(tst-a2a-live tst_live.cpp ../conformance/quick_handlers.cpp)
    target_link_libraries(tst-a2a-live PRIVATE A2uiA2a A2uiQuick a2ui-conformance-support Qt6::Test Qt6::QuickTest Qt6::Network Qt6::QuickControls2)
    target_compile_definitions(tst-a2a-live PRIVATE A2UI_QML_DIR="${PROJECT_BINARY_DIR}/qml"
        A2UI_SOURCE_DIR="${PROJECT_SOURCE_DIR}" A2UI_A2A_FIXTURE_ROOT="${converted}" A2UI_A2A_LIVE_SOURCE="${A2UI_A2A_LIVE_SOURCE}"
        A2UI_A2A_LIVE_PYTHON="${A2UI_A2A_LIVE_PYTHON}" A2UI_A2A_LIVE_NODE="${A2UI_A2A_LIVE_NODE}"
        A2UI_A2A_LIVE_RESULTS="${PROJECT_BINARY_DIR}/a2a-results")
    if(A2UI_A2A_DECISION_SOURCE OR A2UI_A2A_DECISION_PYTHON)
        foreach(path A2UI_A2A_DECISION_SOURCE A2UI_A2A_DECISION_PYTHON)
            if(NOT EXISTS "${${path}}")
                message(FATAL_ERROR "${path} must name a prepared local path")
            endif()
        endforeach()
        target_compile_definitions(tst-a2a-live PRIVATE A2UI_A2A_DECISION_SOURCE="${A2UI_A2A_DECISION_SOURCE}"
            A2UI_A2A_DECISION_PYTHON="${A2UI_A2A_DECISION_PYTHON}")
    endif()
    if(TARGET a2ui-viewer-session)
        target_link_libraries(tst-a2a-live PRIVATE a2ui-viewer-session)
        target_compile_definitions(tst-a2a-live PRIVATE A2UI_A2A_VIEWER_TESTS=1)
    else()
        target_compile_definitions(tst-a2a-live PRIVATE A2UI_A2A_VIEWER_TESTS=0)
    endif()
    a2ui_target_defaults(tst-a2a-live)
    add_dependencies(tst-a2a-live a2ui-conformance-fixtures A2uiQuickplugin A2uiContractplugin A2uiBasicplugin)
    add_test(NAME a2a-live COMMAND tst-a2a-live)
    set_tests_properties(a2a-live PROPERTIES LABELS "a2a-live;e2e" TIMEOUT 600 RUN_SERIAL TRUE
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_CONTROLS_STYLE=Basic;QT_QUICK_BACKEND=software;UV_PROJECT_ENVIRONMENT=${PROJECT_BINARY_DIR}/uv/venv;UV_CACHE_DIR=${PROJECT_BINARY_DIR}/uv/cache")
endif()

# Separate SDK environments keep native 1.0 and compatibility adapters away from
# the unchanged upstream 0.3 agents above.
set(A2UI_A2A_V1_PYTHON "" CACHE FILEPATH "Python with a2a-sdk 1.4.0 and A2UI helper 0.5.0")
set(A2UI_A2A_V1_JS_DIR "" CACHE PATH "Prepared pinned JS 1.3.0 test agent directory")
if(A2UI_A2A_LIVE_TESTS)
    foreach(path A2UI_A2A_V1_PYTHON A2UI_A2A_V1_JS_DIR)
        if(NOT EXISTS "${${path}}")
            message(FATAL_ERROR "${path} must name a prepared local path (tests/a2a/agents)")
        endif()
    endforeach()
    qt_add_executable(tst-a2a-sdk tst_sdk.cpp ../conformance/quick_handlers.cpp)
    target_link_libraries(tst-a2a-sdk PRIVATE A2uiA2a A2uiQuick a2ui-conformance-support Qt6::Test Qt6::QuickTest Qt6::Network Qt6::QuickControls2)
    target_compile_definitions(tst-a2a-sdk PRIVATE A2UI_QML_DIR="${PROJECT_BINARY_DIR}/qml"
        A2UI_SOURCE_DIR="${PROJECT_SOURCE_DIR}" A2UI_A2A_AGENT_DIR="${CMAKE_CURRENT_SOURCE_DIR}/agents" A2UI_A2A_V1_PYTHON="${A2UI_A2A_V1_PYTHON}"
        A2UI_A2A_V1_JS_DIR="${A2UI_A2A_V1_JS_DIR}" A2UI_A2A_LIVE_NODE="${A2UI_A2A_LIVE_NODE}"
        A2UI_A2A_LIVE_RESULTS="${PROJECT_BINARY_DIR}/a2a-results/sdk")
    a2ui_target_defaults(tst-a2a-sdk)
    add_dependencies(tst-a2a-sdk A2uiQuickplugin A2uiContractplugin A2uiBasicplugin)
    add_test(NAME a2a-sdk COMMAND tst-a2a-sdk)
    set_tests_properties(a2a-sdk PROPERTIES LABELS "a2a-live;e2e" TIMEOUT 180 RUN_SERIAL TRUE
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_CONTROLS_STYLE=Basic;QT_QUICK_BACKEND=software")
endif()
