# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

add_library(A2uiData)
set(data_qml LineChart.qml BarChart.qml PieChart.qml Sparkline.qml Chart.qml
    ChartAxes.qml ShapePlot.qml Table.qml Grid.qml Stack.qml Progress.qml Stat.qml ChartBackend.qml)
set_source_files_properties(${data_qml} PROPERTIES QT_QML_INTERNAL_TYPE TRUE)
set_source_files_properties(ChartBackend.qml PROPERTIES QT_QML_INTERNAL_TYPE FALSE QT_QML_SINGLETON_TYPE TRUE)
qt_add_qml_module(A2uiData
    OUTPUT_TARGETS A2uiData_qml_targets
    URI A2UI.Data VERSION 1.0
    OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/qml/A2UI/Data"
    SOURCES privatehelpers.h datagrid.cpp datagrid.h chartgeometry.cpp chartgeometry.h tablemodel.cpp tablemodel.h
        ../../registry/a2uidatacatalog.cpp ../../registry/a2uidatacatalog.h
    QML_FILES ${data_qml}
    RESOURCES LineChart.schema.json Sparkline.schema.json BarChart.schema.json PieChart.schema.json Table.schema.json Grid.schema.json Stack.schema.json Progress.schema.json Stat.schema.json
)
target_link_libraries(A2uiData PUBLIC A2uiQuick Qt6::QuickControls2)
a2ui_library(A2uiData a2uidata)
include("${PROJECT_SOURCE_DIR}/cmake/A2uiQml.cmake")
a2ui_qml_link(A2uiData Data)
if(A2UI_WITH_GRAPHS)
    find_package(Qt6 6.8 QUIET COMPONENTS Graphs)
    if(TARGET Qt6::Graphs)
        add_subdirectory(graphs)
    else()
        message(WARNING "A2UI_WITH_GRAPHS requested but Qt6Graphs was not found")
    endif()
endif()
