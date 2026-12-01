// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

import QtQuick
import QtQuick.Controls
import A2UI.Contract
Label {
    required property Node node
    readonly property string badgeText: node.props.badgeText ?? ""
    text: badgeText
    textFormat: Text.PlainText
}
