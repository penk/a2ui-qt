# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

add_library(A2uiContract)
qt_add_qml_module(A2uiContract
    OUTPUT_TARGETS A2uiContract_qml_targets
    DEPENDENCIES QtQuick
    URI A2UI.Contract VERSION 1.0
    OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/qml/A2UI/Contract"
    SOURCES activationobserver.h activationobserver.cpp mediaguard.h mediaguard.cpp nodesource.h node.h node.cpp childrenmodel.h childrenmodel.cpp
        viewfactory.h childview.h childview.cpp flexlayout.h flexlayout.cpp
        safemarkdown.h safemarkdown.cpp typography.h editobserver.h editobserver.cpp
        mediaresources.h mediaresources.cpp mediafetch.h mediafetch.cpp mediaformat.h mediaformat.cpp safeimage.h safeimage.cpp safesvg.h safesvg.cpp temporalvalue.h temporalvalue.cpp
    QML_FILES ChildRepeater.qml PlainControlText.qml
)
target_link_libraries(A2uiContract PUBLIC Qt6::Quick Qt6::Network)
a2ui_library(A2uiContract a2uicontract)

include("${PROJECT_SOURCE_DIR}/cmake/A2uiQml.cmake")
a2ui_qml_link(A2uiContract Contract)
