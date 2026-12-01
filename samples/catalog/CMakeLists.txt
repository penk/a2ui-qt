# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

add_library(A2uiSampleCatalog catalogsample.cpp catalogsample.h)
target_link_libraries(A2uiSampleCatalog PUBLIC A2uiQuick)
target_include_directories(A2uiSampleCatalog PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
# The two HMI files are bundled byte-for-byte with their separate adapters.
qt_add_resources(A2uiSampleCatalog hmi PREFIX /hmi FILES
    hmi/ClimateSetpoint.qml hmi/EnergyTile.qml
    adapters/ClimateAdapter.qml adapters/EnergyAdapter.qml
    schemas/Climate.schema.json schemas/Energy.schema.json)
