// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

import QtQuick
import QtQuick.Controls as Controls

Column {
    id: root
    property var errors: []
    property var results: []
    spacing: 4
    Repeater {
        model: root.errors ?? []
        Controls.Label {
            required property var modelData
            width: root.width
            text: String(modelData)
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            font.bold: true
        }
    }
    Repeater {
        model: root.results ?? []
        Controls.Label {
            required property var modelData
            readonly property bool hint: modelData.valid === false
                && (modelData.severity === "warning" || modelData.severity === "info")
                && !!modelData.message
            visible: hint
            width: root.width
            text: hint ? (modelData.severity === "warning" ? qsTr("Warning: ") : qsTr("Info: ")) + modelData.message : ""
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            font.italic: true
        }
    }
}
