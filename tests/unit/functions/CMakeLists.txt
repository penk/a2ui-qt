# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

qt_add_executable(tst-functions tst_functions.cpp)
target_link_libraries(tst-functions PRIVATE A2uiCore Qt6::Test)
target_compile_definitions(tst-functions PRIVATE A2UI_FUNCTIONS="${converted}/core/functions.json")
add_dependencies(tst-functions a2ui-conformance-fixtures)
a2ui_target_defaults(tst-functions)
add_test(NAME functions-unit COMMAND tst-functions)
set_tests_properties(functions-unit PROPERTIES LABELS unit)
