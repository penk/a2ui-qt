# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

find_package(Qt6 6.8 REQUIRED COMPONENTS Network)
add_library(A2uiA2a codec.cpp codec.h a2asession.cpp a2asession.h)
target_link_libraries(A2uiA2a PUBLIC A2uiCore Qt6::Core)
target_link_libraries(A2uiA2a PRIVATE Qt6::Network)
a2ui_library(A2uiA2a a2uia2a)
