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
    SystemPalette { id: applicationColors }
    readonly property bool usesApplicationBevel: Qt.colorEqual(palette.dark, applicationColors.dark)
    readonly property color activeText: Typography.contrastingText(palette.highlight,
        [palette.highlightedText, palette.windowText, palette.base, palette.shadow])
    implicitWidth: Math.max(100, button.implicitWidth)
    implicitHeight: content.implicitHeight
    contentItem: Column {
        id: content
        spacing: 8
        Controls.Button {
            id: button
            palette.dark: root.usesApplicationBevel ? root.palette.highlight : root.palette.dark
            palette.brightText: root.usesApplicationBevel ? root.activeText : root.palette.brightText
            objectName: "actionControl"
            width: root.availableWidth
            implicitHeight: Math.max(44, implicitContentHeight + topPadding + bottomPadding)
            highlighted: root.node.props.variant === "primary"
            flat: root.node.props.variant === "borderless"
            enabled: root.node.props.isValid !== false
            contentItem: Item {
                readonly property color preferredColor: button.checked || button.highlighted ? button.palette.brightText
                    : button.flat && !button.down ? (button.visualFocus ? button.palette.highlight : button.palette.windowText)
                    : button.palette.buttonText
                palette.windowText: button.enabled ? Typography.contrastingText(
                    button.background?.visible === false ? button.palette.window : (button.background?.color ?? button.palette.button),
                    [preferredColor, button.palette.highlightedText, button.palette.buttonText,
                        button.palette.windowText, button.palette.text, button.palette.base, button.palette.shadow]) : preferredColor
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
