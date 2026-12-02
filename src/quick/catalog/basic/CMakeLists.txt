# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

option(A2UI_WITH_MULTIMEDIA "Build optional Qt Multimedia playback" ON)
set(A2UI_HAS_MULTIMEDIA FALSE)
if(A2UI_WITH_MULTIMEDIA)
    find_package(Qt6 6.8 GLOBAL OPTIONAL_COMPONENTS Multimedia)
    if(TARGET Qt6::Multimedia)
        set(A2UI_HAS_MULTIMEDIA TRUE)
    endif()
endif()
set(A2UI_HAS_MULTIMEDIA ${A2UI_HAS_MULTIMEDIA} CACHE INTERNAL "Media playback available" FORCE)
set(media_sources)
set(media_qml)
if(A2UI_HAS_MULTIMEDIA)
    list(APPEND media_sources mediaplayback.h)
    list(APPEND media_qml MediaPlayer.qml)
    set_source_files_properties(MediaPlayer.qml PROPERTIES QT_QML_INTERNAL_TYPE TRUE)
    set_source_files_properties(media/Video.qml PROPERTIES QT_RESOURCE_ALIAS Video.qml)
    set_source_files_properties(media/AudioPlayer.qml PROPERTIES QT_RESOURCE_ALIAS AudioPlayer.qml)
    set(media_components media/Video.qml media/AudioPlayer.qml)
else()
    set(media_components Video.qml AudioPlayer.qml)
endif()
add_library(A2uiBasic)
# A shared table; an internal type cannot also be a singleton.
set_source_files_properties(Symbols.qml PROPERTIES QT_QML_SINGLETON_TYPE TRUE)
set_source_files_properties(Tabs.qml Modal.qml ${media_components} MediaPlaceholder.qml
    Text.qml Row.qml Column.qml Button.qml TextField.qml Card.qml Icon.qml Divider.qml
    Image.qml List.qml CheckBox.qml ChoicePicker.qml DateTimeInput.qml Slider.qml
    CheckMessages.qml PROPERTIES QT_QML_INTERNAL_TYPE TRUE)
qt_add_qml_module(A2uiBasic
    OUTPUT_TARGETS A2uiBasic_qml_targets
    URI A2UI.Basic VERSION 1.0
    DEPENDENCIES QtQuick
    SOURCES ../../registry/basicresources.cpp ../../registry/basicresources.h privatehelpers.h ${media_sources}
    OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/qml/A2UI/Basic"
    QML_FILES Tabs.qml Modal.qml ${media_components} ${media_qml} MediaPlaceholder.qml Text.qml Row.qml Column.qml Button.qml TextField.qml Card.qml Icon.qml Divider.qml Image.qml Symbols.qml List.qml CheckBox.qml ChoicePicker.qml DateTimeInput.qml Slider.qml CheckMessages.qml
    RESOURCES fonts/MaterialSymbolsSubset.ttf fonts/LICENSE fonts/NOTICE fonts/names.json
)
target_link_libraries(A2uiBasic PUBLIC A2uiContract Qt6::QuickControls2)
if(A2UI_HAS_MULTIMEDIA)
    target_link_libraries(A2uiBasic PRIVATE Qt6::Multimedia)
endif()
a2ui_library(A2uiBasic a2uibasic)

include("${PROJECT_SOURCE_DIR}/cmake/A2uiQml.cmake")
a2ui_qml_link(A2uiBasic Basic)
