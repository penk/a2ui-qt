// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

import QtQuick
import QtQuick.Controls as Controls
import QtQuick.Shapes
import A2UI.Contract

Controls.Control {
    id: root
    required property Node node
    readonly property real contractMargin: 8
    readonly property var name: node.props.name ?? ""
    readonly property bool customPath: typeof node.props.name === "object" && node.props.name !== null
    readonly property string pathData: customPath ? SafeSvg.prepare(String(node.props.name.svgPath ?? "")) : ""
    readonly property string glyph: Symbols.glyphs[String(node.props.name)] ?? "\u25a1"
    implicitWidth: 24
    implicitHeight: 24
    FontLoader { id: symbols; source: "fonts/MaterialSymbolsSubset.ttf" }
    contentItem: Item {
        Text {
            anchors.fill: parent
            visible: !root.customPath
            text: root.glyph
            textFormat: Text.PlainText
            font.family: symbols.name
            font.pixelSize: Math.min(width, height)
            color: root.palette.windowText
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
        Shape {
            visible: root.customPath && root.pathData !== ""
            width: 24; height: 24
            anchors.centerIn: parent
            scale: Math.min(parent.width, parent.height) / 24
            ShapePath {
                strokeWidth: -1
                fillColor: root.palette.windowText
                PathSvg { path: root.pathData }
            }
        }
    }
}
