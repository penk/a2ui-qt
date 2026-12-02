// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

import QtQuick
import QtQuick.Controls as Controls
import A2UI.Contract

Controls.Control {
    id: root
    required property Node node
    readonly property real contractMargin: 8
    readonly property var tabs: node.props.tabs ?? []
    property int selectedIndex: 0
    readonly property alias bar: bar
    SystemPalette { id: applicationColors }
    readonly property bool usesApplicationBevel: Qt.colorEqual(palette.dark, applicationColors.dark)
    readonly property color activeText: Typography.contrastingText(palette.highlight,
        [palette.highlightedText, palette.windowText, palette.base, palette.shadow])
    implicitWidth: Math.max(240, bar.implicitWidth, child.implicitWidth)
    implicitHeight: bar.implicitHeight + child.implicitHeight
    onTabsChanged: {
        if (selectedIndex >= tabs.length) selectedIndex = Math.max(0, tabs.length - 1)
    }
    contentItem: Column {
        Controls.TabBar {
            id: bar
            width: root.availableWidth
            currentIndex: root.selectedIndex
            onCurrentIndexChanged: if (currentIndex >= 0 && currentIndex < root.tabs.length) root.selectedIndex = currentIndex
            Repeater {
                // Count, not the array: each props emission delivers a new array,
                // and rebuilding the buttons would reset the user's selection.
                model: root.tabs.length
                Controls.TabButton {
                    id: tabButton
                    palette.window: root.usesApplicationBevel ? root.palette.highlight : root.palette.window
                    palette.windowText: root.usesApplicationBevel ? root.activeText : root.palette.windowText
                    contentItem: PlainControlText {
                        control: tabButton
                        centered: true
                        readonly property color preferredColor: tabButton.checked ? tabButton.palette.windowText : tabButton.palette.brightText
                        color: tabButton.enabled ? Typography.contrastingText(tabButton.background?.color ?? tabButton.palette.window,
                            [preferredColor, tabButton.palette.highlightedText, tabButton.palette.buttonText,
                                tabButton.palette.windowText, tabButton.palette.text, tabButton.palette.base, tabButton.palette.shadow]) : preferredColor
                    }
                    required property int index
                    text: root.tabs[index]?.title ?? ""
                    Accessible.name: text
                }
            }
        }
        // Retarget one slot; inactive children have no native view or editor.
        ChildView {
            id: child
            width: root.availableWidth
            height: implicitHeight
            node: root.tabs[root.selectedIndex]?.child ?? null
        }
    }
}
