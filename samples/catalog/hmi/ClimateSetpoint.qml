// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

import QtQuick
import QtQuick.Controls as C

// Existing HMI control: ordinary properties and user-only edit signals.
C.Control {
    id: root
    property real value: 21.5
    property string label: "Cabin temperature"
    property real minimum: 16
    property real maximum: 30
    signal valueEdited(real value)
    signal confirmed()
    implicitWidth: 300
    implicitHeight: 178
    padding: 20
    background: Rectangle { color: root.palette.alternateBase; radius: 20; border.color: root.palette.mid }
    contentItem: Item {
        C.Label { textFormat: Text.PlainText; text: root.label; font.capitalization: Font.AllUppercase; font.pixelSize: 11; font.letterSpacing: 1.4; opacity: 0.65 }
        Rectangle {
            x: 0; y: 38; width: 100; height: 100; radius: 50
            color: "transparent"; border.width: 3; border.color: root.palette.highlight
            C.Label { textFormat: Text.PlainText; anchors.centerIn: parent; text: root.value.toFixed(1) + "°"; font.pixelSize: 32; font.weight: Font.Light }
        }
        Column {
            anchors.right: parent.right; y: 34; spacing: 10
            Row {
                spacing: 8
                C.Button { objectName: "climateMinus"; text: "−"; width: 48; height: 44; font.pixelSize: 24
                    onClicked: root.valueEdited(Math.max(root.minimum, root.value - 0.5)) }
                C.Button { objectName: "climatePlus"; text: "+"; width: 48; height: 44; font.pixelSize: 24
                    onClicked: root.valueEdited(Math.min(root.maximum, root.value + 0.5)) }
            }
            C.Button { objectName: "climateConfirm"; text: "Set comfort"; width: 104; height: 36; onClicked: root.confirmed() }
        }
    }
}
