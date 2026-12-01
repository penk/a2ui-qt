# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

include_guard(GLOBAL)
# The plugin's reference to qml_register_types pulls registration and QML
# resources out of static archives, including for a C++-only host. Keep import
# code on the link interface so ordinary add_executable also works.
function(a2ui_qml_link target component)
    set_property(GLOBAL PROPERTY ${target}_qml_targets "${${target}_qml_targets}")
    if(NOT BUILD_SHARED_LIBS)
        target_link_libraries(${target} INTERFACE ${target}plugin)
        target_sources(${target} INTERFACE
            "$<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/cmake/import${component}.cpp>"
            "$<INSTALL_INTERFACE:${CMAKE_INSTALL_LIBDIR}/cmake/A2ui/import${component}.cpp>")
    endif()
endfunction()
