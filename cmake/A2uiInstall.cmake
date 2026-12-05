# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

include(CMakePackageConfigHelpers)
set(_package_dir "${CMAKE_INSTALL_LIBDIR}/cmake/A2ui")
get_target_property(_transport_definitions A2uiTransport INTERFACE_COMPILE_DEFINITIONS)
set(A2UI_HAS_WEBSOCKETS FALSE)
if("A2UI_HAS_WEBSOCKETS=1" IN_LIST _transport_definitions)
    set(A2UI_HAS_WEBSOCKETS TRUE)
endif()
configure_package_config_file("${PROJECT_SOURCE_DIR}/cmake/A2uiConfig.cmake.in"
    "${PROJECT_BINARY_DIR}/A2uiConfig.cmake" INSTALL_DESTINATION "${_package_dir}")
write_basic_package_version_file("${PROJECT_BINARY_DIR}/A2uiConfigVersion.cmake"
    VERSION ${PROJECT_VERSION} COMPATIBILITY SameMinorVersion)
install(FILES "${PROJECT_BINARY_DIR}/A2uiConfig.cmake" "${PROJECT_BINARY_DIR}/A2uiConfigVersion.cmake"
    DESTINATION "${_package_dir}" COMPONENT Development)

set(_a2ui_install_components Core Contract Basic Quick Transport)
foreach(optional IN ITEMS A2a Mcp McpQuick Data DataGraphs)
    if(TARGET A2ui${optional})
        list(APPEND _a2ui_install_components ${optional})
    endif()
endforeach()
foreach(component IN LISTS _a2ui_install_components)
    set(target A2ui${component})
    get_property(qml_targets GLOBAL PROPERTY ${target}_qml_targets)
    install(TARGETS ${target} ${qml_targets} EXPORT A2ui${component}Targets
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR} COMPONENT Runtime
        LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR} COMPONENT Runtime NAMELINK_COMPONENT Development
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR} COMPONENT Development
        OBJECTS DESTINATION ${CMAKE_INSTALL_LIBDIR}/a2ui-qt/objects COMPONENT Development)
    if(component MATCHES "^(Quick|Contract|Basic|McpQuick|Data|DataGraphs)$")
        qt_query_qml_module(${target} TARGET_PATH module_path QMLDIR module_qmldir
            TYPEINFO module_types QML_FILES module_files QML_FILES_DEPLOY_PATHS module_deploy
            RESOURCES module_resources RESOURCES_DEPLOY_PATHS resource_deploy)
        set(module_dir "${A2UI_INSTALL_QMLDIR}/${module_path}")
        get_filename_component(module_output "${module_qmldir}" DIRECTORY)
        file(RELATIVE_PATH plugin_to_lib "/${module_dir}" "/${CMAKE_INSTALL_LIBDIR}")
        if(APPLE)
            set_target_properties(${target}plugin PROPERTIES INSTALL_RPATH "@loader_path/${plugin_to_lib}")
        elseif(UNIX)
            set_target_properties(${target}plugin PROPERTIES INSTALL_RPATH "$ORIGIN/${plugin_to_lib}")
        endif()
        install(TARGETS ${target}plugin EXPORT A2ui${component}Targets
            LIBRARY DESTINATION "${module_dir}" COMPONENT Runtime
            RUNTIME DESTINATION "${module_dir}" COMPONENT Runtime
            ARCHIVE DESTINATION "${module_dir}" COMPONENT Development)
        install(FILES "${module_qmldir}" DESTINATION "${module_dir}" COMPONENT Runtime)
        install(FILES "${module_types}" DESTINATION "${module_dir}" COMPONENT Development)
        foreach(kind IN ITEMS qml resource)
            if(kind STREQUAL qml)
                set(files ${module_files})
                set(paths ${module_deploy})
            else()
                set(files ${module_resources})
                set(paths ${resource_deploy})
            endif()
            list(LENGTH files count)
            if(count GREATER 0)
                math(EXPR last "${count} - 1")
                foreach(index RANGE ${last})
                    list(GET files ${index} source)
                    list(GET paths ${index} destination)
                    get_filename_component(directory "${destination}" DIRECTORY)
                    get_filename_component(name "${destination}" NAME)
                    # QTP0004 also emits an implicit-import qmldir beside QML
                    # files in subdirectories (documented since Qt 6.8).
                    if(kind STREQUAL qml AND directory)
                        install(FILES "${module_output}/${directory}/qmldir"
                            DESTINATION "${module_dir}/${directory}" COMPONENT Runtime OPTIONAL)
                    endif()
                    install(FILES "${source}" DESTINATION "${module_dir}/${directory}"
                        RENAME "${name}" COMPONENT Runtime)
                endforeach()
            endif()
        endforeach()
        if(NOT BUILD_SHARED_LIBS)
            install(FILES "${PROJECT_SOURCE_DIR}/cmake/import${component}.cpp"
                DESTINATION "${_package_dir}" COMPONENT Development)
        endif()
    endif()
    install(EXPORT A2ui${component}Targets NAMESPACE A2ui::
        DESTINATION "${_package_dir}" COMPONENT Development)
endforeach()

