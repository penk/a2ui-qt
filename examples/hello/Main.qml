// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

import QtQuick
import A2UI

Window {
    id: window
    required property var surface
    width: 360; height: 200; visible: true

    A2uiSurface {
        anchors.fill: parent
        anchors.margins: 20
        surface: window.surface
    }
}
