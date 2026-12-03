# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

find_package(Qt6 6.8 REQUIRED COMPONENTS QuickControls2 QuickTest Network GLOBAL)
qt_add_executable(tst-quick-contract tst_contract.cpp mocksource.h)
target_link_libraries(tst-quick-contract PRIVATE Qt6::QuickTest A2uiContract A2uiBasic Qt6::Test Qt6::QuickControls2 Qt6::Network)
target_compile_definitions(tst-quick-contract PRIVATE
    A2UI_QML_DIR="${PROJECT_BINARY_DIR}/qml"
    A2UI_SOURCE_DIR="${PROJECT_SOURCE_DIR}"
    A2UI_OUTPUT_DIR="${PROJECT_BINARY_DIR}/screenshots"
    $<$<CONFIG:Debug>:QT_QML_DEBUG>)
a2ui_target_defaults(tst-quick-contract)
add_test(NAME quick-contract COMMAND tst-quick-contract)
set_tests_properties(quick-contract PROPERTIES ENVIRONMENT
    "QT_QPA_PLATFORM=offscreen;QT_QUICK_CONTROLS_STYLE=Basic;QT_QUICK_BACKEND=software")

add_dependencies(tst-quick-contract A2uiContractplugin A2uiBasicplugin)

qt_add_executable(tst-quick-rendering tst_rendering.cpp tst_rendering.h)
target_link_libraries(tst-quick-rendering PRIVATE Qt6::QuickTest A2uiQuick Qt6::Test Qt6::QuickControls2 Qt6::Network)
target_compile_definitions(tst-quick-rendering PRIVATE
    A2UI_QML_DIR="${PROJECT_BINARY_DIR}/qml" A2UI_SOURCE_DIR="${PROJECT_SOURCE_DIR}"
    A2UI_OUTPUT_DIR="${PROJECT_BINARY_DIR}/screenshots" $<$<CONFIG:Debug>:QT_QML_DEBUG>)
a2ui_target_defaults(tst-quick-rendering)
add_dependencies(tst-quick-rendering A2uiQuickplugin A2uiContractplugin A2uiBasicplugin)
add_test(NAME quick-rendering COMMAND tst-quick-rendering)
set_tests_properties(quick-rendering PROPERTIES ENVIRONMENT
    "QT_QPA_PLATFORM=offscreen;QT_QUICK_CONTROLS_STYLE=Basic;QT_QUICK_BACKEND=software")

