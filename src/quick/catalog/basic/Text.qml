// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

import QtQuick as Quick
import QtQuick.Controls as Controls
import A2UI.Contract

Controls.Control {
    id: root
    required property Node node
    readonly property real contractMargin: 8
    readonly property string text: content.text
    readonly property real contractMinimumWidth: Math.min(implicitWidth, metrics.averageCharacterWidth * 24)
    implicitWidth: implicitContentWidth
    implicitHeight: implicitContentHeight
    Quick.FontMetrics { id: metrics; font: content.font }
    contentItem: Controls.Label {
        id: content
        textFormat: Quick.Text.MarkdownText
        text: SafeMarkdown.prepare(root.node.props.text ?? "")
        wrapMode: Quick.Text.Wrap
        font: Typography.scaled(root.font, root.node.props.variant === "caption" ? 0.8 : 1,
                                root.node.props.variant === "caption")
    }
}
