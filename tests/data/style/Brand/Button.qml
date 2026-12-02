// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

import QtQuick
import QtQuick.Templates as T

T.Button {
    readonly property bool brandStyle: true
    implicitWidth: 140
    implicitHeight: 44
    background: Rectangle { color: parent.palette.button; radius: 3 }
}
