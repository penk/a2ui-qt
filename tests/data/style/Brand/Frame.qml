// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

import QtQuick
import QtQuick.Templates as T

T.Frame {
    readonly property bool brandStyle: true
    background: Rectangle { color: "transparent"; border.color: parent.palette.mid; radius: 3 }
}