# Explicit public surface. No glob: new implementation headers must not become API.
set(A2UI_PUBLIC_HEADERS
    core/version.h
    core/common/errors.h core/common/limits.h core/common/reactive.h core/common/activation.h
    core/datamodel/jsonpointer.h core/datamodel/datamodel.h core/datamodel/datacontext.h
    core/expressions/evaluation.h core/expressions/expression.h
    core/catalog/catalog.h core/catalog/deferredfunctionresult.h core/validation/schema.h
    core/processing/messageprocessor.h core/processing/surface.h core/processing/rpchandler.h
    core/resolution/node.h core/resolution/componentnode.h core/resolution/childlistmodel.h
    core/resolution/noderesolver.h core/resolution/nodeaction.h core/resolution/resolvedbinding.h
    core/resolution/writablebinding.h core/resolution/genericbinder.h
    quick/version.h quick/surface/a2uisurface.h quick/policy/a2uihost.h
    quick/registry/implementationregistry.h quick/registry/a2uicatalog.h quick/registry/a2uibasiccatalog.h
    quick/contract/node.h quick/contract/nodesource.h quick/contract/childrenmodel.h
    quick/contract/viewfactory.h quick/contract/childview.h
    transport/version.h transport/transport.h transport/jsonltransport.h
    transport/stdiodevice.h transport/transportsession.h)
if(A2UI_HAS_WEBSOCKETS)
    list(APPEND A2UI_PUBLIC_HEADERS transport/websockettransport.h)
endif()
if(A2UI_WITH_A2A)
    list(APPEND A2UI_PUBLIC_HEADERS a2a/a2asession.h)
    install(FILES "${PROJECT_BINARY_DIR}/src/a2a/a2uia2a_export.h"
        DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/a2ui-qt" COMPONENT Development)
endif()
if(A2UI_WITH_MCP)
    list(APPEND A2UI_PUBLIC_HEADERS mcp/types.h mcp/mcptransport.h mcp/mcpclient.h mcp/mcpuibinding.h mcp/stdiotransport.h mcp/httptransport.h)
    install(FILES "${PROJECT_BINARY_DIR}/src/mcp/a2uimcp_export.h"
        DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/a2ui-qt" COMPONENT Development)
endif()
if(TARGET A2uiMcpQuick)
    list(APPEND A2UI_PUBLIC_HEADERS quick/registry/mcpappnotice.h)
    install(FILES "${PROJECT_BINARY_DIR}/src/quick/catalog/mcp/a2uimcpquick_export.h"
        DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/a2ui-qt" COMPONENT Development)
endif()
if(TARGET A2uiData)
    list(APPEND A2UI_PUBLIC_HEADERS quick/registry/a2uidatacatalog.h)
    install(FILES "${PROJECT_BINARY_DIR}/src/quick/catalog/data/a2uidata_export.h"
        DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/a2ui-qt" COMPONENT Development)
endif()
if(TARGET A2uiDataGraphs)
    list(APPEND A2UI_PUBLIC_HEADERS quick/registry/a2uidatagraphs.h)
    install(FILES "${PROJECT_BINARY_DIR}/src/quick/catalog/data/graphs/a2uidatagraphs_export.h"
        DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/a2ui-qt" COMPONENT Development)
endif()
foreach(header IN LISTS A2UI_PUBLIC_HEADERS)
    get_filename_component(directory "${header}" DIRECTORY)
    install(FILES "${PROJECT_SOURCE_DIR}/src/${header}"
        DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/a2ui-qt/${directory}" COMPONENT Development)
endforeach()
install(FILES
    "${PROJECT_BINARY_DIR}/src/core/a2uicore_export.h"
    "${PROJECT_BINARY_DIR}/src/quick/a2uiquick_export.h"
    "${PROJECT_BINARY_DIR}/src/quick/contract/a2uicontract_export.h"
    "${PROJECT_BINARY_DIR}/src/quick/catalog/basic/a2uibasic_export.h"
    "${PROJECT_BINARY_DIR}/src/transport/a2uitransport_export.h"
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/a2ui-qt" COMPONENT Development)
install(FILES "${PROJECT_SOURCE_DIR}/LICENSE" DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/a2ui-qt" COMPONENT Runtime)
install(FILES "${PROJECT_SOURCE_DIR}/NOTICE" DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/a2ui-qt" COMPONENT Runtime OPTIONAL)
install(FILES "${PROJECT_SOURCE_DIR}/src/quick/catalog/basic/fonts/LICENSE"
    "${PROJECT_SOURCE_DIR}/src/quick/catalog/basic/fonts/NOTICE"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/a2ui-qt/MaterialSymbols" COMPONENT Runtime)
# The bundled A2UI schemas/catalog use Apache-2.0; ship the corresponding
# license text without depending on the upstream root license being copied.
install(FILES "${PROJECT_SOURCE_DIR}/LICENSE"
    "${PROJECT_SOURCE_DIR}/cmake/A2UI-NOTICE"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/a2ui-qt/A2UI" COMPONENT Runtime)
install(FILES "${PROJECT_SOURCE_DIR}/src/core/validation/metaschemas/LICENSE"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/a2ui-qt/JSON-Schema" COMPONENT Runtime)
install(FILES "${PROJECT_SOURCE_DIR}/src/core/catalog/functions/UNICODE-LICENSE"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/a2ui-qt/Unicode" COMPONENT Runtime)
