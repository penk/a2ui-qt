// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

import QtQuick
import QtQuick.Controls as Controls
import A2UI.Contract

Controls.Control {
    id: root
    required property Node node
    // The trigger replaces this item in its parent, with a visual leaf margin.
    readonly property real contractMargin: 8
    readonly property alias popup: dialog
    implicitWidth: trigger.implicitWidth
    implicitHeight: trigger.implicitHeight
    contentItem: ChildView {
        id: trigger
        node: root.node.props.trigger ?? null
        onItemChanged: observer.refresh()
        // Passive pointer observation also supports a non-control trigger.
        TapHandler { onTapped: dialog.open() }
    }
    ActivationObserver {
        id: observer
        target: trigger
        onActivated: dialog.open()
    }
    Controls.Popup {
        id: dialog
        font: Typography.resolved(root.font)
        palette: root.palette
        parent: root.ViewContext.popupArea ?? root
        anchors.centerIn: parent
        width: Math.min(560, Math.max(0, (parent?.width ?? 600) - 32))
        implicitHeight: closeButton.implicitHeight + body.implicitHeight + 8 + topPadding + bottomPadding
        height: Math.min(implicitHeight, Math.max(0, (parent?.height ?? 600) - 32))
        padding: 16
        modal: true
        dim: true
        focus: true
        closePolicy: Controls.Popup.CloseOnEscape | Controls.Popup.CloseOnPressOutside
        onOpened: closeButton.forceActiveFocus()
        onClosed: if (trigger.item) trigger.item.forceActiveFocus()
        contentItem: Column {
            Accessible.role: Accessible.Dialog
            Accessible.name: root.node.props.content?.props.label ?? root.node.props.content?.props.text ?? qsTr("Dialog")
            spacing: 8
            Controls.Button {
                id: closeButton
                objectName: "modalClose"
                text: qsTr("Close")
                Accessible.name: qsTr("Close dialog")
                onClicked: dialog.close()
            }
            Flickable {
                width: dialog.availableWidth
                height: Math.min(body.implicitHeight, Math.max(0, dialog.availableHeight - closeButton.height - 8))
                implicitHeight: body.implicitHeight
                contentWidth: width
                contentHeight: body.implicitHeight
                clip: true
                ChildView {
                    id: body
                    // Popup reparents its content into the window overlay. Keep
                    // the logical ambient ancestry, including host fallbacks.
                    ViewContext.contextItem: root
                    width: dialog.availableWidth
                    height: implicitHeight
                    node: dialog.visible ? root.node.props.content ?? null : null
                }
            }
        }
    }
    onVisibleChanged: if (!visible) dialog.close()
    Component.onDestruction: dialog.close()
}
