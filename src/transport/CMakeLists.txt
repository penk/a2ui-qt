# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

add_library(A2uiTransport version.cpp version.h transport.cpp transport.h
    jsonltransport.cpp jsonltransport.h stdiodevice.cpp stdiodevice.h
    transportsession.cpp transportsession.h)
target_link_libraries(A2uiTransport PUBLIC A2uiCore Qt6::Core)
if(A2UI_WITH_WEBSOCKETS)
    find_package(Qt6 6.8 QUIET GLOBAL COMPONENTS WebSockets)
    if(TARGET Qt6::WebSockets)
        target_sources(A2uiTransport PRIVATE websockettransport.cpp websockettransport.h)
        target_link_libraries(A2uiTransport PRIVATE Qt6::WebSockets)
        target_compile_definitions(A2uiTransport PUBLIC A2UI_HAS_WEBSOCKETS=1)
    endif()
endif()
a2ui_library(A2uiTransport a2uitransport)
if(A2UI_SANITIZE)
    target_compile_options(A2uiTransport PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(A2uiTransport PUBLIC -fsanitize=address,undefined)
endif()
