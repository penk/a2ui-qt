// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

import QtQuick
import A2UI.Contract

FlexLayout {
    id: root
    required property Node node
    orientation: node.props.direction === "row" ? Qt.Horizontal : Qt.Vertical
    gap: Math.max(0, Math.min(256, node.props.gap ?? 8))
    wrap: node.props.wrap ?? false
    align: node.props.align ?? "stretch"
    justify: node.props.justify ?? "start"
    property int childrenRevision: 0
    function refreshOrder() { ++childrenRevision }
    orderedItems: {
        childrenRevision
        const items = []
        for (let i = 0; i < slots.count; ++i) items.push(slots.itemAt(i))
        return items
    }
    Connections {
        target: root.node.children
        function onRowsMoved() { Qt.callLater(root.refreshOrder) }
    }
    ChildRepeater {
        id: slots
        onItemAdded: ++root.childrenRevision
        onItemRemoved: ++root.childrenRevision
        model: root.node.children
        delegate: ChildView {}
    }
}
