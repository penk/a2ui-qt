// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

import QtQuick
import QtQuick.Controls as C
import A2UI

C.ApplicationWindow {
    id: window
    width: 1280; height: 720; minimumWidth: 1280; maximumWidth: 1280; minimumHeight: 720; maximumHeight: 720
    visible: true
    title: "Waypoint · Native cockpit"
    property bool dark: initialDark
    readonly property color ink: dark ? "#eaf3ef" : "#152e2b"
    readonly property color muted: dark ? "#8eaaa3" : "#617a73"
    readonly property color accent: dark ? "#99e4c9" : "#177b61"
    readonly property color panel: dark ? "#142c2b" : "#ffffff"
    readonly property color line: dark ? "#2c4540" : "#d7e3dc"
    color: dark ? "#0b1b1c" : "#edf2ed"
    palette.window: color
    palette.windowText: ink
    palette.text: ink
    palette.buttonText: ink
    palette.button: dark ? "#27443e" : "#e4eee7"
    palette.base: dark ? "#102421" : "#f5f8f3"
    palette.alternateBase: dark ? "#1b3530" : "#f2f6f0"
    palette.mid: line
    palette.highlight: accent
    palette.highlightedText: dark ? "#102421" : "#ffffff"
    palette.placeholderText: muted
    font.family: "Helvetica Neue"
    font.pixelSize: 14

    Row {
        x: 32; y: 27; spacing: 13
        Rectangle {
            width: 34; height: 34; radius: 11; color: window.accent
            Text { textFormat: Text.PlainText; anchors.centerIn: parent; text: "w"; font.pixelSize: 25; font.weight: Font.DemiBold; color: window.color; y: -2 }
        }
        Column {
            spacing: 2
            Text { textFormat: Text.PlainText; text: "WAYPOINT"; color: window.ink; font.pixelSize: 14; font.letterSpacing: 4; font.weight: Font.DemiBold }
            Text { textFormat: Text.PlainText; text: "A little space for the journey"; color: window.muted; font.pixelSize: 11 }
        }
    }
    Row {
        anchors.right: parent.right; anchors.rightMargin: 32; y: 28; spacing: 26
        Text { textFormat: Text.PlainText; text: "18°  OUTSIDE"; color: window.muted; font.pixelSize: 12; anchors.verticalCenter: parent.verticalCenter }
        Text { textFormat: Text.PlainText; id: clock; text: Qt.formatTime(new Date(), "hh:mm"); color: window.ink; font.pixelSize: 20; font.weight: Font.Light
            Timer { interval: 1000; running: true; repeat: true; onTriggered: clock.text = Qt.formatTime(new Date(), "hh:mm") }
        }
        C.Button { objectName: "appearanceToggle"; width: 86; height: 34; text: window.dark ? "Light" : "Dark"; onClicked: window.dark = !window.dark }
    }
    Rectangle { x: 32; y: 83; width: parent.width - 64; height: 1; color: window.line }

    // Host-native instrument area: it is never part of the agent's surface.
    Item {
        x: 32; y: 116; width: 190; height: 530
        Text { textFormat: Text.PlainText; text: "DRIVE STATUS"; color: window.muted; font.pixelSize: 10; font.letterSpacing: 2 }
        Text { textFormat: Text.PlainText; x: -5; y: 35; text: cockpit.driving ? "42" : "0"; color: window.ink; font.pixelSize: 104; font.weight: Font.ExtraLight }
        Text { textFormat: Text.PlainText; y: 151; text: "km/h"; color: window.muted; font.pixelSize: 14 }
        Rectangle { y: 192; width: 48; height: 48; radius: 15; color: window.accent
            Text { textFormat: Text.PlainText; anchors.centerIn: parent; text: cockpit.driving ? "D" : "P"; color: window.color; font.pixelSize: 26; font.weight: Font.Medium }
        }
        Text { textFormat: Text.PlainText; y: 205; x: 63; text: cockpit.driving ? "On the move" : "Take your time"; color: window.muted; font.pixelSize: 13 }
        Rectangle { y: 277; width: 164; height: 1; color: window.line }
        Text { textFormat: Text.PlainText; y: 301; text: "YOUR HOST. YOUR RULES."; color: window.muted; font.pixelSize: 9; font.letterSpacing: 1 }
        Text { textFormat: Text.PlainText; y: 329; width: 170; text: cockpit.driving ? "Eyes on the road.\nComfort stays close.\nEditing can wait." : "Make yourself comfortable.\nPlan a stop.\nEnjoy the pause."; lineHeight: 1.45; color: window.ink; font.pixelSize: 15 }
        C.Button { objectName: "drivingToggle"; y: 432; width: 166; height: 48; text: cockpit.driving ? "Switch to Parked" : "Switch to Driving"; onClicked: cockpit.driving = !cockpit.driving }
        Text { textFormat: Text.PlainText; y: 496; text: "DEMO VEHICLE STATE"; color: window.muted; font.pixelSize: 9; font.letterSpacing: 1.4 }
    }

    Rectangle {
        x: 244; y: 108; width: 716; height: 538; radius: 26; color: window.panel; border.color: window.line
        Text { textFormat: Text.PlainText; x: 24; y: 22; text: "Your space"; font.pixelSize: 27; font.weight: Font.Light; color: window.ink }
        Text { textFormat: Text.PlainText; x: 25; y: 61; text: "COMFORT & DISCOVERY"; color: window.muted; font.pixelSize: 10; font.letterSpacing: 2 }
        Rectangle { x: 535; y: 28; width: 157; height: 28; radius: 14; color: window.dark ? "#24453c" : "#e7f1e9"
            Text { textFormat: Text.PlainText; anchors.centerIn: parent; text: cockpit.driving ? "FOCUS MODE" : "PARKED · AGENT UI"; font.pixelSize: 9; font.letterSpacing: 1; color: window.accent }
        }
        Flickable {
            visible: !cockpit.driving
            id: panelScroll
            objectName: "agentPanelScroll"
            x: 24; y: 99; width: 668; height: 409
            clip: true
            contentWidth: width
            contentHeight: Math.max(height, agentPanel.implicitHeight)
            boundsBehavior: Flickable.StopAtBounds
            C.ScrollBar.vertical: C.ScrollBar { }
        A2uiSurface {
            id: agentPanel
            objectName: "agentPanel"
            width: panelScroll.width
            height: Math.max(panelScroll.height, implicitHeight)
            surface: cockpit.displayedSurface // Decided in C++: null unless known to be parked.
        }
        }
        Column {
            objectName: "hostDrivingPanel"
            visible: cockpit.driving
            x: 32; y: 122; width: 640; spacing: 24
            Text { textFormat: Text.PlainText; text: "A quieter view for the road ahead."; color: window.ink; font.pixelSize: 28; font.weight: Font.Light }
            Text { textFormat: Text.PlainText; text: "DEMO HOST INSTRUMENTS"; color: window.muted; font.pixelSize: 10; font.letterSpacing: 2 }
            Rectangle { width: parent.width; height: 1; color: window.line }
            Repeater {
                model: [{ label: "Cabin temperature", value: "21 °C" }, { label: "Next stop", value: "Demo rest area" }]
                Row {
                    required property var modelData
                    Text { textFormat: Text.PlainText; width: 260; text: modelData.label; color: window.muted; font.pixelSize: 21 }
                    Text { textFormat: Text.PlainText; text: modelData.value; color: window.ink; font.pixelSize: 21 }
                }
            }
            Text { textFormat: Text.PlainText; text: "Agent UI returns when parked. These are host demo values."; color: window.muted; font.pixelSize: 14 }
        }
    }
    Rectangle {
        x: 982; y: 108; width: 266; height: 538; radius: 26; color: window.dark ? "#102526" : "#e3ece5"
        Text { textFormat: Text.PlainText; x: 22; y: 25; text: "Recent conversation"; color: window.ink; font.pixelSize: 19; font.weight: Font.Light }
        Row { x: 23; y: 62; spacing: 7
            Rectangle { width: 6; height: 6; radius: 3; color: window.accent; anchors.verticalCenter: parent.verticalCenter }
            Text { textFormat: Text.PlainText; text: cockpit.connection; color: window.muted; font.pixelSize: 11; width: 210; elide: Text.ElideRight }
        }
        Rectangle { x: 22; y: 94; width: 222; height: 1; color: window.line }
        ListView {
            id: trafficView
            objectName: "trafficLog"
            x: 22; y: 111; width: 222; height: 352; clip: true; spacing: 16
            model: cockpit.traffic.slice(-5)
            onCountChanged: positionViewAtEnd()
            delegate: TrafficEntry { required property string modelData; width: trafficView.width; message: modelData; ink: window.ink; muted: window.muted; accent: window.accent }
        }
        Text { textFormat: Text.PlainText; x: 22; y: 489; text: "Agent proposes. Host decides."; color: window.muted; font.pixelSize: 11 }
    }
    Text { textFormat: Text.PlainText; x: 33; y: 682; text: "NATIVE BY DESIGN"; color: window.muted; font.pixelSize: 9; font.letterSpacing: 2.2 }
    Text { textFormat: Text.PlainText; x: 245; y: 680; text: "Climate  /  Journey  /  Energy"; color: window.muted; font.pixelSize: 12; font.letterSpacing: 1 }
    Text { textFormat: Text.PlainText; anchors.right: parent.right; anchors.rightMargin: 33; y: 682; text: "A2UI 1.0  ·  QT QUICK"; color: window.muted; font.pixelSize: 9; font.letterSpacing: 1.5 }
}
