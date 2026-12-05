// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import A2UI 1.0
import A2UI.Contract

ApplicationWindow {
    id: gallery
    objectName: "gallery"
    readonly property var currentSession: sessionPicker.currentIndex === 1 && viewerSession.sidecar ? viewerSession.sidecar : viewerSession
    readonly property bool mcpClosed: currentSession.isMcp && !currentSession.mcpOpen
    function messageState(value) {
        if (value === "processed") return "✓ Processed"
        if (value === "received" || value === "completed") return "✓ Completed"
        if (value === "error" || value === "failed") return "! Failed"
        if (value === "cancelled") return "Cancelled"
        return "○ Pending"
    }
    width: initialWidth
    height: initialHeight
    minimumWidth: 640
    minimumHeight: 480
    visible: true
    title: gallery.currentSession.title + " · A2UI Gallery"
    readonly property bool narrow: width < 1100
    readonly property real narrowPreviewHeight: Math.max(420, preview.naturalHeight + 210)
    property int appearance: initialAppearance
    readonly property bool dark: appearance === 2 || (appearance === 0 && Application.styleHints.colorScheme === Qt.Dark)
    readonly property color canvas: dark ? "#11151d" : "#f1f4f8"
    readonly property color panel: dark ? "#191f2b" : "#ffffff"
    readonly property color inset: dark ? "#141a24" : "#f7f9fc"
    readonly property color stroke: dark ? "#2b3546" : "#dfe5ee"
    readonly property color ink: dark ? "#e7edf7" : "#202d42"
    readonly property color muted: dark ? "#94a3bb" : "#586980"
    readonly property color accent: dark ? "#9bbcff" : "#315ee7"
    readonly property color selected: dark ? "#283a60" : "#eaf0ff"
    readonly property color success: dark ? "#91d7b6" : "#2e7d5b"
    readonly property color danger: dark ? "#ffaaa6" : "#bc4147"
    color: canvas
    palette.window: panel
    palette.windowText: ink
    palette.base: inset
    palette.alternateBase: inset
    palette.mid: stroke
    palette.text: ink
    palette.button: dark ? "#263246" : "#edf1f8"
    palette.buttonText: ink
    palette.brightText: ink
    palette.dark: dark ? "#1e293b" : "#d9e1ef"
    palette.highlight: accent
    palette.highlightedText: dark ? "#11151d" : "#ffffff"
    palette.placeholderText: muted
    palette.toolTipBase: panel
    palette.toolTipText: ink
    font.family: "Helvetica Neue"
    font.pixelSize: 13

    component SectionLabel: Label { textFormat: Text.PlainText;
        color: gallery.muted
        font.pixelSize: 10
        font.weight: Font.DemiBold
        font.letterSpacing: 1.5
    }
    component Card: Rectangle {
        color: gallery.panel
        radius: 12
        border.color: gallery.stroke
        clip: true
    }
    component SmallButton: Button {
        id: smallButton
        opacity: enabled ? 1 : 0.45
        font.pixelSize: 12
        implicitHeight: 32
        leftPadding: 12
        rightPadding: 12
        background: Rectangle {
            radius: 5
            color: !smallButton.enabled ? gallery.inset : smallButton.checked ? gallery.selected : smallButton.hovered ? gallery.stroke : gallery.inset
            border.color: smallButton.checked ? gallery.accent : gallery.stroke
        }
        contentItem: Label { textFormat: Text.PlainText;
            text: smallButton.text
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            color: !smallButton.enabled ? gallery.muted : smallButton.checked ? gallery.accent : gallery.ink
            font: smallButton.font
        }
    }
    header: Rectangle {
        height: 76
        color: gallery.panel
        Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: gallery.stroke }
        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 22
            anchors.rightMargin: 22
            spacing: 14
            Rectangle {
                implicitWidth: 38; implicitHeight: 38; radius: 10
                color: gallery.dark ? "#9bbcff" : "#315ee7"
                Label { textFormat: Text.PlainText; anchors.centerIn: parent; text: "A²"; color: gallery.dark ? "#141a24" : "white"; font.pixelSize: 22; font.bold: true }
            }
            Column {
                spacing: 3
                Label { textFormat: Text.PlainText; text: "A2UI Gallery"; color: gallery.ink; font.pixelSize: 19; font.weight: Font.DemiBold }
                Label { textFormat: Text.PlainText; text: "Native surfaces. Live state."; color: gallery.muted; font.pixelSize: 11 }
            }
            Item { Layout.fillWidth: true }
            Rectangle {
                implicitWidth: 96; implicitHeight: 27; radius: 13
                color: gallery.selected
                Label { textFormat: Text.PlainText; anchors.centerIn: parent; text: "PROTOCOL 1.0"; color: gallery.accent; font.pixelSize: 10; font.weight: Font.DemiBold; font.letterSpacing: 0.7 }
            }
            ComboBox {
                id: appearancePicker
                objectName: "appearancePicker"
                model: ["System theme", "Light theme", "Dark theme"]
                currentIndex: gallery.appearance
                implicitWidth: 138
                implicitHeight: 32
                palette.dark: gallery.ink
                onActivated: gallery.appearance = currentIndex
                Accessible.name: "Appearance"
            }
        }
    }

    Flickable {
        id: workspace
        objectName: "workspaceScroll"
        anchors.fill: parent
        anchors.margins: 16
        clip: true
        contentWidth: width
        contentHeight: columns.height
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: ScrollBar { }
        SplitView {
            id: columns
            width: workspace.width
            height: gallery.narrow ? gallery.narrowPreviewHeight + 1038 : workspace.height
            orientation: gallery.narrow ? Qt.Vertical : Qt.Horizontal
            handle: Rectangle { implicitWidth: 10; implicitHeight: 10; color: "transparent" }
            Card {
                objectName: "examplesPanel"
                SplitView.preferredHeight: gallery.narrow ? 296 : -1
                SplitView.minimumHeight: 296
                SplitView.preferredWidth: 224
                SplitView.minimumWidth: gallery.width < 960 ? 130 : 164
                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: 14
                    spacing: 12
                    RowLayout {
                        SectionLabel { text: "EXAMPLES"; Layout.fillWidth: true }
                        Label { textFormat: Text.PlainText; text: samples.count; color: gallery.muted; font.pixelSize: 11 }
                    }
                    TextField {
                        id: sampleSearch
                        objectName: "sampleSearch"
                        Layout.fillWidth: true
                        implicitHeight: 34
                        placeholderText: "Search examples…"
                        onTextEdited: gallery.currentSession.search(text)
                        Accessible.name: "Search examples"
                    }
                    ListView {
                        id: samples
                        objectName: "sampleList"
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        clip: true
                        model: gallery.currentSession.samples
                        reuseItems: true
                        spacing: 4
                        ScrollBar.vertical: ScrollBar { }
                        section.property: "group"
                        section.delegate: SectionLabel {
                            required property string section
                            text: section
                            height: 36
                            verticalAlignment: Text.AlignVCenter
                            font.pixelSize: 9
                            font.letterSpacing: 0.7
                        }
                        delegate: ItemDelegate {
                            id: sampleDelegate
                            required property int index
                            required property string title
                            required property string detail
                            required property string source
                            width: ListView.view.width
                            height: 48
                            highlighted: source === gallery.currentSession.fileName
                            background: Rectangle {
                                radius: 7
                                color: sampleDelegate.highlighted ? gallery.selected : sampleDelegate.hovered ? gallery.inset : "transparent"
                            }
                            contentItem: Column {
                                spacing: 3
                                Label { textFormat: Text.PlainText; text: title; width: parent.width; elide: Text.ElideRight; color: sampleDelegate.highlighted ? gallery.accent : gallery.ink; font.pixelSize: 12; font.weight: sampleDelegate.highlighted ? Font.DemiBold : Font.Normal }
                                Label { textFormat: Text.PlainText; text: source.split("/").pop(); width: parent.width; elide: Text.ElideRight; color: gallery.muted; font.pixelSize: 9 }
                            }
                            ToolTip {
                                id: sampleTip
                                objectName: "sampleTip"
                                visible: sampleDelegate.hovered
                                text: sampleDelegate.detail
                                contentItem: Label {
                                    text: sampleTip.text
                                    textFormat: Text.PlainText
                                    font: sampleTip.font
                                    color: sampleTip.palette.toolTipText
                                    wrapMode: Text.Wrap
                                }
                            }
                            onClicked: { samples.currentIndex = index; if (gallery.currentSession.loadFile(source)) gallery.currentSession.play() }
                        }
                    }
                    Label { textFormat: Text.PlainText;
                        Layout.fillWidth: true
                        text: "Basic catalog  /  Qt Quick"
                        color: gallery.muted
                        font.pixelSize: 10
                    }
                }
            }
            SplitView {
                SplitView.preferredHeight: gallery.narrow ? gallery.narrowPreviewHeight + 232 : -1
                SplitView.minimumHeight: gallery.narrow ? gallery.narrowPreviewHeight + 232 : 372
                SplitView.fillWidth: true
                SplitView.minimumWidth: 240
                orientation: Qt.Vertical
                handle: Rectangle { implicitWidth: 10; implicitHeight: 12; color: "transparent" }
                Card {
                    objectName: "previewPanel"
                    SplitView.preferredHeight: gallery.narrow ? gallery.narrowPreviewHeight : -1
                    SplitView.fillHeight: true
                    SplitView.minimumHeight: 200
                    ColumnLayout {
                        anchors.fill: parent
                        anchors.margins: 18
                        spacing: 10
                        RowLayout {
                            Label { textFormat: Text.PlainText; text: gallery.currentSession.title; Layout.fillWidth: true; color: gallery.ink; font.pixelSize: 21; font.weight: Font.DemiBold; elide: Text.ElideRight }
                            ComboBox {
                                id: sessionPicker
                                objectName: "sessionPicker"
                                visible: viewerSession.sidecar !== null
                                model: ["Agent", "MCP"]
                                implicitWidth: 100
                                Accessible.name: "Session channel"
                                delegate: ItemDelegate {
                                    required property string modelData
                                    text: modelData
                                    contentItem: Label { text: parent.text; textFormat: Text.PlainText }
                                }
                            }
                            Label { objectName: "mcpClosedStatus"; visible: gallery.mcpClosed; text: "MCP closed"; textFormat: Text.PlainText; color: gallery.muted }
                            Rectangle {
                                objectName: "previewBadge"
                                visible: !gallery.mcpClosed
                                implicitWidth: statusText.implicitWidth + 20; implicitHeight: 25; radius: 12
                                color: gallery.currentSession.errorCount ? (gallery.dark ? "#4c292f" : "#fff0f0") : gallery.inset
                                Label { textFormat: Text.PlainText; id: statusText; objectName: "previewStatus"; anchors.centerIn: parent; text: gallery.currentSession.errorCount ? (gallery.currentSession.errorCount === 1 ? "1 error" : gallery.currentSession.errorCount + " errors") : "● Live preview"; color: gallery.currentSession.errorCount ? gallery.danger : gallery.success; font.pixelSize: 10 }
                            }
                        }
                        Label { textFormat: Text.PlainText; text: gallery.currentSession.description; Layout.fillWidth: true; color: gallery.muted; font.pixelSize: 11; elide: Text.ElideRight }
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 4
                            Flow {
                                objectName: "viewportButtons"
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                spacing: 4
                                SectionLabel { text: "VIEWPORT"; height: 32; verticalAlignment: Text.AlignVCenter }
                                ButtonGroup { id: devices }
                                Repeater {
                                    model: [{name: "Phone", size: 390}, {name: "Tablet", size: 768}, {name: "HMI", size: 1024}, {name: "Full", size: 0}]
                                    SmallButton {
                                        required property var modelData
                                        text: modelData.name
                                        checkable: true
                                        checked: modelData.size === preview.deviceWidth
                                        ButtonGroup.group: devices
                                        onClicked: preview.deviceWidth = modelData.size
                                    }
                                }
                            }
                            Label { objectName: "viewportWidth"; height: 32; verticalAlignment: Text.AlignVCenter; textFormat: Text.PlainText; text: Math.round(previewFrame.width) + " px"; font.family: "Menlo"; font.pixelSize: 10; color: gallery.muted }
                        }
                        Rectangle {
                            id: preview
                            property int deviceWidth: typeof initialViewportWidth === "undefined" ? 0 : initialViewportWidth
                            readonly property real naturalHeight: surfaceView.implicitHeight
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            color: gallery.canvas
                            radius: 8
                            clip: true
                            Flickable {
                                id: previewScroll
                                objectName: "surfacePreviewScroll"
                                anchors.fill: parent
                                anchors.margins: 12
                                clip: true
                                contentWidth: Math.max(width, previewFrame.width)
                                contentHeight: Math.max(height, previewFrame.height)
                                boundsBehavior: Flickable.StopAtBounds
                                ScrollBar.vertical: ScrollBar { }
                                ScrollBar.horizontal: ScrollBar { }
                                Rectangle {
                                    id: previewFrame
                                    objectName: "previewFrame"
                                    x: Math.max(0, (previewScroll.width - width) / 2)
                                    width: preview.deviceWidth > 0 ? preview.deviceWidth : previewScroll.width
                                    height: preview.naturalHeight + 32
                                    color: gallery.panel
                                    radius: 8
                                    border.color: gallery.stroke
                                    A2uiSurface {
                                        id: surfaceView
                                        objectName: "surfacePreview"
                                        x: 16; y: 16
                                        width: parent.width - 32
                                        height: preview.naturalHeight
                                        font: gallery.font
                                        surface: gallery.currentSession.surface
                                    }
                                    Label { textFormat: Text.PlainText;
                                        objectName: "surfacePlaceholder"
                                        anchors.centerIn: parent
                                        visible: !integratedSurface || !gallery.currentSession.surface
                                        text: gallery.mcpClosed ? "MCP closed" : !integratedSurface ? "Surface integration pending" : "Ready for the next message"
                                        color: gallery.muted
                                        font.pixelSize: 13
                                    }
                                }
                            }
                        }
                    }
                }
                Card {
                    objectName: "streamPanel"
                    SplitView.preferredHeight: gallery.narrow ? 220 : 190
                    SplitView.minimumHeight: 160
                    ColumnLayout {
                        anchors.fill: parent
                        anchors.margins: 14
                        spacing: 10
                        GridLayout {
                            id: streamHeader
                            Layout.fillWidth: true
                            columns: width >= 480 ? 2 : 1
                            RowLayout {
                                objectName: "streamHeading"
                                Layout.fillWidth: true
                                SectionLabel { text: "MESSAGE STREAM"; Layout.fillWidth: true }
                                Label { objectName: "stepCounter"; visible: !gallery.currentSession.live; textFormat: Text.PlainText; text: gallery.currentSession.processed + " / " + gallery.currentSession.total; color: gallery.muted; font.family: "Menlo"; font.pixelSize: 11 }
                            }
                            Flow {
                                objectName: "streamButtons"
                                Layout.fillWidth: streamHeader.columns === 1
                                Layout.alignment: Qt.AlignRight
                                spacing: 4
                                SmallButton { objectName: "cancelMcpButton"; text: "Cancel calls"; visible: gallery.currentSession.isMcp; enabled: gallery.currentSession.mcpOpen && gallery.currentSession.mcpPending > 0; onClicked: gallery.currentSession.cancelMcp() }
                                SmallButton { objectName: "closeMcpButton"; text: "Close MCP"; visible: gallery.currentSession.isMcp; enabled: gallery.currentSession.mcpOpen; onClicked: gallery.currentSession.closeMcp() }
                                SmallButton { objectName: "resetButton"; visible: !gallery.currentSession.live; text: "Reset"; onClicked: gallery.currentSession.reset() }
                                SmallButton { objectName: "stepButton"; visible: !gallery.currentSession.live; text: "Step →"; enabled: gallery.currentSession.processed < gallery.currentSession.total && !gallery.currentSession.playing; onClicked: gallery.currentSession.step() }
                                SmallButton { objectName: "playButton"; visible: !gallery.currentSession.live; text: gallery.currentSession.playing ? "Pause" : "Play all"; enabled: gallery.currentSession.playing || gallery.currentSession.processed < gallery.currentSession.total; onClicked: gallery.currentSession.playing ? gallery.currentSession.pause() : gallery.currentSession.play() }
                            }
                        }
                        ProgressBar {
                            id: streamProgress
                            objectName: "streamProgress"
                            visible: !gallery.currentSession.live
                            Layout.fillWidth: true
                            from: 0; to: Math.max(1, gallery.currentSession.total); value: gallery.currentSession.processed
                            implicitHeight: 3
                            background: Rectangle { implicitHeight: 3; color: gallery.stroke; radius: 1.5 }
                            contentItem: Item { Rectangle { width: streamProgress.visualPosition * parent.width; height: parent.height; color: gallery.accent; radius: 1.5 } }
                        }
                        ListView {
                            id: messageStream
                            objectName: "messageStream"
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            clip: true
                            model: gallery.currentSession.messages
                            reuseItems: true
                            spacing: 8
                            ScrollBar.vertical: ScrollBar { }
                            delegate: Rectangle {
                                required property string title
                                required property string detail
                                required property string status
                                required property int number
                                width: ListView.view.width - 12
                                height: 164
                                radius: 6
                                color: gallery.inset
                                border.color: gallery.stroke
                                RowLayout {
                                    id: messageHeading
                                    anchors.top: parent.top
                                    anchors.left: parent.left
                                    anchors.right: parent.right
                                    anchors.margins: 10
                                    Label { textFormat: Text.PlainText; text: String(number).padStart(2, "0"); color: gallery.muted; font.family: "Menlo"; font.pixelSize: 10 }
                                    Label { textFormat: Text.PlainText; text: title; elide: Text.ElideRight; color: gallery.ink; font.pixelSize: 11; font.weight: Font.DemiBold; Layout.fillWidth: true; Layout.minimumWidth: 0 }
                                    Label { objectName: "messageStateBadge"; property string resultState: status; textFormat: Text.PlainText; text: gallery.messageState(status); color: status === "error" || status === "failed" ? gallery.danger : status === "processed" || status === "received" || status === "completed" ? gallery.success : gallery.muted; font.pixelSize: 10 }
                                }
                                JsonPane { anchors.top: messageHeading.bottom; anchors.bottom: parent.bottom; anchors.left: parent.left; anchors.right: parent.right; anchors.topMargin: 5; source: parent.detail; dark: gallery.dark; fontSize: 11 }
                            }
                        }
                    }
                }
            }
            SplitView {
                SplitView.preferredHeight: gallery.narrow ? 490 : -1
                SplitView.minimumHeight: gallery.narrow ? 490 : 312
                SplitView.preferredWidth: 304
                SplitView.minimumWidth: 180
                orientation: Qt.Vertical
                handle: Rectangle { implicitWidth: 10; implicitHeight: 12; color: "transparent" }
                Card {
                    objectName: "dataPanel"
                    SplitView.fillHeight: true
                    SplitView.minimumHeight: 160
                    ColumnLayout {
                        anchors.fill: parent
                        anchors.margins: 14
                        spacing: 10
                        RowLayout {
                            SectionLabel { text: "LIVE DATA MODEL"; Layout.fillWidth: true }
                            Label { objectName: "dataLiveIndicator"; visible: !gallery.mcpClosed; textFormat: Text.PlainText; text: "●"; color: gallery.success; font.pixelSize: 10 }
                        }
                        ComboBox {
                            id: surfacePicker
                            objectName: "surfacePicker"
                            delegate: ItemDelegate {
                                id: surfaceOption
                                required property string modelData
                                required property int index
                                width: ListView.view.width
                                text: modelData
                                font.family: surfacePicker.font.family
                                font.pixelSize: surfacePicker.font.pixelSize
                                font.weight: surfacePicker.currentIndex === index ? Font.DemiBold : Font.Normal
                                highlighted: surfacePicker.highlightedIndex === index
                                contentItem: PlainControlText {
                                    control: surfaceOption
                                    color: surfaceOption.highlighted ? surfaceOption.palette.highlightedText : surfaceOption.palette.text
                                }
                            }
                            Layout.fillWidth: true
                            model: gallery.currentSession.surfaceIds
                            currentIndex: gallery.currentSession.surfaceIds.indexOf(gallery.currentSession.activeSurfaceId)
                            displayText: currentText + (count > 1 ? " (" + count + " surfaces)" : "")
                            implicitHeight: 30
                            font.pixelSize: 10
                            palette.dark: gallery.ink
                            onActivated: gallery.currentSession.activeSurfaceId = currentText
                            Accessible.name: "Active surface"
                        }
                        Label { textFormat: Text.PlainText; text: "Updates with every field edit"; color: gallery.muted; font.pixelSize: 10 }
                        Rectangle {
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            color: gallery.inset
                            radius: 6
                            JsonPane { objectName: "liveDataJson"; anchors.fill: parent; source: gallery.currentSession.dataJson; dark: gallery.dark }
                        }
                    }
                }
                Card {
                    objectName: "eventsPanel"
                    SplitView.preferredHeight: 258
                    SplitView.minimumHeight: 140
                    ColumnLayout {
                        anchors.fill: parent
                        anchors.margins: 14
                        spacing: 10
                        TabBar {
                            id: inspectorTabs
                            objectName: "inspectorTabs"
                            Layout.fillWidth: true
                            TabButton {
                                id: actionsTab
                                objectName: "actionsTab"
                                text: "Actions · " + gallery.currentSession.actionCount; font.pixelSize: 11
                                background: Rectangle { color: actionsTab.checked ? gallery.selected : gallery.inset; radius: 5 }
                                contentItem: Label { textFormat: Text.PlainText; text: actionsTab.text; color: actionsTab.checked ? gallery.accent : gallery.muted; horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter; font: actionsTab.font }
                            }
                            TabButton {
                                id: errorsTab
                                text: "Errors · " + gallery.currentSession.errorCount; font.pixelSize: 11
                                background: Rectangle { color: errorsTab.checked ? gallery.selected : gallery.inset; radius: 5 }
                                contentItem: Label { textFormat: Text.PlainText; text: errorsTab.text; color: errorsTab.checked ? gallery.accent : gallery.currentSession.errorCount ? gallery.danger : gallery.muted; horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter; font: errorsTab.font }
                            }
                        }
                        Label { textFormat: Text.PlainText; text: inspectorTabs.currentIndex === 0 ? "Timestamped, resolved context" : "Surface & outbound renderer errors"; color: gallery.muted; font.pixelSize: 10 }
                        ListView {
                            id: eventLog
                            objectName: "eventLog"
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            clip: true
                            model: inspectorTabs.currentIndex === 0 ? gallery.currentSession.actions : gallery.currentSession.errors
                            reuseItems: true
                            spacing: 8
                            ScrollBar.vertical: ScrollBar { }
                            delegate: Rectangle {
                                required property string title
                                required property string detail
                                objectName: "actionRecord"
                                property string recordDetail: detail
                                width: ListView.view.width - 10
                                height: 166
                                color: gallery.inset
                                radius: 6
                                Label { textFormat: Text.PlainText; id: logHeading; x: 8; y: 8; width: parent.width - 16; text: title; color: inspectorTabs.currentIndex ? gallery.danger : gallery.muted; font.pixelSize: 10; elide: Text.ElideRight }
                                JsonPane { anchors.top: logHeading.bottom; anchors.bottom: parent.bottom; anchors.left: parent.left; anchors.right: parent.right; anchors.topMargin: 8; source: parent.detail; dark: gallery.dark; fontSize: 11 }
                            }
                            Column {
                                anchors.centerIn: parent
                                visible: eventLog.count === 0
                                spacing: 8
                                Label { textFormat: Text.PlainText; anchors.horizontalCenter: parent.horizontalCenter; text: inspectorTabs.currentIndex === 0 ? "No actions yet" : "No errors"; color: gallery.muted; font.pixelSize: 12 }
                                Label { textFormat: Text.PlainText; anchors.horizontalCenter: parent.horizontalCenter; text: inspectorTabs.currentIndex === 0 ? "Interact with the surface to begin." : "The session is running cleanly."; color: gallery.muted; font.pixelSize: 10 }
                            }
                        }
                    }
                }
            }
        }
    }
    footer: Rectangle {
        height: 26
        color: gallery.panel
        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 20
            anchors.rightMargin: 20
            Label { textFormat: Text.PlainText; text: integratedSurface ? "Qt Quick renderer" : "Surface stand-in"; color: gallery.muted; font.pixelSize: 10 }
            Label { textFormat: Text.PlainText; objectName: "connectionStatus"; text: "  /  " + gallery.currentSession.connectionStatus; color: gallery.muted; font.pixelSize: 10 }
            Item { Layout.fillWidth: true }
            Label { textFormat: Text.PlainText; text: "A2UI 1.0  ·  Gallery workspace"; color: gallery.muted; font.pixelSize: 10 }
        }
    }
}
