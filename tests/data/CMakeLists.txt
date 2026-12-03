# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

qt_add_executable(tst-data tst_data.cpp)
target_link_libraries(tst-data PRIVATE A2uiData Qt6::Test)
a2ui_target_defaults(tst-data)
add_test(NAME data COMMAND tst-data)
set_tests_properties(data PROPERTIES ENVIRONMENT
    "QT_QPA_PLATFORM=offscreen;QT_QUICK_CONTROLS_STYLE=Basic;QT_QUICK_BACKEND=software")

qt_add_executable(tst-data-ui tst_data_ui.cpp tst_chart_layout.cpp tst_control_palette.cpp tst_data_ui.h)
target_link_libraries(tst-data-ui PRIVATE Qt6::QuickTest A2uiData Qt6::Test Qt6::QuickControls2)
target_compile_definitions(tst-data-ui PRIVATE A2UI_QML_DIR="${PROJECT_BINARY_DIR}/qml" A2UI_SOURCE_DIR="${PROJECT_SOURCE_DIR}"
    A2UI_TEST_SANITIZE=$<BOOL:${A2UI_SANITIZE}>)
a2ui_target_defaults(tst-data-ui)
add_dependencies(tst-data-ui A2uiDataplugin A2uiQuickplugin A2uiContractplugin A2uiBasicplugin)
add_test(NAME data-ui COMMAND tst-data-ui)
set_tests_properties(data-ui PROPERTIES ENVIRONMENT
    "QT_QPA_PLATFORM=offscreen;QT_QUICK_CONTROLS_STYLE=Basic;QT_QUICK_BACKEND=software")

if(TARGET A2uiDataGraphs)
    qt_add_executable(tst-data-graphs tst_data_ui.cpp tst_chart_layout.cpp tst_control_palette.cpp tst_data_ui.h)
    target_link_libraries(tst-data-graphs PRIVATE Qt6::QuickTest A2uiDataGraphs Qt6::Test Qt6::QuickControls2)
    target_compile_definitions(tst-data-graphs PRIVATE A2UI_QML_DIR="${PROJECT_BINARY_DIR}/qml" A2UI_SOURCE_DIR="${PROJECT_SOURCE_DIR}" A2UI_TEST_GRAPHS=1
        A2UI_TEST_SANITIZE=$<BOOL:${A2UI_SANITIZE}>)
    a2ui_target_defaults(tst-data-graphs)
    add_dependencies(tst-data-graphs A2uiDataGraphsplugin A2uiDataplugin A2uiQuickplugin A2uiContractplugin A2uiBasicplugin)
    if(UNIX AND NOT APPLE)
        find_program(XVFB_RUN xvfb-run)
    endif()
    if(XVFB_RUN)
        add_test(NAME data-graphs COMMAND "${XVFB_RUN}" -a $<TARGET_FILE:tst-data-graphs>)
        set_tests_properties(data-graphs PROPERTIES ENVIRONMENT
            "QT_QPA_PLATFORM=xcb;QT_QUICK_CONTROLS_STYLE=Basic;QSG_RHI_BACKEND=opengl;LIBGL_ALWAYS_SOFTWARE=1")
    else()
        add_test(NAME data-graphs COMMAND tst-data-graphs)
        set_tests_properties(data-graphs PROPERTIES ENVIRONMENT "QT_QUICK_CONTROLS_STYLE=Basic")
    endif()
endif()

qt_add_executable(tst-data-accessibility tst_accessibility.cpp)
target_link_libraries(tst-data-accessibility PRIVATE A2uiData Qt6::Test Qt6::QuickControls2)
target_compile_definitions(tst-data-accessibility PRIVATE A2UI_QML_DIR="${PROJECT_BINARY_DIR}/qml")
a2ui_target_defaults(tst-data-accessibility)
add_dependencies(tst-data-accessibility A2uiDataplugin A2uiQuickplugin A2uiContractplugin A2uiBasicplugin)
add_test(NAME data-accessibility COMMAND tst-data-accessibility)
set_tests_properties(data-accessibility PROPERTIES ENVIRONMENT
    "QT_QPA_PLATFORM=offscreen;QT_QUICK_CONTROLS_STYLE=Basic;QT_QUICK_BACKEND=software")
