# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

qt_add_executable(tst-a2a-codec tst_codec.cpp)
target_link_libraries(tst-a2a-codec PRIVATE A2uiA2a Qt6::Test)
target_compile_definitions(tst-a2a-codec PRIVATE A2UI_A2A_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures")
a2ui_target_defaults(tst-a2a-codec)
add_test(NAME a2a-codec COMMAND tst-a2a-codec)
set_tests_properties(a2a-codec PROPERTIES TIMEOUT 90)
