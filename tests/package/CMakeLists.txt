# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

option(A2UI_PACKAGE_TESTS "Test relocated installs and subdirectory consumers" ${PROJECT_IS_TOP_LEVEL})
if(A2UI_PACKAGE_TESTS AND A2UI_INSTALL)
    add_test(NAME package-relocated COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/run.py"
        --source "${PROJECT_SOURCE_DIR}" --build "${PROJECT_BINARY_DIR}"
        --config "$<CONFIG>" --shared "${BUILD_SHARED_LIBS}" --sanitize "${A2UI_SANITIZE}"
        --version "${PROJECT_VERSION}"
        --qt-dir "${Qt6_DIR}" --compiler "${CMAKE_CXX_COMPILER}"
        --generator "${CMAKE_GENERATOR}" --libdir "${CMAKE_INSTALL_LIBDIR}" --includedir "${CMAKE_INSTALL_INCLUDEDIR}")
    set_tests_properties(package-relocated PROPERTIES LABELS package TIMEOUT 900 RUN_SERIAL TRUE
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_CONTROLS_STYLE=Basic;QT_QUICK_BACKEND=software")
endif()
if(A2UI_PACKAGE_TESTS)
    add_test(NAME package-configure COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/configure.py"
        --source "${PROJECT_SOURCE_DIR}" --qt-dir "${Qt6_DIR}"
        --data "$<TARGET_EXISTS:A2uiData>" --graphs "$<TARGET_EXISTS:A2uiDataGraphs>"
        --a2a "$<TARGET_EXISTS:A2uiA2a>" --mcp "$<TARGET_EXISTS:A2uiMcp>")
    set_tests_properties(package-configure PROPERTIES LABELS package TIMEOUT 180)
endif()
