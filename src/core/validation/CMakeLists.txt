# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

target_sources(A2uiCore PRIVATE
    validation/schema.cpp validation/schema.h validation/schema_internal.h
    validation/schema_compiler.cpp validation/schema_evaluator.cpp
    validation/schema_annotations.cpp validation/schema_decimal.cpp
    validation/schema_formats.cpp validation/schema_registry.cpp validation/schema_regex.cpp)
file(GLOB schema_files CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/third_party/a2ui/specification/v1_0/json/*.json")
list(APPEND schema_files "${PROJECT_SOURCE_DIR}/third_party/a2ui/catalogs/basic/v1/catalog.json")
qt_add_resources(A2uiCore a2ui_schemas OUTPUT_TARGETS schema_targets PREFIX "/a2ui/schemas" FILES ${schema_files}
    BASE "${PROJECT_SOURCE_DIR}/third_party/a2ui")

file(GLOB metaschema_files CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/validation/metaschemas/*.json")
list(FILTER metaschema_files EXCLUDE REGEX "/provenance[.]json$")
qt_add_resources(A2uiCore a2ui_schema_meta OUTPUT_TARGETS meta_targets PREFIX "/a2ui/meta" FILES ${metaschema_files}
    BASE "${CMAKE_CURRENT_SOURCE_DIR}/validation/metaschemas")

set_property(GLOBAL PROPERTY A2uiCore_qml_targets "${schema_targets};${meta_targets}")
