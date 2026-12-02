# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

message(STATUS "A2UI Data Graphs: binaries using this backend fall under GPLv3 unless a commercial Qt license is used")
add_library(A2uiDataGraphs)
set_source_files_properties(GraphPlot.qml PROPERTIES QT_QML_INTERNAL_TYPE TRUE)
qt_add_qml_module(A2uiDataGraphs
    OUTPUT_TARGETS A2uiDataGraphs_qml_targets
    URI A2UI.Data.Graphs VERSION 1.0
    OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/qml/A2UI/Data/Graphs"
    SOURCES ../../../registry/a2uidatagraphs.cpp ../../../registry/a2uidatagraphs.h
    QML_FILES GraphPlot.qml)
target_link_libraries(A2uiDataGraphs PUBLIC A2uiData PRIVATE Qt6::Graphs)
a2ui_library(A2uiDataGraphs a2uidatagraphs)
include("${PROJECT_SOURCE_DIR}/cmake/A2uiQml.cmake")
a2ui_qml_link(A2uiDataGraphs DataGraphs)
