// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

import QtQuick
import QtQuick.Controls as Controls
import A2UI.Contract

Controls.Control {
    id: root
    required property Node node
    readonly property real contractMargin: 8
    readonly property string url: node.props.url ?? ""
    readonly property string variant: node.props.variant ?? "mediumFeature"
    readonly property string fit: node.props.fit ?? "fill"
    readonly property bool ready: image.ready
    readonly property string description: node.props.description ?? ""
    implicitWidth: variant === "icon" ? 24 : variant === "avatar" ? 40
        : variant === "smallFeature" ? 100 : variant === "largeFeature" || variant === "header" ? 400 : 240
    implicitHeight: variant === "icon" ? 24 : variant === "avatar" ? 40
        : variant === "smallFeature" ? 100 : variant === "largeFeature" ? 320 : 200
    contentItem: Item {
        Item {
            anchors.centerIn: parent
            readonly property bool compact: root.variant === "icon" || root.variant === "avatar"
            width: compact ? Math.min(parent.width, parent.height, root.implicitWidth) : parent.width
            height: compact ? width : parent.height
            Rectangle {
                anchors.fill: parent
                visible: !image.ready
                color: root.palette.alternateBase
                radius: root.variant === "avatar" ? Math.min(width, height) / 2 : 6
                border.color: root.palette.mid
                Controls.Label {
                    anchors.fill: parent
                    anchors.margins: 4
                    text: Math.min(parent.width, parent.height) < 96 ? "\u25a7" : root.description || qsTr("Image unavailable")
                    textFormat: Text.PlainText
                    color: root.palette.placeholderText
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                    wrapMode: Text.WordWrap
                    elide: Text.ElideRight
                    font.pixelSize: Math.min(parent.width, parent.height) < 96 ? 20 : 14
                    maximumLineCount: Math.max(1, Math.floor((parent.height - 8) / 18))
                    visible: parent.width >= 20 && parent.height >= 20
                }
            }
            SafeImage {
                id: image
                objectName: "safeImage"
                anchors.fill: parent
                source: root.url
                sourceSize: Qt.size(1024, 1024)
                fit: root.fit
                round: root.variant === "avatar"
            }
        }
    }
}
