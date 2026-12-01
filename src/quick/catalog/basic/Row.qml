// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

import QtQuick
import A2UI.Contract

FlexLayout {
    id: root
    required property Node node
    readonly property real contractMargin: 0
    orientation: Qt.Horizontal
    justify: node.props.justify ?? "start"
    align: node.props.align ?? "stretch"
    ChildRepeater {
        model: root.node.children
        delegate: ChildView { }
    }
}
