// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

import QtQuick
import QtQuick.Controls as Controls
import QtQuick.Shapes
import A2UI.Contract

Controls.Control {
    id: root
    required property Node node
    readonly property real contractMargin: 8
    readonly property bool circular: node.props.circular ?? false
    readonly property bool indeterminate: node.props.indeterminate ?? false
    readonly property real maximum: Math.max(Number.MIN_VALUE, node.props.maximum ?? 100)
    readonly property real value: Math.max(0, Math.min(maximum, node.props.value ?? 0))
    readonly property real fraction: value / maximum
    property real angle: 0
    implicitWidth: circular ? 96 : 240
    implicitHeight: (circular ? 96 : bar.implicitHeight) + (label.text ? label.implicitHeight + 8 : 0)
    Accessible.role: Accessible.ProgressBar
    Accessible.name: node.props.label ?? qsTr("Progress")
    Accessible.description: indeterminate ? qsTr("In progress") : Number(fraction).toLocaleString(Qt.locale(), 'f', 2)
    NumberAnimation on angle {
        from: 0; to: 360; duration: 1200; loops: Animation.Infinite
        running: root.indeterminate && root.visible
    }
    contentItem: Item {
        Controls.ProgressBar {
            id: bar
            width: parent.width
            visible: !root.circular
            from: 0
            to: root.maximum
            value: root.value
            indeterminate: root.indeterminate
            background: Rectangle {
                objectName: "progressTrack"
                implicitHeight: 6
                implicitWidth: 240
                color: root.palette.mid
                radius: height / 2
            }
            contentItem: Item {
                implicitHeight: 6
                implicitWidth: 240
                clip: true
                Rectangle {
                    objectName: "progressFill"
                    x: root.indeterminate ? root.angle / 360 * parent.width : bar.mirrored ? parent.width - width : 0
                    width: parent.width * (root.indeterminate ? .25 : bar.position)
                    height: parent.height
                    radius: height / 2
                    color: root.palette.highlight
                }
            }
        }
        Shape {
            id: ring
            objectName: "progressRing"
            width: parent.width
            height: Math.max(0, parent.height - (label.text ? label.implicitHeight + 8 : 0))
            visible: root.circular
            rotation: root.indeterminate ? root.angle : 0
            preferredRendererType: Shape.GeometryRenderer
            layer.enabled: GraphicsInfo.api !== GraphicsInfo.Software
            layer.samples: 4
            antialiasing: true
            ShapePath {
                strokeWidth: 6
                strokeColor: root.palette.mid
                fillColor: "transparent"
                PathAngleArc { centerX: ring.width / 2; centerY: ring.height / 2; radiusX: Math.max(0, Math.min(ring.width, ring.height) / 2 - 4); radiusY: radiusX; startAngle: 0; sweepAngle: 360 }
            }
            ShapePath {
                strokeWidth: 6
                strokeColor: root.palette.highlight
                fillColor: "transparent"
                PathAngleArc { centerX: ring.width / 2; centerY: ring.height / 2; radiusX: Math.max(0, Math.min(ring.width, ring.height) / 2 - 4); radiusY: radiusX; startAngle: root.indeterminate ? 0 : -90; sweepAngle: root.indeterminate ? 90 : 360 * root.fraction }
            }
        }
        Controls.Label {
            id: label
            objectName: "progressLabel"
            anchors.bottom: parent.bottom
            width: parent.width
            text: root.node.props.label ?? ""
            textFormat: Text.PlainText
            horizontalAlignment: Text.AlignHCenter
            elide: Text.ElideRight
        }
    }
}
