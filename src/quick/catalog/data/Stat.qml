// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

import QtQuick
import QtQuick.Shapes
import QtQuick.Controls as Controls
import A2UI.Contract

Controls.Control {
    id: root
    required property Node node
    readonly property real contractMargin: 8
    padding: 12
    implicitWidth: Math.max(value.implicitWidth, label.implicitWidth, trend.implicitWidth) + leftPadding + rightPadding
    implicitHeight: content.implicitHeight + topPadding + bottomPadding
    background: Rectangle { color: root.palette.alternateBase; border.color: root.palette.mid }
    contentItem: Column {
        id: content
        spacing: 4
        Controls.Label {
            id: label
            text: root.node.props.label ?? ""
            textFormat: Text.PlainText
            width: parent.width
            elide: Text.ElideRight
        }
        Controls.Label {
            id: value
            text: typeof root.node.props.value === "number" ? Number(root.node.props.value).toLocaleString(Qt.locale(), 'g', 8) : String(root.node.props.value ?? "")
            font.bold: true
            textFormat: Text.PlainText
            width: parent.width
            elide: Text.ElideRight
            Accessible.name: label.text + ": " + text
        }
        Controls.Label {
            id: trend
            readonly property real amount: root.node.props.trend ?? 0
            visible: root.node.props.trend !== undefined
            leftPadding: arrow.width + 6
            text: Number(amount).toLocaleString(Qt.locale(), 'g', 4)
            textFormat: Text.PlainText
            Accessible.name: amount > 0 ? qsTr("Increase %1").arg(text) : amount < 0 ? qsTr("Decrease %1").arg(text) : qsTr("Unchanged")
            Shape {
                id: arrow
                objectName: "statTrendArrow"
                width: 12
                height: 12
                anchors.left: parent.left
                anchors.verticalCenter: parent.verticalCenter
                rotation: trend.amount < 0 ? 180 : trend.amount === 0 ? 90 : 0
                preferredRendererType: Shape.CurveRenderer
                Accessible.ignored: true
                ShapePath {
                    strokeColor: root.palette.text
                    strokeWidth: 2
                    fillColor: "transparent"
                    startX: 6; startY: 11
                    PathLine { x: 6; y: 1 }
                    PathMove { x: 1; y: 6 }
                    PathLine { x: 6; y: 1 }
                    PathLine { x: 11; y: 6 }
                }
            }
        }
    }
}
