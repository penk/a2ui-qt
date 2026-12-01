// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

import QtQuick
import QtQuick.Controls as C

C.Control {
    id: root
    property real value: 76
    property string label: "Battery reserve"
    property string status: "ready"
    readonly property color accent: status === "warning" ? "#e9a34b" : palette.highlight
    implicitWidth: 300
    implicitHeight: 178
    padding: 20
    background: Rectangle { color: root.palette.alternateBase; radius: 20; border.color: root.palette.mid }
    contentItem: Item {
        C.Label { textFormat: Text.PlainText; text: root.label; font.capitalization: Font.AllUppercase; font.pixelSize: 11; font.letterSpacing: 1.4; opacity: 0.65 }
        C.Label { textFormat: Text.PlainText; y: 28; text: Math.round(root.value) + "%"; font.pixelSize: 40; font.weight: Font.Light }
        C.Label { textFormat: Text.PlainText; anchors.right: parent.right; y: 47; text: root.status === "warning" ? "LOW RESERVE" : "READY"; color: root.accent; font.pixelSize: 10; font.letterSpacing: 1.2 }
        Row {
            y: 91; width: parent.width; spacing: 4
            Repeater { model: 20
                Rectangle { required property int index; width: (parent.width - 76) / 20; height: 13; radius: 3
                    color: index < root.value / 5 ? root.accent : root.palette.mid; opacity: index < root.value / 5 ? 1 : 0.4 }
            }
        }
        C.Label { textFormat: Text.PlainText; y: 115; text: root.status === "warning" ? "Plan a charging stop" : "Estimated range  ·  284 km"; opacity: 0.6; font.pixelSize: 12 }
    }
}
