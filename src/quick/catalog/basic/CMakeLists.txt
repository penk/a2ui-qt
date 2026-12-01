# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

# Discovery only: no player/backend is linked or constructed by the placeholder.
option(A2UI_WITH_MULTIMEDIA "Discover optional Qt Multimedia for future host media services" ON)
if(A2UI_WITH_MULTIMEDIA)
    find_package(Qt6 6.8 QUIET COMPONENTS Multimedia)
endif()
if(TARGET Qt6::Multimedia)
    message(STATUS "A2UI QtMultimedia: found; guarded media placeholders only")
else()
    message(STATUS "A2UI QtMultimedia: unavailable or disabled; guarded media placeholders only")
endif()
add_library(A2uiBasic)
# A shared table; an internal type cannot also be a singleton.
set_source_files_properties(Symbols.qml PROPERTIES QT_QML_SINGLETON_TYPE TRUE)
set_source_files_properties(Tabs.qml Modal.qml Video.qml AudioPlayer.qml MediaPlaceholder.qml
    Text.qml Row.qml Column.qml Button.qml TextField.qml Card.qml Icon.qml Divider.qml
    Image.qml List.qml CheckBox.qml ChoicePicker.qml DateTimeInput.qml Slider.qml
    CheckMessages.qml PROPERTIES QT_QML_INTERNAL_TYPE TRUE)
qt_add_qml_module(A2uiBasic
    OUTPUT_TARGETS A2uiBasic_qml_targets
    URI A2UI.Basic VERSION 1.0
    SOURCES ../../registry/basicresources.cpp ../../registry/basicresources.h privatehelpers.h
    OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/qml/A2UI/Basic"
    QML_FILES Tabs.qml Modal.qml Video.qml AudioPlayer.qml MediaPlaceholder.qml Text.qml Row.qml Column.qml Button.qml TextField.qml Card.qml Icon.qml Divider.qml Image.qml Symbols.qml List.qml CheckBox.qml ChoicePicker.qml DateTimeInput.qml Slider.qml CheckMessages.qml
    RESOURCES fonts/MaterialSymbolsSubset.ttf fonts/LICENSE fonts/NOTICE fonts/names.json
)
target_link_libraries(A2uiBasic PUBLIC A2uiContract Qt6::QuickControls2)
a2ui_library(A2uiBasic a2uibasic)

include("${PROJECT_SOURCE_DIR}/cmake/A2uiQml.cmake")
a2ui_qml_link(A2uiBasic Basic)
