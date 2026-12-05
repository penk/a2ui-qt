# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

"""Configure-only regressions for package discovery and subdirectory isolation."""
import argparse
from pathlib import Path
import subprocess
import tempfile

p = argparse.ArgumentParser()
p.add_argument('--source', required=True)
p.add_argument('--qt-dir', required=True)
for component in ('data', 'graphs', 'a2a', 'mcp'):
    p.add_argument('--' + component, required=True, choices=('0', '1'))
a = p.parse_args()
source = Path(a.source)
built = {'McpQuick': a.mcp == '1', 'Mcp': a.mcp == '1', 'A2a': a.a2a == '1', 'Data': a.data == '1', 'DataGraphs': a.graphs == '1'}
exports = 'Core Contract Basic Quick Transport ' + ' '.join(name for name, enabled in built.items() if enabled)
print('Optional exports:', built, flush=True)


def run(case, text, success=True, diagnostic=None):
    with tempfile.TemporaryDirectory(prefix='a2ui-config-') as tmp:
        work = Path(tmp)
        (work / 'CMakeLists.txt').write_text(
            'cmake_minimum_required(VERSION 3.24)\nproject(Probe LANGUAGES CXX)\n'
            + text)
        result = subprocess.run(['cmake', '-S', str(work), '-B', str(work / 'build'),
                                 '-G', 'Ninja', f'-DQt6_DIR={a.qt_dir}'],
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        print(f'{case}: exit {result.returncode}\n{result.stdout}', flush=True)
        return ((result.returncode == 0) == success
                and (diagnostic is None or diagnostic in result.stdout))


def expect(component, available):
    condition = 'NOT ' if available else ''
    return f'''
if({condition}A2ui_{component}_FOUND)
    message(FATAL_ERROR "Incorrect {component} availability")
endif()
'''


# Generate just the package metadata. Empty exports isolate discovery from linking.
package = f'''
include(CMakePackageConfigHelpers)
set(A2UI_INSTALL_QMLDIR lib/qml)
set(A2UI_HAS_WEBSOCKETS FALSE)
set(A2UI_HAS_MULTIMEDIA FALSE)
find_package(Qt6 REQUIRED COMPONENTS Core)
math(EXPR _newer_minor "${{Qt6Core_VERSION_MINOR}} + 1")
set(Qt6Core_VERSION_MINOR "${{_newer_minor}}")
configure_package_config_file("{source}/cmake/A2uiConfig.cmake.in"
    "${{CMAKE_BINARY_DIR}}/sdk/A2uiConfig.cmake" INSTALL_DESTINATION lib/cmake/A2ui)
foreach(component {exports})
    file(WRITE "${{CMAKE_BINARY_DIR}}/sdk/A2ui${{component}}Targets.cmake" "")
endforeach()
set(A2ui_DIR "${{CMAKE_BINARY_DIR}}/sdk")
'''
# A binary SDK built with a newer Qt minor must refuse this kit.
results = [run('built-Qt-minimum', package + '''
find_package(A2ui QUIET CONFIG COMPONENTS Core)
if(A2ui_FOUND)
    message(FATAL_ERROR "SDK built with a newer Qt minor accepted this kit")
endif()
''')]
# For other cases use this kit's build version, as a real install would.
package = package.replace('set(Qt6Core_VERSION_MINOR "${_newer_minor}")', '')
results.append(run('optional-Quick-and-repeat', package + '''
set(CMAKE_DISABLE_FIND_PACKAGE_Qt6Quick ON)
find_package(A2ui REQUIRED CONFIG COMPONENTS Core OPTIONAL_COMPONENTS Quick)
if(NOT A2ui_Core_FOUND OR A2ui_Quick_FOUND)
    message(FATAL_ERROR "Optional Quick availability reported incorrectly")
endif()
unset(CMAKE_DISABLE_FIND_PACKAGE_Qt6Quick)
find_package(A2ui REQUIRED CONFIG COMPONENTS Core Quick)
if(NOT A2ui_Core_FOUND OR NOT A2ui_Quick_FOUND)
    message(FATAL_ERROR "Repeated discovery did not recover Quick")
endif()
'''))
results.append(run('consumer-QML-cache', package + '''
set(QML_IMPORT_PATH "host/cache" CACHE STRING "host imports")
set(QML_IMPORT_PATH "host/local")
find_package(A2ui REQUIRED CONFIG COMPONENTS Quick)
find_package(A2ui REQUIRED CONFIG COMPONENTS Quick)
get_property(cached CACHE QML_IMPORT_PATH PROPERTY VALUE)
if(NOT cached STREQUAL "host/cache" OR NOT QML_IMPORT_PATH STREQUAL "host/local")
    message(FATAL_ERROR "Package changed consumer QML_IMPORT_PATH")
endif()
if(NOT A2UI_QML_DIR)
    message(FATAL_ERROR "Package did not export A2UI_QML_DIR")
endif()
'''))
results.append(run('media-disabled-package', package + '''
set(CMAKE_DISABLE_FIND_PACKAGE_Qt6Multimedia ON)
find_package(A2ui REQUIRED CONFIG COMPONENTS Core Contract Basic Quick Transport)
'''))
media_package = package.replace('set(A2UI_HAS_MULTIMEDIA FALSE)', 'set(A2UI_HAS_MULTIMEDIA TRUE)')
results.append(run('media-enabled-package', media_package + '''
set(CMAKE_DISABLE_FIND_PACKAGE_Qt6Multimedia ON)
find_package(A2ui REQUIRED CONFIG COMPONENTS Core Contract Transport OPTIONAL_COMPONENTS Basic Quick)
if(A2ui_Basic_FOUND OR A2ui_Quick_FOUND)
    message(FATAL_ERROR "Playback package accepted missing Multimedia")
endif()
'''))
results.append(run('data-without-Graphs-and-repeat', package + '''
set(CMAKE_DISABLE_FIND_PACKAGE_Qt6Graphs ON)
find_package(A2ui REQUIRED CONFIG COMPONENTS Core OPTIONAL_COMPONENTS Data A2a Mcp DataGraphs)
if(A2ui_DataGraphs_FOUND OR TARGET Qt6::Graphs)
    message(FATAL_ERROR "Data incorrectly requires Graphs")
endif()
''' + expect('Data', built['Data']) + expect('A2a', built['A2a']) + '''
unset(CMAKE_DISABLE_FIND_PACKAGE_Qt6Graphs)
find_package(A2ui REQUIRED CONFIG COMPONENTS Core OPTIONAL_COMPONENTS DataGraphs)
''' + expect('DataGraphs', built['DataGraphs'])))
results.append(run('data-without-Multimedia', package + '''
set(CMAKE_DISABLE_FIND_PACKAGE_Qt6Multimedia ON)
find_package(A2ui REQUIRED CONFIG COMPONENTS Core OPTIONAL_COMPONENTS Data DataGraphs A2a Mcp McpQuick)
''' + ''.join(expect(component, enabled) for component, enabled in built.items())))
results.append(run('data-with-missing-built-Multimedia', media_package + '''
set(CMAKE_DISABLE_FIND_PACKAGE_Qt6Multimedia ON)
find_package(A2ui REQUIRED CONFIG COMPONENTS Core Contract Transport
    OPTIONAL_COMPONENTS A2a Mcp Basic Quick Data DataGraphs)
if(A2ui_Basic_FOUND OR A2ui_Quick_FOUND OR A2ui_Data_FOUND OR A2ui_DataGraphs_FOUND)
    message(FATAL_ERROR "Data accepted an unavailable Basic dependency")
endif()
''' + expect('A2a', built['A2a']) + expect('Mcp', built['Mcp'])))
results.append(run('A2a-headless-with-other-exports', package + '''
set(CMAKE_DISABLE_FIND_PACKAGE_Qt6Network ON)
set(CMAKE_DISABLE_FIND_PACKAGE_Qt6Gui ON)
set(CMAKE_DISABLE_FIND_PACKAGE_Qt6Quick ON)
set(CMAKE_DISABLE_FIND_PACKAGE_Qt6Multimedia ON)
set(CMAKE_DISABLE_FIND_PACKAGE_Qt6Graphs ON)
find_package(A2ui REQUIRED CONFIG COMPONENTS Core OPTIONAL_COMPONENTS A2a Mcp)
if(NOT A2ui_Core_FOUND OR TARGET Qt6::Gui OR TARGET Qt6::Network)
    message(FATAL_ERROR "A2a discovery is not headless")
endif()
''' + expect('A2a', built['A2a']) + expect('Mcp', built['Mcp'])))
results.append(run('McpQuick-contract-only', package + '''
set(CMAKE_DISABLE_FIND_PACKAGE_Qt6Multimedia ON)
find_package(A2ui REQUIRED CONFIG COMPONENTS Core OPTIONAL_COMPONENTS McpQuick)
if(TARGET A2ui::Quick OR TARGET A2ui::Mcp OR A2ui_Quick_FOUND OR A2ui_Mcp_FOUND)
    message(FATAL_ERROR "McpQuick pulled in an unrelated module")
endif()
''' + expect('McpQuick', built['McpQuick'])))
absent = package + '''
foreach(component A2a Mcp McpQuick Data DataGraphs)
    file(REMOVE "${CMAKE_BINARY_DIR}/sdk/A2ui${component}Targets.cmake")
endforeach()
'''
results.append(run('optional-modules-not-built', absent + '''
find_package(A2ui REQUIRED CONFIG COMPONENTS Core OPTIONAL_COMPONENTS A2a Mcp McpQuick Data DataGraphs)
if(A2ui_A2a_FOUND OR A2ui_Mcp_FOUND OR A2ui_McpQuick_FOUND OR A2ui_Data_FOUND OR A2ui_DataGraphs_FOUND)
    message(FATAL_ERROR "An absent optional module was reported as available")
endif()
'''))
results.append(run('optional-Graphs-missing-Data-export', package + '''
file(REMOVE "${CMAKE_BINARY_DIR}/sdk/A2uiDataTargets.cmake")
find_package(A2ui REQUIRED CONFIG COMPONENTS Core OPTIONAL_COMPONENTS A2a Mcp DataGraphs)
if(A2ui_Data_FOUND OR A2ui_DataGraphs_FOUND)
    message(FATAL_ERROR "DataGraphs accepted a missing Data export")
endif()
'''))
for component in ('A2a', 'Mcp', 'McpQuick', 'Data', 'DataGraphs'):
    results.append(run('required-module-not-built-' + component,
                       absent + f'find_package(A2ui REQUIRED CONFIG COMPONENTS {component})\n',
                       success=False, diagnostic=f'A2ui component was not built: {component}'))
    if not built[component]:
        results.append(run('required-unbuilt-export-' + component,
                           package + f'find_package(A2ui REQUIRED CONFIG COMPONENTS {component})\n',
                           success=False, diagnostic=f'A2ui component was not built: {component}'))
subdirectory = f'''
set(A2UI_BUILD_TESTS OFF CACHE BOOL "")
set(A2UI_BUILD_TOOLS OFF CACHE BOOL "")
set(A2UI_BUILD_SAMPLES OFF CACHE BOOL "")
set(A2UI_INSTALL OFF CACHE BOOL "")
add_subdirectory("{source}" a2ui)
file(WRITE "${{CMAKE_BINARY_DIR}}/parent.cpp" "int parent() {{ return 1; }}")
add_library(parent "${{CMAKE_BINARY_DIR}}/parent.cpp")
get_target_property(kind parent TYPE)
if(NOT kind STREQUAL STATIC_LIBRARY)
    message(FATAL_ERROR "Subproject changed parent's default library type")
endif()
get_property(cached CACHE BUILD_SHARED_LIBS PROPERTY TYPE SET)
if(cached)
    message(FATAL_ERROR "Subproject created global BUILD_SHARED_LIBS cache entry")
endif()
'''
results.append(run('parent-library-default', subdirectory))
results.append(run('static-library-exports',
                   'set(BUILD_SHARED_LIBS OFF)\n'
                   + f'set(A2UI_WITH_MCP {"ON" if built["Mcp"] else "OFF"} CACHE BOOL "")\n'
                   + f'set(A2UI_WITH_A2A {"ON" if built["A2a"] else "OFF"} CACHE BOOL "")\n'
                   + subdirectory.replace('set(A2UI_INSTALL OFF', 'set(A2UI_INSTALL ON')))
results.append(run('install-disabled-absolute-libdir',
                   'set(CMAKE_INSTALL_LIBDIR "/opt/host/lib")\n' + subdirectory))
results.append(run('data-disabled', 'set(A2UI_WITH_DATA OFF CACHE BOOL "")\n' + subdirectory + '''
if(TARGET A2uiData OR TARGET A2ui::Data OR TARGET A2uiDataGraphs)
    message(FATAL_ERROR "Disabled Data targets exist")
endif()
'''))
results.append(run('mcp-disabled', 'set(A2UI_WITH_MCP OFF CACHE BOOL "")\n' + subdirectory + '''
if(TARGET A2uiMcp OR TARGET A2ui::Mcp OR TARGET A2uiMcpQuick OR TARGET A2ui::McpQuick)
    message(FATAL_ERROR "Disabled Mcp targets exist")
endif()
'''))
raise SystemExit(0 if all(results) else 1)
