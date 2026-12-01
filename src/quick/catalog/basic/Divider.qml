// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

import QtQuick
import QtQuick.Controls as Controls
import A2UI.Contract

Controls.Control {
    id: root
    required property Node node
    readonly property real contractMargin: 8
    readonly property string axis: node.props.axis ?? "horizontal"
    implicitWidth: axis === "vertical" ? 1 : 120
    implicitHeight: axis === "vertical" ? 32 : 1
    contentItem: Item {
        Rectangle {
            anchors.centerIn: parent
            width: root.axis === "vertical" ? 1 : root.availableWidth
            height: root.axis === "vertical" ? root.availableHeight : 1
            color: root.palette.mid
        }
    }
}
