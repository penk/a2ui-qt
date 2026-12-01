// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

import QtQuick
import QtQuick.Controls as Controls
import A2UI.Contract

Controls.Control {
    id: root
    required property Node node
    readonly property real contractMargin: 8
    readonly property alias control: check
    readonly property alias checkMessages: messages
    readonly property bool isValid: node.props.isValid !== false
    implicitWidth: Math.max(40, check.implicitWidth)
    implicitHeight: content.implicitHeight
    contentItem: Column {
        id: content
        spacing: 8
        Controls.CheckBox {
            id: check
            objectName: "input"
            width: root.availableWidth
            contentItem: PlainControlText {
                control: check
                reserveIndicator: true
            }
            text: root.node.props.label ?? ""
            checked: root.node.props.value === true
            onClicked: {
                root.node.write("value", checked)
                // A refused write must not leave a state the model lacks.
                checked = Qt.binding(() => root.node.props.value === true)
            }
            Keys.onReturnPressed: root.node.write("value", !checked)
            Keys.onEnterPressed: root.node.write("value", !checked)
        }
        CheckMessages {
            id: messages
            width: root.availableWidth
            errors: root.node.props.validationErrors ?? []
            results: root.node.props.validationResults ?? []
        }
    }
}
