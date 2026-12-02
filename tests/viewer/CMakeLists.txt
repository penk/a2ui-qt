# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

if(TARGET a2ui-viewer-session)
    qt_add_executable(tst-viewer-list tst_list.cpp)
    target_link_libraries(tst-viewer-list PRIVATE a2ui-viewer-session A2uiQuick A2uiSampleCatalog Qt6::QuickControls2 Qt6::Test)
    target_include_directories(tst-viewer-list PRIVATE "${PROJECT_SOURCE_DIR}/tools/a2ui-viewer")
    target_compile_definitions(tst-viewer-list PRIVATE
        A2UI_SOURCE_DIR="${PROJECT_SOURCE_DIR}" A2UI_QML_DIR="${PROJECT_BINARY_DIR}/qml")
    a2ui_target_defaults(tst-viewer-list)
    add_dependencies(tst-viewer-list A2uiQuickplugin A2uiContractplugin A2uiBasicplugin)
    add_test(NAME viewer-list COMMAND tst-viewer-list)
    set_tests_properties(viewer-list PROPERTIES TIMEOUT 90 LABELS viewer ENVIRONMENT
        "QT_QPA_PLATFORM=offscreen;QT_QUICK_CONTROLS_STYLE=Basic;QT_QUICK_BACKEND=software")

    qt_add_executable(tst-viewer-session tst_viewersession.cpp)
    target_link_libraries(tst-viewer-session PRIVATE a2ui-viewer-session Qt6::Test)
    target_include_directories(tst-viewer-session PRIVATE "${PROJECT_SOURCE_DIR}/tools/a2ui-viewer")
    target_compile_definitions(tst-viewer-session PRIVATE A2UI_EXAMPLES="${PROJECT_SOURCE_DIR}/third_party/a2ui/catalogs/basic/v1/examples")
    a2ui_target_defaults(tst-viewer-session)
    add_test(NAME viewer-session COMMAND tst-viewer-session)
    set_tests_properties(viewer-session PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" LABELS viewer)
endif()

if(TARGET a2ui-viewer)
    foreach(example IN ITEMS simple-text row-layout complex-layout interactive-button simple-login-form)
        foreach(appearance IN ITEMS light dark)
            add_test(NAME "viewer-${example}-${appearance}" COMMAND a2ui-viewer
                --replay "${PROJECT_SOURCE_DIR}/third_party/a2ui/catalogs/basic/v1/examples/scaffold-${example}.json"
                "--${appearance}" --screenshot "${CMAKE_CURRENT_BINARY_DIR}/${example}-${appearance}.png")
            set_tests_properties("viewer-${example}-${appearance}" PROPERTIES
                ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software;QT_QUICK_CONTROLS_STYLE=Basic"
                TIMEOUT 20 LABELS viewer)
        endforeach()
    endforeach()
endif()

if(TARGET a2ui-viewer-session)
    qt_add_executable(tst-viewer-gallery tst_gallery.cpp)
    target_link_libraries(tst-viewer-gallery PRIVATE a2ui-viewer-session A2uiQuick A2uiSampleCatalog Qt6::QuickControls2 Qt6::Test)
    target_include_directories(tst-viewer-gallery PRIVATE "${PROJECT_SOURCE_DIR}/tools/a2ui-viewer")
    target_compile_definitions(tst-viewer-gallery PRIVATE
        A2UI_EXAMPLES="${PROJECT_SOURCE_DIR}/third_party/a2ui/catalogs/basic/v1/examples"
        A2UI_QML_DIR="${PROJECT_BINARY_DIR}/qml")
    a2ui_target_defaults(tst-viewer-gallery)
    add_dependencies(tst-viewer-gallery A2uiQuickplugin A2uiContractplugin A2uiBasicplugin)
    add_test(NAME viewer-gallery-43 COMMAND tst-viewer-gallery)
    set_tests_properties(viewer-gallery-43 PROPERTIES ENVIRONMENT
        "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software;QT_QUICK_CONTROLS_STYLE=Basic" LABELS viewer TIMEOUT 90)
endif()

if(TARGET a2ui-viewer-session)
    qt_add_executable(tst-viewer-ui-text-data tst_ui_text_data.cpp ../quick/textaudit.h)
    target_link_libraries(tst-viewer-ui-text-data PRIVATE a2ui-viewer-session A2uiQuick A2uiSampleCatalog Qt6::QuickControls2 Qt6::Test)
    target_include_directories(tst-viewer-ui-text-data PRIVATE "${PROJECT_SOURCE_DIR}/tools/a2ui-viewer")
    target_compile_definitions(tst-viewer-ui-text-data PRIVATE
        A2UI_SOURCE_DIR="${PROJECT_SOURCE_DIR}" A2UI_QML_DIR="${PROJECT_BINARY_DIR}/qml")
    a2ui_target_defaults(tst-viewer-ui-text-data)
    add_dependencies(tst-viewer-ui-text-data A2uiQuickplugin A2uiContractplugin A2uiBasicplugin)
    add_test(NAME viewer-ui-text-data COMMAND tst-viewer-ui-text-data)
    set_tests_properties(viewer-ui-text-data PROPERTIES TIMEOUT 60 LABELS viewer ENVIRONMENT
        "QT_QPA_PLATFORM=offscreen;QT_QUICK_CONTROLS_STYLE=Basic;QT_QUICK_BACKEND=software")
endif()

if(TARGET a2ui-viewer-session)
    qt_add_executable(tst-viewer-live tst_live.cpp)
    target_link_libraries(tst-viewer-live PRIVATE a2ui-viewer-session A2uiSampleCatalog Qt6::QuickControls2 Qt6::Test)
    target_include_directories(tst-viewer-live PRIVATE "${PROJECT_SOURCE_DIR}/tools/a2ui-viewer")
    target_compile_definitions(tst-viewer-live PRIVATE
        A2UI_QML_DIR="${PROJECT_BINARY_DIR}/qml"
        A2UI_VIEWER_DIR="${PROJECT_SOURCE_DIR}/tools/a2ui-viewer"
        A2UI_AGENT_RUNNER="${PROJECT_SOURCE_DIR}/samples/agent/run.sh")
    a2ui_target_defaults(tst-viewer-live)
    add_dependencies(tst-viewer-live A2uiQuickplugin A2uiContractplugin A2uiBasicplugin)
    add_test(NAME viewer-live COMMAND tst-viewer-live)
    set_tests_properties(viewer-live PROPERTIES LABELS "viewer;transport;acceptance" TIMEOUT 90)
endif()
