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
            // Mark focus from the view's arrow navigation as keyboard focus.
            Keys.onReleased: event => {
                if (event.key === Qt.Key_Left || event.key === Qt.Key_Right) {
                    const tab = currentItem
                    if (tab?.activeFocus) tab.focusReason = Qt.TabFocusReason
                }
                event.accepted = false
            }
            Repeater {
                // Count, not the array: each props emission delivers a new array,
                // and rebuilding the buttons would reset the user's selection.
                model: root.tabs.length
                Controls.TabButton {
                    id: tabButton
                    property bool tipDismissed: false
                    hoverEnabled: true
                    onPressed: tipDismissed = true
                    onVisualFocusChanged: if (visualFocus) tipDismissed = false
                    HoverHandler {
                        id: titleHover
                        acceptedDevices: PointerDevice.AllDevices & ~PointerDevice.TouchScreen
                        onHoveredChanged: if (hovered) tabButton.tipDismissed = false
                    }
                    palette.window: root.usesApplicationBevel ? root.palette.highlight : root.palette.window
                    palette.windowText: root.usesApplicationBevel ? root.activeText : root.palette.windowText
                    contentItem: PlainControlText {
                        id: titleText
                        control: tabButton
                        centered: true
                        wrapMode: Text.Wrap
                        maximumLineCount: 2
                        readonly property color preferredColor: tabButton.checked ? tabButton.palette.windowText : tabButton.palette.brightText
                        color: tabButton.enabled ? Typography.contrastingText(tabButton.background?.color ?? tabButton.palette.window,
                            [preferredColor, tabButton.palette.highlightedText, tabButton.palette.buttonText,
                                tabButton.palette.windowText, tabButton.palette.text, tabButton.palette.base, tabButton.palette.shadow]) : preferredColor
                    }
                    required property int index
                    text: root.tabs[index]?.title ?? ""
                    Accessible.name: text
                    Accessible.selectable: true
                    Accessible.selected: checked
                    Controls.ToolTip {
                        id: titleTip
                        objectName: "tabTitleTip"
                        visible: titleText.truncated && !tabButton.tipDismissed && (titleHover.hovered || tabButton.visualFocus)
                        delay: tabButton.visualFocus ? 0 : 500
                        // Dismiss before the overlay delivers a mouse or touch press.
                        Controls.Overlay.onPressed: if (visible) {
                            tabButton.tipDismissed = true
                            close()
                        }
                        exit: null
                        timeout: -1
                        text: tabButton.text
                        width: Math.min(360, Math.max(0, (root.ViewContext.popupArea?.width ?? root.width) - 16))
                        font: Typography.resolved(root.font)
                        palette: root.palette
                        contentItem: Controls.Label {
                            text: titleTip.text
                            textFormat: Text.PlainText
                            wrapMode: Text.Wrap
                            color: titleTip.palette.toolTipText
                        }
                    }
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
