// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import A2uiViewer.Models 1.0

Item {
    id: pane
    property string source: ""
    property bool dark: false
    property int fontSize: 12
    property color foreground: dark ? "#c6cedb" : "#465268"
    clip: true
    JsonLines { id: lines; source: pane.source; dark: pane.dark }
    ListView {
        id: code
        anchors.fill: parent
        anchors.margins: 8
        model: lines
        reuseItems: true
        boundsBehavior: Flickable.StopAtBounds
        flickableDirection: Flickable.AutoFlickDirection
        contentWidth: Math.max(width, lines.columns * (pane.fontSize * 0.65) + 64)
        ScrollBar.vertical: ScrollBar { }
        ScrollBar.horizontal: ScrollBar { }
        delegate: Row {
            id: codeLine
            required property var tokens
            required property int lineNumber
            height: pane.fontSize + 8
            spacing: 14
            Text { textFormat: Text.PlainText;
                width: 30
                text: parent.lineNumber
                color: pane.dark ? "#647086" : "#9aa5b5"
                horizontalAlignment: Text.AlignRight
                font.family: "Menlo"
                font.pixelSize: pane.fontSize - 1
            }
            Row {
                Repeater {
                    model: codeLine.tokens
                    Text {
                        required property var modelData
                        text: modelData.text
                        textFormat: Text.PlainText
                        color: modelData.color || pane.foreground
                        font.family: "Menlo"
                        font.pixelSize: pane.fontSize
                    }
                }
            }
        }
    }
}
