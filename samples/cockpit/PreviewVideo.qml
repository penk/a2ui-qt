// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

import QtQuick
import QtQuick.Controls as C
import A2UI.Contract

C.Control {
    id: root
    required property Node node
    readonly property real contractMargin: 8
    implicitWidth: 300; implicitHeight: 200
    padding: 10
    background: Rectangle { radius: 18; color: "#214b49" }
    contentItem: Item {
        clip: true
        Rectangle { x: parent.width * 0.77; y: 23; width: 30; height: 30; radius: 15; color: "#cdd9ad" }
        Rectangle { x: -32; y: 78; width: 230; height: 120; radius: 48; rotation: -15; color: "#376762" }
        Rectangle { x: 160; y: 100; width: 240; height: 110; radius: 60; rotation: 15; color: "#517f6f" }
        Rectangle { x: 90; y: 101; width: 4; height: 160; rotation: 36; color: "#b9d2b5"; opacity: 0.6 }
        Text { textFormat: Text.PlainText; x: 18; y: 18; text: "THE SCENIC ROUTE"; color: "#e1eee4"; font.pixelSize: 9; font.letterSpacing: 2 }
        Rectangle { x: 14; y: 122; width: parent.width - 28; height: 46; radius: 12; color: "#dc214b49"
            Column { x: 12; y: 9; spacing: 3
                Text { textFormat: Text.PlainText; text: "Discover the lakeside"; color: "#f0f6ed"; font.pixelSize: 13 }
                Text { textFormat: Text.PlainText; text: "Local preview · playback unavailable"; color: "#bdd4c9"; font.pixelSize: 10 }
            }
        }
    }
}
