# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

add_library(A2uiCore version.cpp version.h
    common/errors.cpp common/errors.h common/limits.h common/identifier.cpp common/identifier.h common/reactive.h
    datamodel/jsonpointer.cpp datamodel/jsonpointer.h datamodel/datamodel.cpp datamodel/datamodel.h
    datamodel/datacontext.cpp datamodel/datacontext.h expressions/expression.cpp expressions/expression.h)
target_link_libraries(A2uiCore PUBLIC Qt6::Core)
target_compile_definitions(A2uiCore PRIVATE A2UI_CORE_VERSION="${PROJECT_VERSION}")
a2ui_library(A2uiCore a2uicore)

option(A2UI_SANITIZE "Instrument Core and tests with AddressSanitizer and UBSan" OFF)
if(A2UI_SANITIZE)
    if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
        message(FATAL_ERROR "A2UI_SANITIZE requires Clang or GCC")
    endif()
    target_compile_options(A2uiCore PUBLIC -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(A2uiCore PUBLIC -fsanitize=address,undefined)
endif()
include(validation/CMakeLists.txt)
include(catalog/functions/CMakeLists.txt)

# Functions and the validator list their own sources.
target_sources(A2uiCore PRIVATE catalog/catalog.cpp catalog/catalog.h catalog/deferredfunctionresult.cpp catalog/deferredfunctionresult.h
    processing/peerlifetime.cpp processing/peerlifetime.h processing/surface.cpp processing/surface.h processing/componentgraph.cpp processing/componentgraph.h processing/actions.cpp processing/agentcalls.cpp processing/agentcalls.h processing/rpchandler.cpp processing/rpchandler.h processing/rpc_timer.cpp processing/messageprocessor.cpp processing/messageprocessor.h
    expressions/evaluation.h common/activation.cpp common/activation.h)

include(resolution/CMakeLists.txt)

# Export QObject metadata for the adapter's foreign SurfaceModel QML type.
# Extraction must run in this target's directory; it adds no QML dependency.
qt_extract_metatypes(A2uiCore)
