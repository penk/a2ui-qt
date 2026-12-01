# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

add_library(A2uiCockpitHost STATIC cockpithost.cpp cockpithost.h)
target_link_libraries(A2uiCockpitHost PUBLIC A2uiSampleCatalog A2uiTransport Qt6::QuickControls2)
target_include_directories(A2uiCockpitHost PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
qt_add_resources(A2uiCockpitHost cockpit_assets PREFIX /cockpit FILES offline.json PreviewVideo.qml)

if(A2UI_BUILD_SAMPLES)
    qt_add_executable(a2ui-cockpit main.cpp)
    qt_add_qml_module(a2ui-cockpit URI A2uiCockpit VERSION 1.0
        QML_FILES Main.qml TrafficEntry.qml)
    target_link_libraries(a2ui-cockpit PRIVATE A2uiCockpitHost)
    target_compile_definitions(a2ui-cockpit PRIVATE $<$<CONFIG:Debug>:QT_QML_DEBUG>)
    a2ui_target_defaults(a2ui-cockpit)
endif()
