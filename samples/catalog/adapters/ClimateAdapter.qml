// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

import QtQuick
import A2UI.Contract
import "../hmi"

ClimateSetpoint {
    required property Node node
    readonly property real contractMargin: 8
    value: node.props.setpoint ?? 21.5
    label: node.props.label ?? "Cabin temperature"
    onValueEdited: function(value) { node.write("setpoint", value) }
    onConfirmed: node.invokeAction("confirm")
}
