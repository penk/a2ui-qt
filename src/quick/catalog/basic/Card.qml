// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

import QtQuick
import QtQuick.Controls as Controls
import A2UI.Contract

Controls.Control {
    id: root
    required property Node node
    readonly property real contractMargin: 8
    readonly property real contractMinimumWidth: child.minimumWidth + leftPadding + rightPadding
    padding: 16
    implicitWidth: Math.max(64, child.implicitWidth + leftPadding + rightPadding)
    implicitHeight: child.implicitHeight + topPadding + bottomPadding
    background: Rectangle {
        color: "transparent"
        radius: 10
        border.width: 1
        border.color: root.palette.mid
    }
    contentItem: ChildView {
        id: child
        node: root.node.props.child ?? null
    }
}
