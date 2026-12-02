# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

set_source_files_properties(nodes/Accessibility.qml nodes/SurfaceStyle.qml PROPERTIES QT_QML_INTERNAL_TYPE TRUE)
add_library(A2uiQuick)
qt_add_qml_module(A2uiQuick
    OUTPUT_TARGETS A2uiQuick_qml_targets
    DEPENDENCIES QtQuick
    URI A2UI
    VERSION 1.0
    IMPORTS A2UI.Contract
    OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/qml/A2UI"
    SOURCES version.cpp version.h
        surface/a2uisurface.cpp surface/a2uisurface.h surface/surfacecontext.h
        nodes/nodeview.cpp nodes/nodeview.h
        binding/componentsource.cpp binding/componentsource.h
        binding/popupcontainment.cpp binding/popupcontainment.h
        registry/implementationregistry.cpp registry/implementationregistry.h
        registry/a2uibasiccatalog.cpp registry/a2uibasiccatalog.h
        registry/a2uicatalog.cpp registry/a2uicatalog.h
        policy/a2uihost.cpp policy/a2uihost.h
    QML_FILES nodes/Accessibility.qml nodes/SurfaceStyle.qml
)
target_link_libraries(A2uiQuick PUBLIC A2uiCore Qt6::Quick)
target_include_directories(A2uiQuick PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/surface"
    "${CMAKE_CURRENT_SOURCE_DIR}/registry" "${CMAKE_CURRENT_SOURCE_DIR}/policy")
a2ui_library(A2uiQuick a2uiquick)

# Independent customer-facing contract; deliberately has no Core dependency.
find_package(Qt6 6.8 REQUIRED COMPONENTS QuickControls2 Network GLOBAL)
add_subdirectory(contract)
target_link_libraries(A2uiQuick PUBLIC A2uiContract)
add_subdirectory(catalog/basic)
target_link_libraries(A2uiQuick PUBLIC A2uiBasic Qt6::Network)
if(A2UI_SANITIZE)
    target_compile_options(A2uiContract PUBLIC -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(A2uiContract PUBLIC -fsanitize=address,undefined)
endif()

include("${PROJECT_SOURCE_DIR}/cmake/A2uiQml.cmake")
a2ui_qml_link(A2uiQuick Quick)
