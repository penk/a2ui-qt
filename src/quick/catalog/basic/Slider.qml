// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

import QtQuick
import QtQuick.Controls as Controls
import A2UI.Contract

Controls.Control {
    id: root
    required property Node node
    readonly property real contractMargin: 8
    readonly property alias control: slider
    readonly property alias checkMessages: messages
    readonly property bool isValid: node.props.isValid !== false
    function syncValue() { slider.value = node.props.value ?? slider.from }
    function writeValue(value) {
        node.write("value", value)
        syncValue()
    }
    Connections { target: root.node; function onPropsChanged() { root.syncValue() } }
    Component.onCompleted: syncValue()
    implicitWidth: 240
    implicitHeight: content.implicitHeight
    contentItem: Column {
        id: content
        spacing: 8
        Controls.Label {
            width: root.availableWidth
            text: root.node.props.label ?? ""
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            visible: text.length > 0
        }
        Controls.Slider {
            id: slider
            objectName: "input"
            Accessible.role: Accessible.Slider
            // Public Accessible.role contract for value-based controls.
            readonly property real minimumValue: from
            readonly property real maximumValue: to
            width: root.availableWidth
            from: root.node.props.min ?? 0
            to: Math.max(from, root.node.props.max ?? from)
            enabled: to > from
            stepSize: root.node.props.steps > 0 ? (to - from) / root.node.props.steps : 0
            snapMode: stepSize > 0 ? Controls.Slider.SnapAlways : Controls.Slider.NoSnap
            Keys.priority: Keys.BeforeItem
            Keys.onPressed: event => {
                const step = stepSize > 0 ? stepSize : 0.1
                const delta = event.key === Qt.Key_Up ? 1 : event.key === Qt.Key_Down ? -1
                    : event.key === Qt.Key_Right ? (mirrored ? -1 : 1) : event.key === Qt.Key_Left ? (mirrored ? 1 : -1) : 0
                if (!delta && event.key !== Qt.Key_Home && event.key !== Qt.Key_End) return
                // Reconstruct the keyboard step from the range origin so
                // repeated decimal increments do not accumulate native drift.
                const next = event.key === Qt.Key_Home ? from : event.key === Qt.Key_End ? to
                    : Math.max(from, Math.min(to, Number((from + (Math.round((value - from) / step) + delta) * step).toPrecision(15))))
                event.accepted = true
                if (next !== value) {
                    value = next
                    root.writeValue(next)
                }
            }
            onMoved: root.writeValue(value)
        }
        CheckMessages {
            id: messages
            width: root.availableWidth
            errors: root.node.props.validationErrors ?? []
            results: root.node.props.validationResults ?? []
        }
    }
}
