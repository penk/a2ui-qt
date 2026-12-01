# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

# Optional TEST-ONLY frozen comparator. Never included by A2uiCore.
if(NOT A2UI_BUILD_TESTS OR NOT A2UI_SCHEMA_CROSSCHECK)
    message(FATAL_ERROR "jsoncons is available only for A2UI_SCHEMA_CROSSCHECK tests")
endif()
include(FetchContent)
find_program(A2UI_PATCH_EXECUTABLE patch REQUIRED)
FetchContent_Declare(jsoncons
    URL https://github.com/danielaparker/jsoncons/archive/refs/tags/v1.10.0.tar.gz
    URL_HASH SHA256=c829350a2eece662beb378143e2ab1c1cbb07d703687bf168626665a8a7d8bc1
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SOURCE_SUBDIR _a2ui_no_upstream_targets)
FetchContent_GetProperties(jsoncons)
if(NOT jsoncons_POPULATED)
    FetchContent_MakeAvailable(jsoncons)
endif()
# Work on a private build-tree copy, including when a source override is supplied.
# Re-extraction avoids mixed old/new patch states and makes reconfigure idempotent.
set(A2UI_JSONCONS_INCLUDE "${CMAKE_CURRENT_BINARY_DIR}/jsoncons-patched/include")
file(REMOVE_RECURSE "${CMAKE_CURRENT_BINARY_DIR}/jsoncons-patched")
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/jsoncons-patched")
file(COPY "${jsoncons_SOURCE_DIR}/include" DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/jsoncons-patched")
foreach(patch IN ITEMS regex unknown-refs bounded-evaluation evaluation-depth)
    execute_process(COMMAND "${A2UI_PATCH_EXECUTABLE}" --batch -p1 -i
        "${CMAKE_CURRENT_LIST_DIR}/patches/jsoncons-${patch}.patch"
        WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/jsoncons-patched"
        RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "jsoncons ${patch} patch failed: ${output}${error}")
    endif()
endforeach()
