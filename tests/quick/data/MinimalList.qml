// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

import QtQuick
import A2UI.Contract

ListView {
    required property Node node
    implicitWidth: 320
    implicitHeight: 240
    model: node.children
    delegate: ChildView { }
    cacheBuffer: 0
    reuseItems: false
}
