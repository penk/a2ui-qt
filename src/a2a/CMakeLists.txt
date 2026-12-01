# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

add_library(A2uiA2a codec.cpp codec.h)
target_link_libraries(A2uiA2a PUBLIC A2uiCore Qt6::Core)
a2ui_library(A2uiA2a a2uia2a)
