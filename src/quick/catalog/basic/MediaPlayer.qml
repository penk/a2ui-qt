// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls as Controls
import QtMultimedia
import A2UI.Contract

Controls.Control {
    id: root
    required property Node node
    property bool video: false
    readonly property real contractMargin: 8
    readonly property string url: node.props.url ?? ""
    readonly property bool playbackEnabled: playback.available
    readonly property alias player: playback
    readonly property alias guard: guard
    implicitWidth: 320
    implicitHeight: playbackEnabled ? content.implicitHeight + topPadding + bottomPadding : fallback.implicitHeight
    padding: playbackEnabled ? 12 : 0
    MediaGuard { id: guard; source: root.url }
    MediaPlayback {
        id: playback
        objectName: "mediaPlayback"
        source: root.url
        videoOutput: output
    }
    Loader {
        id: fallback
        anchors.fill: parent
        active: !root.playbackEnabled
        sourceComponent: MediaPlaceholder { node: root.node; video: root.video }
    }
    background: Rectangle {
        visible: root.playbackEnabled
        color: root.palette.alternateBase
        border.color: root.palette.mid
        radius: 6
    }
    contentItem: Column {
        id: content
        visible: root.playbackEnabled
        enabled: root.playbackEnabled
        spacing: 8
        Item {
            width: parent.width
            height: root.video ? width * 9 / 16 : 0
            visible: root.video
            VideoOutput {
                id: output
                objectName: "mediaVideoOutput"
                anchors.fill: parent
                fillMode: VideoOutput.PreserveAspectFit
                visible: playback.position > 0
            }
            SafeImage {
                objectName: "mediaPoster"
                anchors.fill: parent
                source: root.video ? root.node.props.posterUrl ?? "" : ""
                fit: "contain"
                visible: !output.visible
            }
        }
        Controls.Label {
            width: parent.width
            text: root.node.props.title ?? (root.video ? qsTr("Video") : qsTr("Audio"))
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            font.bold: true
        }
        Controls.Label {
            width: parent.width
            text: root.node.props.description ?? ""
            visible: !!text
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
        }
        Controls.Button {
            objectName: "mediaPlay"
            text: playback.buffering ? qsTr("Cancel") : playback.playing ? qsTr("Pause") : qsTr("Play")
            width: Math.min(implicitWidth, parent.width)
            Accessible.name: text
            Accessible.role: Accessible.Button
            onClicked: playback.toggle()
        }
        Controls.Slider {
            objectName: "mediaSeek"
            width: parent.width
            from: 0
            to: Math.max(1, playback.duration)
            stepSize: 1000
            value: playback.position
            enabled: playback.seekable
            Accessible.name: qsTr("Seek")
            Accessible.role: Accessible.Slider
            onMoved: playback.seek(value)
        }
        Controls.Label {
            width: parent.width
            function time(milliseconds: real): string {
                const seconds = Math.floor(milliseconds / 1000)
                return Math.floor(seconds / 60) + ":" + (seconds % 60).toString().padStart(2, "0")
            }
            text: time(playback.position) + " / " + time(playback.duration)
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            Accessible.name: qsTr("Playback time") + " " + text
        }
        Controls.BusyIndicator {
            width: Math.min(implicitWidth, parent.width)
            running: playback.buffering
            visible: running
            Accessible.name: qsTr("Buffering")
        }
        Controls.Label {
            objectName: "mediaError"
            width: parent.width
            text: playback.errorText
            visible: !!text
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
        }
    }
}
