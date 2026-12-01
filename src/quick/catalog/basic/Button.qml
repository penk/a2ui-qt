// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

import QtQuick
import QtQuick.Controls as Controls
import A2UI.Contract

Controls.Control {
    id: root
    required property Node node
    readonly property real contractMargin: 8
    readonly property alias control: button
    readonly property alias checkMessages: messages
    readonly property bool isValid: node.props.isValid !== false
    enabled: node.props.isValid !== false
    implicitWidth: Math.max(100, button.implicitWidth)
    implicitHeight: content.implicitHeight
    contentItem: Column {
        id: content
        spacing: 8
        Controls.Button {
            id: button
            objectName: "actionControl"
            width: root.availableWidth
            implicitHeight: Math.max(44, implicitContentHeight + topPadding + bottomPadding)
            highlighted: root.node.props.variant === "primary"
            flat: root.node.props.variant === "borderless"
            palette.windowText: highlighted ? root.palette.brightText : root.palette.buttonText
            enabled: root.node.props.isValid !== false
            contentItem: Item {
                implicitWidth: child.implicitWidth
                implicitHeight: child.implicitHeight
                ChildView {
                    id: child
                    anchors.centerIn: parent
                    width: Math.min(implicitWidth, parent.width)
                    height: Math.min(implicitHeight, parent.height)
                    node: root.node.props.child ?? null
                }
            }
            onClicked: root.node.invokeAction("action")
        }
        CheckMessages {
            id: messages
            width: root.availableWidth
            errors: root.node.props.validationErrors ?? []
            results: root.node.props.validationResults ?? []
        }
    }
}
