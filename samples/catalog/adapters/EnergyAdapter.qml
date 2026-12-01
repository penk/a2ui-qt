// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

import QtQuick
import A2UI.Contract
import "../hmi"

EnergyTile {
    required property Node node
    readonly property real contractMargin: 8
    value: node.props.level ?? 0
    label: node.props.label ?? "Battery reserve"
    status: node.props.status ?? "ready"
}
