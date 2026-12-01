// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

import QtQuick
import QtQuick.Controls as Controls
import A2UI.Contract

Controls.Control {
    id: root
    required property Node node
    property bool video: false
    readonly property real contractMargin: 8
    readonly property string url: node.props.url ?? ""
    readonly property string title: node.props.title ?? (video ? qsTr("Video") : qsTr("Audio"))
    readonly property string description: node.props.description ?? ""
    readonly property bool playbackEnabled: false
    readonly property alias guard: guard
    implicitWidth: 320
    implicitHeight: content.implicitHeight + topPadding + bottomPadding
    padding: 12
    MediaGuard { id: guard; source: root.url }
    background: Rectangle {
        color: root.palette.alternateBase
        border.color: root.palette.mid
        radius: 6
    }
    contentItem: Column {
        id: content
        spacing: 8
        Item {
            visible: root.video
            width: parent.width
            height: visible ? Math.min(240, width * 9 / 16) : 0
            SafeImage {
                id: poster
                objectName: "mediaPoster"
                anchors.fill: parent
                source: root.video ? root.node.props.posterUrl ?? "" : ""
                fit: "contain"
            }
            Controls.Label {
                anchors.centerIn: parent
                visible: !poster.ready
                text: qsTr("Video preview unavailable")
                color: root.palette.placeholderText
            }
        }
        Controls.Label {
            width: parent.width
            text: root.title
            textFormat: Text.PlainText
            wrapMode: Text.WordWrap
            font.bold: true
        }
        Controls.Label {
            width: parent.width
            visible: !!text
            text: root.description
            textFormat: Text.PlainText
            wrapMode: Text.WordWrap
        }
        Row {
            spacing: 8
            width: parent.width
            Controls.Button {
                objectName: "mediaPlay"
                text: qsTr("Play")
                enabled: false
                Accessible.name: qsTr("Play")
            }
            Controls.Slider {
                objectName: "mediaSeek"
                width: Math.max(0, parent.width - 100)
                enabled: false
                Accessible.name: qsTr("Seek")
            }
        }
        Controls.Label {
            width: parent.width
            text: qsTr("Playback unavailable")
            wrapMode: Text.WordWrap
            color: root.palette.placeholderText
        }
    }
}