target_sources(tst-conformance-quick PRIVATE ../conformance/quick_handlers.cpp ../conformance/quick_handlers.h)
target_link_libraries(tst-conformance-quick PRIVATE Qt6::QuickTest Qt6::QuickControls2 Qt6::Network)
target_compile_definitions(tst-conformance-quick PRIVATE A2UI_QML_DIR="${PROJECT_BINARY_DIR}/qml" A2UI_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
add_dependencies(tst-conformance-quick A2uiQuickplugin A2uiContractplugin A2uiBasicplugin)

qt_add_executable(tst-quick-basic tst_basic.cpp)
target_link_libraries(tst-quick-basic PRIVATE Qt6::QuickTest A2uiQuick Qt6::Test Qt6::QuickControls2 Qt6::Network)
target_compile_definitions(tst-quick-basic PRIVATE
    A2UI_QML_DIR="${PROJECT_BINARY_DIR}/qml" A2UI_SOURCE_DIR="${PROJECT_SOURCE_DIR}"
    A2UI_OUTPUT_DIR="${PROJECT_BINARY_DIR}/screenshots")
a2ui_target_defaults(tst-quick-basic)
add_dependencies(tst-quick-basic A2uiQuickplugin A2uiContractplugin A2uiBasicplugin)
add_test(NAME quick-basic COMMAND tst-quick-basic)
set_tests_properties(quick-basic PROPERTIES ENVIRONMENT
    "QT_QPA_PLATFORM=offscreen;QT_QUICK_CONTROLS_STYLE=Basic;QT_QUICK_BACKEND=software")

qt_add_executable(tst-quick-list tst_list.cpp)
target_link_libraries(tst-quick-list PRIVATE A2uiQuick Qt6::Test Qt6::QuickControls2)
target_compile_definitions(tst-quick-list PRIVATE
    A2UI_QML_DIR="${PROJECT_BINARY_DIR}/qml" A2UI_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
a2ui_target_defaults(tst-quick-list)
add_dependencies(tst-quick-list A2uiQuickplugin A2uiContractplugin A2uiBasicplugin)
add_test(NAME quick-list COMMAND tst-quick-list)
set_tests_properties(quick-list PROPERTIES TIMEOUT 120 ENVIRONMENT
    "QT_QPA_PLATFORM=offscreen;QT_QUICK_CONTROLS_STYLE=Basic;QT_QUICK_BACKEND=software")

qt_add_executable(tst-quick-inputs tst_inputs.cpp mocksource.h)
target_link_libraries(tst-quick-inputs PRIVATE Qt6::QuickTest A2uiQuick Qt6::Test Qt6::QuickControls2 Qt6::Network)
target_compile_definitions(tst-quick-inputs PRIVATE A2UI_QML_DIR="${PROJECT_BINARY_DIR}/qml" A2UI_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
a2ui_target_defaults(tst-quick-inputs)
add_dependencies(tst-quick-inputs A2uiQuickplugin A2uiContractplugin A2uiBasicplugin)
add_test(NAME quick-inputs COMMAND tst-quick-inputs)
set_tests_properties(quick-inputs PROPERTIES ENVIRONMENT
    "QT_QPA_PLATFORM=offscreen;QT_QUICK_CONTROLS_STYLE=Basic;QT_QUICK_BACKEND=software")

foreach(test IN ITEMS navigation lifetime)
    qt_add_executable(tst-quick-${test} tst_${test}.cpp mocksource.h)
    target_link_libraries(tst-quick-${test} PRIVATE A2uiQuick Qt6::Test Qt6::QuickControls2 Qt6::Network)
    target_compile_definitions(tst-quick-${test} PRIVATE A2UI_QML_DIR="${PROJECT_BINARY_DIR}/qml" A2UI_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
    a2ui_target_defaults(tst-quick-${test})
    add_dependencies(tst-quick-${test} A2uiQuickplugin A2uiContractplugin A2uiBasicplugin)
    add_test(NAME quick-${test} COMMAND tst-quick-${test})
    set_tests_properties(quick-${test} PROPERTIES ENVIRONMENT
        "QT_QPA_PLATFORM=offscreen;QT_QUICK_CONTROLS_STYLE=Basic;QT_QUICK_BACKEND=software")
endforeach()

target_sources(tst-quick-navigation PRIVATE tst_navigation.h)

qt_add_executable(tst-quick-catalog tst_catalog.cpp tst_catalog.h)
target_link_libraries(tst-quick-catalog PRIVATE A2uiSampleCatalog Qt6::Test Qt6::QuickControls2)
target_compile_definitions(tst-quick-catalog PRIVATE A2UI_QML_DIR="${PROJECT_BINARY_DIR}/qml")
a2ui_target_defaults(tst-quick-catalog)
add_dependencies(tst-quick-catalog A2uiQuickplugin A2uiContractplugin A2uiBasicplugin)
add_test(NAME quick-catalog COMMAND tst-quick-catalog)
set_tests_properties(quick-catalog PROPERTIES ENVIRONMENT
    "QT_QPA_PLATFORM=offscreen;QT_QUICK_CONTROLS_STYLE=Basic;QT_QUICK_BACKEND=software")

qt_add_executable(tst-quick-containment tst_containment.cpp tst_containment.h)
target_link_libraries(tst-quick-containment PRIVATE A2uiQuick Qt6::Test Qt6::QuickControls2)
target_compile_definitions(tst-quick-containment PRIVATE A2UI_QML_DIR="${PROJECT_BINARY_DIR}/qml")
a2ui_target_defaults(tst-quick-containment)
add_dependencies(tst-quick-containment A2uiQuickplugin A2uiContractplugin A2uiBasicplugin)
add_test(NAME quick-containment COMMAND tst-quick-containment)
set_tests_properties(quick-containment PROPERTIES ENVIRONMENT
    "QT_QPA_PLATFORM=offscreen;QT_QUICK_CONTROLS_STYLE=Basic;QT_QUICK_BACKEND=software")

qt_add_executable(tst-quick-regressions tst_regressions.cpp mocksource.h)
target_link_libraries(tst-quick-regressions PRIVATE A2uiQuick Qt6::Test Qt6::QuickControls2 Qt6::Network)
target_compile_definitions(tst-quick-regressions PRIVATE A2UI_QML_DIR="${PROJECT_BINARY_DIR}/qml")
a2ui_target_defaults(tst-quick-regressions)
add_dependencies(tst-quick-regressions A2uiQuickplugin A2uiContractplugin A2uiBasicplugin)
add_test(NAME quick-regressions COMMAND tst-quick-regressions)
set_tests_properties(quick-regressions PROPERTIES TIMEOUT 90 ENVIRONMENT
    "QT_QPA_PLATFORM=offscreen;QT_QUICK_CONTROLS_STYLE=Basic;QT_QUICK_BACKEND=software")

qt_add_executable(tst-quick-editobserver tst_editobserver.cpp mocksource.h)
target_link_libraries(tst-quick-editobserver PRIVATE A2uiQuick Qt6::Test Qt6::QuickControls2)
target_compile_definitions(tst-quick-editobserver PRIVATE A2UI_QML_DIR="${PROJECT_BINARY_DIR}/qml")
a2ui_target_defaults(tst-quick-editobserver)
add_dependencies(tst-quick-editobserver A2uiQuickplugin A2uiContractplugin A2uiBasicplugin)
add_test(NAME quick-editobserver COMMAND tst-quick-editobserver)
set_tests_properties(quick-editobserver PROPERTIES TIMEOUT 60 ENVIRONMENT
    "QT_QPA_PLATFORM=offscreen;QT_QUICK_CONTROLS_STYLE=Basic;QT_QUICK_BACKEND=software")

qt_add_executable(tst-quick-text-data tst_text_data.cpp mocksource.h textaudit.h)
target_link_libraries(tst-quick-text-data PRIVATE A2uiSampleCatalog Qt6::Test Qt6::QuickControls2 Qt6::Network)
target_compile_definitions(tst-quick-text-data PRIVATE A2UI_QML_DIR="${PROJECT_BINARY_DIR}/qml")
a2ui_target_defaults(tst-quick-text-data)
add_dependencies(tst-quick-text-data A2uiQuickplugin A2uiContractplugin A2uiBasicplugin)
add_test(NAME quick-text-data COMMAND tst-quick-text-data)
set_tests_properties(quick-text-data PROPERTIES TIMEOUT 90 ENVIRONMENT
    "QT_QPA_PLATFORM=offscreen;QT_QUICK_CONTROLS_STYLE=Basic;QT_QUICK_BACKEND=software")

qt_add_executable(tst-quick-withdrawal tst_withdrawal.cpp)
target_link_libraries(tst-quick-withdrawal PRIVATE A2uiQuick Qt6::Test Qt6::QuickControls2)
target_compile_definitions(tst-quick-withdrawal PRIVATE A2UI_QML_DIR="${PROJECT_BINARY_DIR}/qml")
a2ui_target_defaults(tst-quick-withdrawal)
add_dependencies(tst-quick-withdrawal A2uiQuickplugin A2uiContractplugin A2uiBasicplugin)
add_test(NAME quick-withdrawal COMMAND tst-quick-withdrawal)
set_tests_properties(quick-withdrawal PROPERTIES TIMEOUT 90 ENVIRONMENT
    "QT_QPA_PLATFORM=offscreen;QT_QUICK_CONTROLS_STYLE=Basic;QT_QUICK_BACKEND=software")

if(A2UI_HAS_MULTIMEDIA)
    target_link_libraries(tst-quick-withdrawal PRIVATE Qt6::Multimedia)
    target_compile_definitions(tst-quick-withdrawal PRIVATE A2UI_TEST_MULTIMEDIA=1)
endif()

qt_add_executable(tst-quick-release-api tst_release_api.cpp)
target_link_libraries(tst-quick-release-api PRIVATE Qt6::QuickTest A2uiQuick Qt6::Test Qt6::QuickControls2)
target_compile_definitions(tst-quick-release-api PRIVATE A2UI_QML_DIR="${PROJECT_BINARY_DIR}/qml" A2UI_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
a2ui_target_defaults(tst-quick-release-api)
add_dependencies(tst-quick-release-api A2uiQuickplugin A2uiContractplugin A2uiBasicplugin)
add_test(NAME quick-release-api COMMAND tst-quick-release-api)
set_tests_properties(quick-release-api PROPERTIES TIMEOUT 120 ENVIRONMENT
    "QT_QPA_PLATFORM=offscreen;QT_QUICK_CONTROLS_STYLE=Basic;QT_QUICK_BACKEND=software")

qt_add_executable(tst-mediaformat tst_mediaformat.cpp)
target_link_libraries(tst-mediaformat PRIVATE A2uiContract Qt6::Test)
a2ui_target_defaults(tst-mediaformat)
add_test(NAME mediaformat COMMAND tst-mediaformat)

if(A2UI_HAS_MULTIMEDIA)
    qt_add_executable(tst-media tst_media.cpp)
    target_link_libraries(tst-media PRIVATE A2uiQuick Qt6::Test Qt6::Multimedia)
    target_compile_definitions(tst-media PRIVATE A2UI_QML_DIR="${PROJECT_BINARY_DIR}/qml")
    a2ui_target_defaults(tst-media)
    add_dependencies(tst-media A2uiQuickplugin A2uiContractplugin A2uiBasicplugin)
    add_test(NAME media COMMAND tst-media)
    set(media_environment "QT_QPA_PLATFORM=offscreen;QT_QUICK_CONTROLS_STYLE=Basic;QT_QUICK_BACKEND=software")
    # Qt's FFmpeg plugin leaks its custom I/O context for every QIODevice source
    # before 6.12.1 (QTBUG-151185). Only allocations inside that plugin are ignored.
    if(A2UI_SANITIZE AND Qt6Multimedia_VERSION VERSION_LESS 6.12.1)
        list(APPEND media_environment "LSAN_OPTIONS=suppressions=${CMAKE_CURRENT_SOURCE_DIR}/qt-ffmpeg-leak.supp")
    endif()
    set_tests_properties(media PROPERTIES TIMEOUT 120 ENVIRONMENT "${media_environment}")
endif()

foreach(test IN ITEMS accessibility readability)
    qt_add_executable(tst-quick-${test} tst_${test}.cpp)
    target_link_libraries(tst-quick-${test} PRIVATE A2uiQuick Qt6::Test Qt6::QuickControls2)
    target_compile_definitions(tst-quick-${test} PRIVATE A2UI_QML_DIR="${PROJECT_BINARY_DIR}/qml")
    a2ui_target_defaults(tst-quick-${test})
    add_dependencies(tst-quick-${test} A2uiQuickplugin A2uiContractplugin A2uiBasicplugin)
    add_test(NAME quick-${test} COMMAND tst-quick-${test})
    set_tests_properties(quick-${test} PROPERTIES TIMEOUT 120 ENVIRONMENT
        "QT_QPA_PLATFORM=offscreen;QT_QUICK_CONTROLS_STYLE=Basic;QT_QUICK_BACKEND=software")
endforeach()

qt_add_executable(tst-list-scaling tst_list_scaling.cpp)
target_link_libraries(tst-list-scaling PRIVATE A2uiQuick Qt6::Test Qt6::QuickControls2)
target_compile_definitions(tst-list-scaling PRIVATE
    A2UI_QML_DIR="${PROJECT_BINARY_DIR}/qml" A2UI_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
a2ui_target_defaults(tst-list-scaling)
add_dependencies(tst-list-scaling A2uiQuickplugin A2uiContractplugin A2uiBasicplugin)
add_test(NAME list-scaling COMMAND tst-list-scaling)
set_tests_properties(list-scaling PROPERTIES TIMEOUT 60 ENVIRONMENT
    "QT_QPA_PLATFORM=offscreen;QT_QUICK_CONTROLS_STYLE=Basic;QT_QUICK_BACKEND=software")
