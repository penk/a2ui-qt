// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

import QtQuick
import A2UI.Data
import A2UI.Contract

DataGrid {
    id: root
    required property Node node
    minimumWidth: Math.max(1, node.props.minimumWidth ?? 200)
    maximumColumns: Math.max(1, Math.min(64, node.props.maximumColumns ?? 4))
    gap: Math.max(0, Math.min(256, node.props.gap ?? 8))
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
