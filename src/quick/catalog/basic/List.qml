// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

import QtQuick
import QtQuick.Controls as Controls
import A2UI.Contract

Controls.Control {
    id: root
    required property Node node
    readonly property real contractMargin: 0
    readonly property alias view: list
    readonly property bool horizontal: node.props.direction === "horizontal"
    readonly property string align: node.props.align ?? "stretch"
    property real measuredHeight: 0
    Binding { target: root; property: "measuredHeight"; value: list.contentHeight; delayed: true }
    implicitWidth: 320
    implicitHeight: horizontal ? 200 : Math.min(360, Math.max(0, measuredHeight))
    contentItem: ListView {
        id: list
        objectName: "listView"
        clip: true
        orientation: root.horizontal ? ListView.Horizontal : ListView.Vertical
        model: root.node.children
        // Never pool a native editor onto another identity. Qt preserves visible
        // delegates on model insert/remove/move; offscreen views can be reclaimed.
        reuseItems: false
        cacheBuffer: 0
        boundsBehavior: Flickable.StopAtBounds
        keyNavigationEnabled: true
        activeFocusOnTab: true
        Controls.ScrollBar.vertical: Controls.ScrollBar { visible: !root.horizontal && list.contentHeight > list.height }
        delegate: Item {
            id: slot
            required property Node node
            required property int index
            readonly property real crossSize: root.horizontal ? list.height : list.width
            readonly property real naturalCross: root.horizontal ? child.implicitHeight : child.implicitWidth
            readonly property real childCross: root.align === "stretch" ? crossSize : Math.min(crossSize, naturalCross)
            readonly property real crossOffset: root.align === "center" ? (crossSize - childCross) / 2 : root.align === "end" ? crossSize - childCross : 0
            Binding { target: slot; property: "width"; value: root.horizontal ? (child.renders ? Math.min(320, Math.max(1, child.implicitWidth)) : 0) : list.width; delayed: true }
            Binding { target: slot; property: "height"; value: root.horizontal ? list.height : child.implicitHeight; delayed: true }
            ChildView {
                id: child
                node: slot.node
                x: root.horizontal ? 0 : slot.crossOffset
                y: root.horizontal ? slot.crossOffset : 0
                width: root.horizontal ? slot.width : slot.childCross
                height: root.horizontal ? slot.childCross : slot.height
            }
        }
    }
}
