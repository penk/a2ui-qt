// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

import QtQuick as Quick
import QtQuick.Controls as Controls
import A2UI.Contract

Controls.Control {
    id: root
    required property Node node
    readonly property real contractMargin: 8
    implicitWidth: Math.max(title.implicitWidth, notice.implicitWidth)
    implicitHeight: content.implicitHeight
    contentItem: Quick.Column {
        id: content
        spacing: 8
        Controls.Label {
            id: title
            objectName: "mcpAppTitle"
            width: parent.width
            visible: text.length > 0
            text: root.node.props.title ?? ""
            textFormat: Quick.Text.PlainText
            wrapMode: Quick.Text.Wrap
        }
        Controls.Label {
            id: notice
            objectName: "mcpAppUnsupportedNotice"
            width: parent.width
            text: "This tool provides a web app that this client cannot display"
            textFormat: Quick.Text.PlainText
            wrapMode: Quick.Text.Wrap
        }
    }
}
