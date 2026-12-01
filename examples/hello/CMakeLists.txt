# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.24)
project(Hello LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Qt6 6.8 REQUIRED COMPONENTS Quick)
find_package(A2ui REQUIRED COMPONENTS Quick)
qt_standard_project_setup(REQUIRES 6.8)

qt_add_executable(hello main.cpp)
qt_add_qml_module(hello URI HelloModule
    IMPORT_PATH "${A2UI_QML_DIR}" QML_FILES Main.qml)
target_link_libraries(hello PRIVATE A2ui::Quick)
